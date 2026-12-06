//---------------------------------------------
// @file: platform/macos/Sources/MetalWaterfallView.swift
// @author: John Durham (KD8UFZ)
// @date: 2026-12-06
// @description: Hardware-accelerated 60 fps Metal spectrogram waterfall view, interactive MTKView pointer/scroll controller, frequency ruler, and docked vertical audio meter strip.
// @license: SPDX-License-Identifier: GPL-3.0-or-later
//---------------------------------------------

import AppKit
import Metal
import MetalKit
import SwiftUI

/// @brief Byte-exact Swift mirror of the `WaterfallUniforms` struct in `Waterfall.metal` (fragment buffer 0).
private struct WaterfallUniforms {
    /// @brief Normalized V-coordinate of the newest ring-buffer row in `[0, 1)`.
    var headRowNorm: Float
    /// @brief Normalized U-coordinate of the active locked CW frequency in `[0, 1]`.
    var lockNorm: Float
    /// @brief Half-width of the narrowband CW decoder passband in normalized UV units.
    var passbandHalf: Float
    /// @brief Normalized U-coordinate of the hovered cursor frequency in `[0, 1]`, or `< 0` when inactive.
    var hoverNorm: Float
    /// @brief Lower noise-floor clamp in dBFS (e.g., `-90.0`).
    var minDb: Float
    /// @brief Upper full-scale clamp in dBFS (e.g., `-12.0`).
    var maxDb: Float
    /// @brief `1.0` when the CW decoder detects key-down carrier energy, else `0.0`.
    var keyDown: Float
    /// @brief Active colormap selector (`0=PhosphorThermal`, `1=NightCyan`, `2=MonochromeGreen`, `3=AmberClassic`).
    var colorMap: Float
}

/// @brief Interactive Metal `MTKView` subclass supporting click-to-lock, drag-to-tune,
///        scroll-wheel fine tuning (+/- 5 Hz), and live hover frequency tracking across 200–1,200 Hz.
final class InteractiveWaterfallMTKView: MTKView {
    // MARK: - Interaction Callbacks & Tracking State

    /// @brief Invoked with the exact frequency (Hz) on mouse-down or drag across the waterfall.
    var onSelectFrequency: ((Float) -> Void)?
    /// @brief Invoked with a +/- 5 Hz delta on discrete mouse-wheel clicks or trackpad scroll gestures.
    var onNudgeFrequency: ((Float) -> Void)?
    /// @brief Invoked with hovered cursor frequency (Hz), or `nil` when the pointer leaves the canvas.
    var onHoverFrequency: ((Float?) -> Void)?

    /// @brief Active AppKit tracking area delivering mouseMoved/Entered/Exited events.
    private var trackingArea: NSTrackingArea?
    /// @brief Accumulator smoothing high-resolution trackpad scrolling into deterministic 5 Hz steps.
    private var scrollAccum: CGFloat = 0

    // MARK: - AppKit Responder & Pointer Overrides

    /// @brief Allows the waterfall canvas to become first responder for direct keyboard/pointer events.
    override var acceptsFirstResponder: Bool { true }

    /// @brief Rebuilds the `NSTrackingArea` whenever the view resizes so hover frequency tracking stays aligned.
    override func updateTrackingAreas() {
        super.updateTrackingAreas()
        if let existing = trackingArea {
            removeTrackingArea(existing)
        }
        let area = NSTrackingArea(
            rect: bounds,
            options: [.activeInKeyWindow, .mouseMoved, .mouseEnteredAndExited, .inVisibleRect],
            owner: self,
            userInfo: nil
        )
        addTrackingArea(area)
        trackingArea = area
    }

    /// @brief Maps a view-local horizontal coordinate linearly onto `[KILOCW_WATERFALL_MIN_HZ, KILOCW_WATERFALL_MAX_HZ]`.
    /// @param pt Point in the view's local coordinate space.
    /// @return Clamped CW frequency in Hz.
    private func frequencyForPoint(_ pt: NSPoint) -> Float {
        let w = max(bounds.width, 1.0)
        let norm = Float(min(max(pt.x / w, 0.0), 1.0))
        return KILOCW_WATERFALL_MIN_HZ + norm * (KILOCW_WATERFALL_MAX_HZ - KILOCW_WATERFALL_MIN_HZ)
    }

    /// @brief Immediately snaps the CW lock frequency to the clicked horizontal position.
    /// @param event Mouse-down event delivered by AppKit.
    override func mouseDown(with event: NSEvent) {
        let pt = convert(event.locationInWindow, from: nil)
        onSelectFrequency?(frequencyForPoint(pt))
    }

    /// @brief Continuously drags the CW lock reticle as the operator scrubs horizontally across the spectrum.
    /// @param event Mouse-dragged event delivered by AppKit.
    override func mouseDragged(with event: NSEvent) {
        let pt = convert(event.locationInWindow, from: nil)
        onSelectFrequency?(frequencyForPoint(pt))
    }

    /// @brief Updates the hover guide line and cursor frequency readout as the pointer moves over the waterfall.
    /// @param event Mouse-moved event delivered by AppKit.
    override func mouseMoved(with event: NSEvent) {
        let pt = convert(event.locationInWindow, from: nil)
        onHoverFrequency?(frequencyForPoint(pt))
    }

    /// @brief Clears the hover guide line and frequency tooltip once the pointer leaves the canvas.
    /// @param event Mouse-exited event delivered by AppKit.
    override func mouseExited(with event: NSEvent) {
        onHoverFrequency?(nil)
    }

    /// @brief Translates mouse-wheel ticks or precise trackpad swipes into +/- 5 Hz fine-tuning nudges.
    /// @param event Scroll-wheel event delivered by AppKit.
    override func scrollWheel(with event: NSEvent) {
        // Use whichever scroll axis has the larger magnitude so horizontal and vertical gestures both work naturally.
        let delta = abs(event.scrollingDeltaX) > abs(event.scrollingDeltaY)
            ? event.scrollingDeltaX
            : event.scrollingDeltaY
        if event.hasPreciseScrollingDeltas {
            // Threshold precise trackpad deltas so one finger notch maps cleanly to a single 5 Hz step.
            scrollAccum += delta
            if abs(scrollAccum) >= 12.0 {
                let steps = (scrollAccum > 0) ? 1.0 : -1.0
                onNudgeFrequency?(Float(steps * 5.0))
                scrollAccum = 0
            }
        } else if delta != 0 {
            onNudgeFrequency?(delta > 0 ? 5.0 : -5.0)
        }
    }
}

/// @brief `MTKViewDelegate` managing the Metal pipeline, GPU R32Float ring-buffer texture uploads, and 60 fps rendering.
final class WaterfallRenderer: NSObject, MTKViewDelegate {
    // MARK: - Metal GPU Resources

    /// @brief System default Metal GPU device.
    private let device: MTLDevice
    /// @brief Command queue encoding per-frame render passes.
    private let commandQueue: MTLCommandQueue
    /// @brief Compiled graphics pipeline linking `waterfall_vertex` and `waterfall_fragment`.
    private let pipelineState: MTLRenderPipelineState
    /// @brief 2D `.r32Float` ring-buffer texture (`WaterfallBuffer.bins` x `WaterfallBuffer.rows`) storing dBFS rows.
    private let texture: MTLTexture
    /// @brief Thread-safe producer/consumer bridge supplying newly computed FFT rows from `EngineViewModel`.
    private let buffer: WaterfallBuffer

    // MARK: - Per-Frame Render Uniform State

    /// @brief Current write row index (`0..<WaterfallBuffer.rows`) in the circular GPU texture.
    private var headRow: Int = 0
    /// @brief Active locked CW pitch in Hz synced from SwiftUI.
    var lockFreqHz: Float = 700.0
    /// @brief Currently hovered cursor frequency in Hz, or `nil` if pointer is outside the canvas.
    var hoverFreqHz: Float?
    /// @brief Live CW key-down detection state tinting the passband and lock reticle.
    var keyDown: Bool = false
    /// @brief Selected colormap index (`0..3`) forwarded to the fragment shader.
    var colorMapIndex: Int = 0

    // MARK: - Initialization & Shader Compilation

    /// @brief Initializes the Metal device, compiles `Waterfall.metal` (with embedded fallback), builds the render pipeline,
    ///        and allocates the R32Float ring-buffer texture pre-filled with `-96 dBFS` silence.
    /// @param mtkView Target `MTKView` configured for 60 fps `.bgra8Unorm` rendering.
    /// @param buffer Shared `WaterfallBuffer` drained on each `draw(in:)` frame.
    /// @return Initialized renderer, or `nil` if Metal initialization or shader compilation fails.
    init?(mtkView: MTKView, buffer: WaterfallBuffer) {
        guard let device = mtkView.device ?? MTLCreateSystemDefaultDevice(),
              let queue = device.makeCommandQueue() else {
            return nil
        }
        self.device = device
        self.commandQueue = queue
        self.buffer = buffer
        mtkView.device = device
        mtkView.colorPixelFormat = .bgra8Unorm
        mtkView.clearColor = MTLClearColor(red: 0.025, green: 0.035, blue: 0.06, alpha: 1.0)
        mtkView.preferredFramesPerSecond = 60
        mtkView.isPaused = false
        mtkView.enableSetNeedsDisplay = false

        // Load Waterfall.metal from app bundle (or compile source directly — zero Xcode-GUI dependency).
        let library: MTLLibrary
        do {
            if let url = Bundle.main.url(forResource: "Waterfall", withExtension: "metal"),
               let src = try? String(contentsOf: url, encoding: .utf8) {
                library = try device.makeLibrary(source: src, options: nil)
            } else if let defLib = device.makeDefaultLibrary() {
                library = defLib
            } else {
                library = try device.makeLibrary(source: Self.embeddedShaderSource, options: nil)
            }
        } catch {
            NSLog("KiloCW Metal shader compile error: %@", error.localizedDescription)
            return nil
        }

        // Resolve vertex and fragment entry points and construct the render pipeline state.
        guard let vertFn = library.makeFunction(name: "waterfall_vertex"),
              let fragFn = library.makeFunction(name: "waterfall_fragment") else {
            return nil
        }

        let desc = MTLRenderPipelineDescriptor()
        desc.vertexFunction = vertFn
        desc.fragmentFunction = fragFn
        desc.colorAttachments[0].pixelFormat = mtkView.colorPixelFormat

        do {
            self.pipelineState = try device.makeRenderPipelineState(descriptor: desc)
        } catch {
            NSLog("KiloCW Metal pipeline creation error: %@", error.localizedDescription)
            return nil
        }

        // Create single-channel 32-bit float texture storing raw dBFS bins for zero-loss dynamic range on GPU.
        let texDesc = MTLTextureDescriptor.texture2DDescriptor(
            pixelFormat: .r32Float,
            width: WaterfallBuffer.bins,
            height: WaterfallBuffer.rows,
            mipmapped: false
        )
        texDesc.usage = [.shaderRead]
        guard let tex = device.makeTexture(descriptor: texDesc) else {
            return nil
        }
        self.texture = tex

        // Initialize entire texture with quiet noise floor (-96 dBFS) so startup canvas is clean.
        let initPixels = [Float](repeating: -96.0, count: WaterfallBuffer.bins * WaterfallBuffer.rows)
        initPixels.withUnsafeBytes { ptr in
            tex.replace(
                region: MTLRegionMake2D(0, 0, WaterfallBuffer.bins, WaterfallBuffer.rows),
                mipmapLevel: 0,
                withBytes: ptr.baseAddress!,
                bytesPerRow: WaterfallBuffer.bins * MemoryLayout<Float>.size
            )
        }

        super.init()
    }

    // MARK: - MTKViewDelegate Render Loop

    /// @brief Required `MTKViewDelegate` resize hook (full-screen UV quad adapts automatically without reallocation).
    /// @param view The resized `MTKView`.
    /// @param size New drawable pixel dimensions.
    func mtkView(_ view: MTKView, drawableSizeWillChange size: CGSize) {}

    /// @brief Drains newly produced FFT rows into the circular GPU texture and dispatches a full-screen 4-vertex draw call.
    /// @param view Target `MTKView` providing the current render pass descriptor and drawable.
    func draw(in view: MTKView) {
        // Upload newly produced FFT rows into the GPU ring-buffer texture one horizontal scanline at a time.
        let incoming = buffer.drain()
        let bins = WaterfallBuffer.bins
        let rows = WaterfallBuffer.rows
        let rowCount = incoming.count / bins

        if rowCount > 0 {
            incoming.withUnsafeBytes { raw in
                let base = raw.baseAddress!
                let rowBytes = bins * MemoryLayout<Float>.size
                for r in 0..<rowCount {
                    headRow = (headRow + 1) % rows
                    let ptr = base.advanced(by: r * rowBytes)
                    texture.replace(
                        region: MTLRegionMake2D(0, headRow, bins, 1),
                        mipmapLevel: 0,
                        withBytes: ptr,
                        bytesPerRow: rowBytes
                    )
                }
            }
        }

        // Acquire current Metal render pass and command encoder; bail cleanly if drawable is temporarily unavailable.
        guard let passDesc = view.currentRenderPassDescriptor,
              let drawable = view.currentDrawable,
              let cmdBuf = commandQueue.makeCommandBuffer(),
              let encoder = cmdBuf.makeRenderCommandEncoder(descriptor: passDesc) else {
            return
        }

        // Pack normalized frequency/scroll uniforms and bind texture + uniform buffer to fragment stage.
        let span = KILOCW_WATERFALL_MAX_HZ - KILOCW_WATERFALL_MIN_HZ
        let lockNorm = (lockFreqHz - KILOCW_WATERFALL_MIN_HZ) / span
        let hoverNorm: Float = hoverFreqHz.map { ($0 - KILOCW_WATERFALL_MIN_HZ) / span } ?? -1.0
        var uniforms = WaterfallUniforms(
            headRowNorm: (Float(headRow) + 0.5) / Float(rows),
            lockNorm: lockNorm,
            passbandHalf: 44.0 / span,
            hoverNorm: hoverNorm,
            minDb: -90.0,
            maxDb: -12.0,
            keyDown: keyDown ? 1.0 : 0.0,
            colorMap: Float(colorMapIndex)
        )

        encoder.setRenderPipelineState(pipelineState)
        encoder.setFragmentTexture(texture, index: 0)
        encoder.setFragmentBytes(&uniforms, length: MemoryLayout<WaterfallUniforms>.size, index: 0)
        // Draw 4-vertex full-screen triangle strip generated procedurally by `waterfall_vertex`.
        encoder.drawPrimitives(type: .triangleStrip, vertexStart: 0, vertexCount: 4)
        encoder.endEncoding()

        cmdBuf.present(drawable)
        cmdBuf.commit()
    }

    /// @brief Embedded minimal Metal shader fallback compiled at runtime if bundle `Waterfall.metal` lookup is unavailable.
    private static let embeddedShaderSource = """
    #include <metal_stdlib>
    using namespace metal;
    struct VertexOut { float4 position [[position]]; float2 uv; };
    struct WaterfallUniforms {
        float headRowNorm; float lockNorm; float passbandHalf; float hoverNorm;
        float minDb; float maxDb; float keyDown; float padding;
    };
    vertex VertexOut waterfall_vertex(uint vid [[vertex_id]]) {
        constexpr float2 pos[4] = { float2(-1,-1), float2(1,-1), float2(-1,1), float2(1,1) };
        constexpr float2 uv[4]  = { float2(0,1), float2(1,1), float2(0,0), float2(1,0) };
        VertexOut o; o.position = float4(pos[vid], 0, 1); o.uv = uv[vid]; return o;
    }
    fragment float4 waterfall_fragment(VertexOut in [[stage_in]], texture2d<float, access::sample> wfTex [[texture(0)]], constant WaterfallUniforms& u [[buffer(0)]]) {
        constexpr sampler s(address::clamp_to_edge, filter::linear);
        float v = fract(u.headRowNorm - in.uv.y + 1.0);
        float db = wfTex.sample(s, float2(in.uv.x, v)).r;
        float t = pow(clamp((db - u.minDb) / max(u.maxDb - u.minDb, 1.0), 0.0, 1.0), 0.88);
        float3 col = mix(float3(0.025, 0.035, 0.06), float3(1.0, 0.72, 0.12), t);
        if (abs(in.uv.x - u.lockNorm) < 0.0022) col = float3(1.0, 0.72, 0.12);
        return float4(col, 1.0);
    }
    """
}

/// @brief SwiftUI `NSViewRepresentable` bridge embedding `InteractiveWaterfallMTKView` and synchronizing render uniforms.
struct MetalWaterfallCanvas: NSViewRepresentable {
    // MARK: - Inputs & Callbacks

    /// @brief Thread-safe FFT ring buffer consumed by `WaterfallRenderer`.
    let buffer: WaterfallBuffer
    /// @brief Active locked CW pitch in Hz.
    let lockFreqHz: Float
    /// @brief Live RX key-down state forwarded to shader uniforms.
    let keyDown: Bool
    /// @brief Selected waterfall colormap index (`0..3`).
    let colorMapIndex: Int
    /// @brief Two-way binding updating the SwiftUI hover tooltip whenever pointer moves over the canvas.
    @Binding var hoverFreqHz: Float?
    /// @brief Callback invoked when operator clicks or drags to lock a frequency.
    let onSelectFrequency: (Float) -> Void
    /// @brief Callback invoked when operator scrolls to nudge frequency by +/- 5 Hz.
    let onNudgeFrequency: (Float) -> Void

    /// @brief Coordinator retaining the strong reference to `WaterfallRenderer` (since `MTKView.delegate` is weak).
    final class Coordinator {
        /// @brief Strong reference keeping the `MTKViewDelegate` renderer alive for the view's lifetime.
        var renderer: WaterfallRenderer?
    }

    /// @brief Creates the SwiftUI coordinator holding the Metal renderer instance.
    /// @return Fresh `Coordinator`.
    func makeCoordinator() -> Coordinator {
        Coordinator()
    }

    /// @brief Instantiates `InteractiveWaterfallMTKView`, attaches `WaterfallRenderer`, and wires pointer callbacks.
    /// @param context Representable context supplying the coordinator.
    /// @return Configured `InteractiveWaterfallMTKView`.
    func makeNSView(context: Context) -> InteractiveWaterfallMTKView {
        let view = InteractiveWaterfallMTKView(frame: .zero, device: MTLCreateSystemDefaultDevice())
        if let renderer = WaterfallRenderer(mtkView: view, buffer: buffer) {
            context.coordinator.renderer = renderer
            view.delegate = renderer
        }
        view.onSelectFrequency = onSelectFrequency
        view.onNudgeFrequency = onNudgeFrequency
        view.onHoverFrequency = { hz in
            DispatchQueue.main.async {
                hoverFreqHz = hz
            }
        }
        return view
    }

    /// @brief Propagates updated SwiftUI state (lock frequency, hover cursor, key-down, palette) into the Metal renderer.
    /// @param nsView Live `InteractiveWaterfallMTKView` instance.
    /// @param context Representable context holding the renderer coordinator.
    func updateNSView(_ nsView: InteractiveWaterfallMTKView, context: Context) {
        context.coordinator.renderer?.lockFreqHz = lockFreqHz
        context.coordinator.renderer?.hoverFreqHz = hoverFreqHz
        context.coordinator.renderer?.keyDown = keyDown
        context.coordinator.renderer?.colorMapIndex = colorMapIndex
    }
}

/// @brief Complete waterfall panel combining the 200–1,200 Hz frequency ruler, locked frequency pill,
///        interactive Metal spectrogram canvas, hover readout, and docked vertical audio level strip.
struct WaterfallPanelView: View {
    // MARK: - Observed ViewModel & Hover State

    /// @brief Shared reactive ViewModel supplying waterfall FFT rows, lock frequency, colormap, and audio metrics.
    @ObservedObject var vm: EngineViewModel
    /// @brief Live frequency (Hz) under the user's pointer, or `nil` when not hovering over the canvas.
    @State private var hoverFreqHz: Float? = nil

    /// @brief Static major gridline frequency ticks rendered along the top ruler (200 Hz intervals).
    private let tickFreqs: [Int] = [200, 400, 600, 800, 1000, 1200]

    // MARK: - View Body

    /// @brief Composes the ruler + Metal waterfall stack alongside the right-docked vertical audio level meter.
    var body: some View {
        HStack(spacing: 0) {
            VStack(spacing: 0) {
                // Section 1: Frequency ruler strip (200–1,200 Hz ticks + dynamic locked-pitch indicator pill).
                GeometryReader { geo in
                    ZStack(alignment: .leading) {
                        Color(red: 0.055, green: 0.075, blue: 0.11)

                        ForEach(tickFreqs, id: \.self) { hz in
                            let norm = CGFloat(Float(hz) - KILOCW_WATERFALL_MIN_HZ) /
                                CGFloat(KILOCW_WATERFALL_MAX_HZ - KILOCW_WATERFALL_MIN_HZ)
                            let x = norm * geo.size.width
                            Text("\(hz)")
                                .font(.system(size: 10, weight: .medium, design: .monospaced))
                                .foregroundColor(Color(white: 0.58))
                                .position(x: min(max(x, 18), geo.size.width - 20), y: 10)
                        }

                        // Active lock frequency indicator pill (turns green during RX key-down, amber when idle).
                        let lockNorm = CGFloat(vm.lockFreqHz - KILOCW_WATERFALL_MIN_HZ) /
                            CGFloat(KILOCW_WATERFALL_MAX_HZ - KILOCW_WATERFALL_MIN_HZ)
                        let lockX = min(max(lockNorm * geo.size.width, 36), geo.size.width - 36)
                        Text("\(Int(vm.lockFreqHz.rounded())) Hz")
                            .font(.system(size: 10, weight: .bold, design: .monospaced))
                            .foregroundColor(.black)
                            .padding(.horizontal, 6)
                            .padding(.vertical, 1)
                            .background(vm.isRxKeyDown ? Color.green : Color(red: 1.0, green: 0.72, blue: 0.14))
                            .cornerRadius(3)
                            .position(x: lockX, y: 10)
                    }
                }
                .frame(height: 20)

                // Section 2: Hardware-accelerated Metal waterfall canvas + non-interactive HUD hint badge.
                ZStack(alignment: .topTrailing) {
                    MetalWaterfallCanvas(
                        buffer: vm.waterfallBuffer,
                        lockFreqHz: vm.lockFreqHz,
                        keyDown: vm.isRxKeyDown,
                        colorMapIndex: vm.waterfallColorMap.rawValue,
                        hoverFreqHz: $hoverFreqHz,
                        onSelectFrequency: { vm.setLockFrequency($0) },
                        onNudgeFrequency: { vm.nudgeLockFrequency($0) }
                    )

                    HStack(spacing: 8) {
                        if let h = hoverFreqHz {
                            Text("CURSOR \(Int(h.rounded())) Hz")
                                .font(.system(size: 10, weight: .semibold, design: .monospaced))
                                .foregroundColor(Color(red: 0.65, green: 0.88, blue: 1.0))
                        }
                        Text("Click to lock  •  Scroll / ←→ ±5 Hz")
                            .font(.system(size: 10, weight: .regular, design: .monospaced))
                            .foregroundColor(Color(white: 0.65))
                    }
                    .padding(.horizontal, 8)
                    .padding(.vertical, 3)
                    .background(Color.black.opacity(0.55))
                    .cornerRadius(4)
                    .padding(6)
                    .allowsHitTesting(false)
                }
            }

            // Section 3: Slim Vertical Incoming Audio Level Meter Strip docked right beside the waterfall.
            VerticalWaterfallAudioMeter(
                rmsDb: vm.rmsDb,
                peakDb: vm.peakDb,
                clipping: vm.isClipping
            )
            .frame(width: 26)
        }
        .overlay(
            RoundedRectangle(cornerRadius: 6)
                .stroke(Color.white.opacity(0.10), lineWidth: 1)
        )
        .clipShape(RoundedRectangle(cornerRadius: 6))
    }
}

/// @brief Vertical 24-segment real-time RMS + Peak-Hold Audio Level Strip with top 0 dBFS clipping LED and numeric dB readout.
private struct VerticalWaterfallAudioMeter: View {
    // MARK: - Meter Inputs & Constants

    /// @brief Current RMS input level in dBFS.
    let rmsDb: Float
    /// @brief Decaying peak-hold input level in dBFS.
    let peakDb: Float
    /// @brief `true` when input headroom reaches 0 dBFS clipping.
    let clipping: Bool

    /// @brief Number of discrete LED segments stacked vertically from -60 dBFS to 0 dBFS.
    private let segmentCount = 24

    // MARK: - Scaling & Color Mapping

    /// @brief Maps `[-60 dBFS, 0 dBFS]` linearly onto `[0.0, 1.0]`.
    /// @param db Input level in dBFS.
    /// @return Clamped normalized scalar in `[0.0, 1.0]`.
    private func dbToNorm(_ db: Float) -> CGFloat {
        // Map [-60 dBFS, 0 dBFS] -> [0, 1]
        let clamped = min(max(db, -60.0), 0.0)
        return CGFloat((clamped + 60.0) / 60.0)
    }

    /// @brief Returns the segment LED color by height fraction (green <70%, yellow 70–90%, red >=90%).
    /// @param idx Zero-based segment index counting upward from the bottom (-60 dBFS).
    /// @return SwiftUI `Color` for the lit segment.
    private func segmentColor(indexFromBottom idx: Int) -> Color {
        let frac = Double(idx + 1) / Double(segmentCount)
        if frac >= 0.90 {
            return Color.red
        } else if frac >= 0.70 {
            return Color(red: 1.0, green: 0.80, blue: 0.12)
        } else {
            return Color(red: 0.18, green: 0.88, blue: 0.48)
        }
    }

    // MARK: - View Body

    /// @brief Renders the top `0dB` clip badge, 24-segment vertical LED stack with white/red peak marker, and bottom numeric dB label.
    var body: some View {
        VStack(spacing: 3) {
            // Top 0 dBFS Clipping Indicator LED.
            Text("0dB")
                .font(.system(size: 7.5, weight: .bold, design: .monospaced))
                .foregroundColor(clipping ? .white : Color(white: 0.42))
                .frame(maxWidth: .infinity)
                .padding(.vertical, 2)
                .background(clipping ? Color.red : Color.black.opacity(0.55))
                .cornerRadius(2)

            // Segmented RMS + Peak-Hold LED Column.
            GeometryReader { geo in
                let rmsNorm = dbToNorm(rmsDb)
                let peakNorm = dbToNorm(peakDb)
                let activeSegments = Int((rmsNorm * CGFloat(segmentCount)).rounded(.down))
                let peakSegment = Int((peakNorm * CGFloat(segmentCount)).rounded(.down)) - 1

                VStack(spacing: 1.5) {
                    ForEach((0..<segmentCount).reversed(), id: \.self) { idx in
                        let isLit = idx < activeSegments
                        let isPeak = (peakDb > -57.0) && (idx == min(max(peakSegment, 0), segmentCount - 1))
                        RoundedRectangle(cornerRadius: 1)
                            .fill(
                                isPeak
                                    ? (idx >= Int(Double(segmentCount) * 0.9) ? Color.red : Color.white)
                                    : (isLit ? segmentColor(indexFromBottom: idx) : Color.white.opacity(0.07))
                            )
                    }
                }
                .frame(width: geo.size.width, height: geo.size.height)
            }

            // Bottom live dB numeric micro-readout (`-∞` below -60 dBFS).
            Text(rmsDb <= -60.0 ? "-∞" : String(format: "%.0f", rmsDb))
                .font(.system(size: 7.5, weight: .semibold, design: .monospaced))
                .foregroundColor(clipping ? .red : Color(white: 0.58))
                .lineLimit(1)
        }
        .padding(.horizontal, 3)
        .padding(.vertical, 4)
        .background(Color(red: 0.045, green: 0.06, blue: 0.09))
        .overlay(
            Rectangle()
                .frame(width: 1)
                .foregroundColor(Color.white.opacity(0.08)),
            alignment: .leading
        )
        .help(String(format: "Incoming Audio Level — RMS: %.1f dBFS, Peak: %.1f dBFS", rmsDb, peakDb))
    }
}
