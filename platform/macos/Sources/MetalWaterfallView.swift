//---------------------------------------------
// @file: platform/macos/Sources/MetalWaterfallView.swift
// @author: John Durham (KD8UFZ)
// @date: 2026-12-23
// @description: Low-power integrated-GPU Metal spectrogram waterfall view (20 fps event-driven), dynamic bandwidth passband cursor, pointer/scroll tuning handler, frequency ruler, and Canvas vertical audio meter.
// @andMore: Prefers isLowPower Metal device so dual-GPU Intel MacBook Pros stay cool on integrated graphics; isolates 15 Hz meter and keyDown telemetry into leaf views.
// @license: SPDX-License-Identifier: GPL-3.0-or-later
//---------------------------------------------

import AppKit
import Metal
import MetalKit
import SwiftUI

/// @brief Swift mirror of `WaterfallUniforms` in `Waterfall.metal` (fragment buffer 0).
private struct WaterfallUniforms {
    /// @brief Normalized V-coordinate of the newest ring-buffer row in `[0, 1)`.
    var headRowNorm: Float
    /// @brief Normalized U-coordinate of the locked CW frequency in `[0, 1]`.
    var lockNorm: Float
    /// @brief Half-width of the decoder passband in UV units.
    var passbandHalf: Float
    /// @brief Normalized U-coordinate of the cursor frequency in `[0, 1]`, or `< 0` when inactive.
    var hoverNorm: Float
    /// @brief Noise-floor clamp in dBFS (e.g. `-90.0`).
    var minDb: Float
    /// @brief Full-scale clamp in dBFS (e.g. `-12.0`).
    var maxDb: Float
    /// @brief `1.0` when the decoder sees key-down carrier energy, else `0.0`.
    var keyDown: Float
    /// @brief Colormap index (`0=PhosphorThermal`, `1=NightCyan`, `2=MonochromeGreen`, `3=AmberClassic`).
    var colorMap: Float
}

/// @brief `MTKView` subclass handling click-to-lock, drag-to-tune, +/- 5 Hz scroll tuning, and hover tracking.
final class InteractiveWaterfallMTKView: MTKView {
    // MARK: - Interaction Callbacks & Tracking State

    /// @brief Called with the frequency (Hz) on mouse-down or drag.
    var onSelectFrequency: ((Float) -> Void)?
    /// @brief Called with +/- 5 Hz on scroll-wheel ticks or trackpad swipes.
    var onNudgeFrequency: ((Float) -> Void)?
    /// @brief Called with cursor frequency (Hz), or `nil` when the pointer exits.
    var onHoverFrequency: ((Float?) -> Void)?

    /// @brief AppKit tracking area for hover events.
    private var trackingArea: NSTrackingArea?
    /// @brief Accumulates high-resolution trackpad scroll deltas into 5 Hz steps.
    private var scrollAccum: CGFloat = 0

    // MARK: - AppKit Responder & Pointer Overrides

    /// @brief Accepts first responder for direct pointer and key events.
    override var acceptsFirstResponder: Bool { true }

    /// @brief Rebuilds the tracking area on resize so hover coordinates stay aligned.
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

    /// @brief Converts mouse-wheel ticks or trackpad swipes into +/- 5 Hz nudges.
    /// @param event Scroll-wheel event from AppKit.
    override func scrollWheel(with event: NSEvent) {
        // Pick whichever axis moved more so both horizontal and vertical gestures tune.
        let delta = abs(event.scrollingDeltaX) > abs(event.scrollingDeltaY)
            ? event.scrollingDeltaX
            : event.scrollingDeltaY
        if event.hasPreciseScrollingDeltas {
            // Accumulate trackpad deltas into discrete 5 Hz steps.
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
    /// @brief Active CW filter passband width in Hz (`200..750 Hz`) synced to the waterfall passband bracket width.
    var filterBandwidthHz: Float = 200.0
    /// @brief Currently hovered cursor frequency in Hz, or `nil` if pointer is outside the canvas.
    var hoverFreqHz: Float?
    /// @brief Live CW key-down detection state tinting the passband and lock reticle.
    var keyDown: Bool = false
    /// @brief Selected colormap index (`0..3`) forwarded to the fragment shader.
    var colorMapIndex: Int = 0

    // MARK: - Initialization & Shader Compilation

    /// @brief Selects a low-power integrated Metal GPU when present so dual-GPU Intel Macs never wake the discrete GPU.
    static func selectLowPowerDevice() -> MTLDevice? {
        return MTLCopyAllDevices().first(where: { $0.isLowPower }) ?? MTLCreateSystemDefaultDevice()
    }

    /// @brief Initializes the low-power Metal device, compiles `Waterfall.metal`, builds the render pipeline,
    ///        and configures event-driven 20 fps rendering (`isPaused = true`, `enableSetNeedsDisplay = true`).
    /// @param mtkView Target `MTKView`.
    /// @param buffer Shared `WaterfallBuffer` drained on each demand-driven `draw(in:)` call.
    /// @return Initialized renderer, or `nil` if Metal initialization or shader compilation fails.
    init?(mtkView: MTKView, buffer: WaterfallBuffer) {
        guard let device = mtkView.device ?? Self.selectLowPowerDevice(),
              let queue = device.makeCommandQueue() else {
            return nil
        }
        self.device = device
        self.commandQueue = queue
        self.buffer = buffer
        mtkView.device = device
        mtkView.colorPixelFormat = .bgra8Unorm
        mtkView.clearColor = MTLClearColor(red: 0.025, green: 0.035, blue: 0.06, alpha: 1.0)
        // Event-driven 20 fps cap: redraws only when new FFT rows arrive or tuning/hover state changes.
        mtkView.preferredFramesPerSecond = 20
        mtkView.isPaused = true
        mtkView.enableSetNeedsDisplay = true

        // Prefer bundled Waterfall.metal source so CLI builds work without precompiling a .metallib in Xcode.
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

        // Single-channel R32Float keeps raw dBFS values unquantized on the GPU.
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

        // Pre-fill with -96 dBFS so the initial canvas starts dark.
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

    /// @brief Uploads pending FFT rows into the circular GPU texture and draws the waterfall quad.
    /// @param view Target `MTKView`.
    func draw(in view: MTKView) {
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

        guard let passDesc = view.currentRenderPassDescriptor,
              let drawable = view.currentDrawable,
              let cmdBuf = commandQueue.makeCommandBuffer(),
              let encoder = cmdBuf.makeRenderCommandEncoder(descriptor: passDesc) else {
            return
        }

        let span = KILOCW_WATERFALL_MAX_HZ - KILOCW_WATERFALL_MIN_HZ
        let lockNorm = (lockFreqHz - KILOCW_WATERFALL_MIN_HZ) / span
        let hoverNorm: Float = hoverFreqHz.map { ($0 - KILOCW_WATERFALL_MIN_HZ) / span } ?? -1.0
        var uniforms = WaterfallUniforms(
            headRowNorm: (Float(headRow) + 0.5) / Float(rows),
            lockNorm: lockNorm,
            passbandHalf: (filterBandwidthHz * 0.5) / span,
            hoverNorm: hoverNorm,
            minDb: -90.0,
            maxDb: -12.0,
            keyDown: keyDown ? 1.0 : 0.0,
            colorMap: Float(colorMapIndex)
        )

        encoder.setRenderPipelineState(pipelineState)
        encoder.setFragmentTexture(texture, index: 0)
        encoder.setFragmentBytes(&uniforms, length: MemoryLayout<WaterfallUniforms>.size, index: 0)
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
    /// @brief Active CW filter passband width in Hz (`200..750 Hz`).
    let filterBandwidthHz: Float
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

    /// @brief Instantiates `InteractiveWaterfallMTKView` on the low-power Metal device, attaches `WaterfallRenderer`,
    ///        and wires demand-driven redraws on incoming FFT rows and pointer events.
    /// @param context Representable context supplying the coordinator.
    /// @return Configured `InteractiveWaterfallMTKView`.
    func makeNSView(context: Context) -> InteractiveWaterfallMTKView {
        let view = InteractiveWaterfallMTKView(frame: .zero, device: WaterfallRenderer.selectLowPowerDevice())
        if let renderer = WaterfallRenderer(mtkView: view, buffer: buffer) {
            context.coordinator.renderer = renderer
            view.delegate = renderer
        }
        buffer.onRowsPushed = { [weak view] in
            guard let v = view else { return }
            v.setNeedsDisplay(v.bounds)
        }
        view.onSelectFrequency = onSelectFrequency
        view.onNudgeFrequency = onNudgeFrequency
        view.onHoverFrequency = { hz in
            DispatchQueue.main.async {
                hoverFreqHz = hz
            }
        }
        view.setNeedsDisplay(view.bounds)
        return view
    }

    /// @brief Propagates updated SwiftUI state into the Metal renderer and requests a redraw only when values change.
    /// @param nsView Live `InteractiveWaterfallMTKView` instance.
    /// @param context Representable context holding the renderer coordinator.
    func updateNSView(_ nsView: InteractiveWaterfallMTKView, context: Context) {
        guard let r = context.coordinator.renderer else { return }
        let changed = (r.lockFreqHz != lockFreqHz) ||
            (r.filterBandwidthHz != filterBandwidthHz) ||
            (r.hoverFreqHz != hoverFreqHz) ||
            (r.keyDown != keyDown) ||
            (r.colorMapIndex != colorMapIndex)
        if changed {
            r.lockFreqHz = lockFreqHz
            r.filterBandwidthHz = filterBandwidthHz
            r.hoverFreqHz = hoverFreqHz
            r.keyDown = keyDown
            r.colorMapIndex = colorMapIndex
            nsView.setNeedsDisplay(nsView.bounds)
        }
    }
}

/// @brief Leaf view observing only `TelemetryViewModel.isRxKeyDown` for the ruler lock badge.
private struct WaterfallLockBadge: View {
    @ObservedObject var telemetry: TelemetryViewModel
    let lockFreqHz: Float
    let width: CGFloat

    var body: some View {
        let lockNorm = CGFloat(lockFreqHz - KILOCW_WATERFALL_MIN_HZ) /
            CGFloat(KILOCW_WATERFALL_MAX_HZ - KILOCW_WATERFALL_MIN_HZ)
        let lockX = min(max(lockNorm * width, 36), width - 36)
        Text("\(Int(lockFreqHz.rounded())) Hz")
            .font(.system(size: 10, weight: .bold, design: .monospaced))
            .foregroundColor(.black)
            .padding(.horizontal, 6)
            .padding(.vertical, 1)
            .background(telemetry.isRxKeyDown ? Color.green : Color(red: 1.0, green: 0.72, blue: 0.14))
            .cornerRadius(3)
            .position(x: lockX, y: 10)
    }
}

/// @brief Leaf wrapper forwarding `TelemetryViewModel.isRxKeyDown` to `MetalWaterfallCanvas` without invalidating parent panels.
private struct WaterfallCanvasTelemetryHost: View {
    @ObservedObject var telemetry: TelemetryViewModel
    let buffer: WaterfallBuffer
    let lockFreqHz: Float
    let filterBandwidthHz: Float
    let colorMapIndex: Int
    @Binding var hoverFreqHz: Float?
    let onSelectFrequency: (Float) -> Void
    let onNudgeFrequency: (Float) -> Void

    var body: some View {
        MetalWaterfallCanvas(
            buffer: buffer,
            lockFreqHz: lockFreqHz,
            filterBandwidthHz: filterBandwidthHz,
            keyDown: telemetry.isRxKeyDown,
            colorMapIndex: colorMapIndex,
            hoverFreqHz: $hoverFreqHz,
            onSelectFrequency: onSelectFrequency,
            onNudgeFrequency: onNudgeFrequency
        )
    }
}

/// @brief Waterfall panel combining the 200-1,200 Hz ruler, Metal canvas, hover readout, and vertical audio meter.
struct WaterfallPanelView: View {
    // MARK: - Observed ViewModel & Hover State

    /// @brief Shared ViewModel supplying FFT rows, lock frequency, filter bandwidth, and colormap.
    @ObservedObject var vm: EngineViewModel
    /// @brief Frequency (Hz) under the pointer, or `nil` when not hovering.
    @State private var hoverFreqHz: Float? = nil

    /// @brief Major frequency tick marks along the top ruler (200 Hz steps).
    private let tickFreqs: [Int] = [200, 400, 600, 800, 1000, 1200]

    // MARK: - View Body

    /// @brief Ruler + Metal canvas paired with the right-docked vertical audio meter.
    var body: some View {
        HStack(spacing: 0) {
            VStack(spacing: 0) {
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

                        WaterfallLockBadge(
                            telemetry: vm.telemetry,
                            lockFreqHz: vm.lockFreqHz,
                            width: geo.size.width
                        )
                    }
                }
                .frame(height: 20)

                ZStack(alignment: .topTrailing) {
                    WaterfallCanvasTelemetryHost(
                        telemetry: vm.telemetry,
                        buffer: vm.waterfallBuffer,
                        lockFreqHz: vm.lockFreqHz,
                        filterBandwidthHz: vm.filterBandwidthHz,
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
                        Text("BW \(Int(vm.filterBandwidthHz.rounded())) Hz  •  Click to lock  •  Scroll / ←→ ±5 Hz")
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

            VerticalWaterfallAudioMeter(telemetry: vm.telemetry)
                .frame(width: 26)
        }
        .overlay(
            RoundedRectangle(cornerRadius: 6)
                .stroke(Color.white.opacity(0.10), lineWidth: 1)
        )
        .clipShape(RoundedRectangle(cornerRadius: 6))
    }
}

/// @brief Lightweight Canvas-drawn 24-segment vertical RMS + peak-hold meter observing ONLY `TelemetryViewModel`.
private struct VerticalWaterfallAudioMeter: View {
    @ObservedObject var telemetry: TelemetryViewModel

    private let segmentCount = 24

    private func dbToNorm(_ db: Float) -> CGFloat {
        let clamped = min(max(db, -60.0), 0.0)
        return CGFloat((clamped + 60.0) / 60.0)
    }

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

    var body: some View {
        let rmsDb = telemetry.rmsDb
        let peakDb = telemetry.peakDb
        let clipping = telemetry.isClipping

        VStack(spacing: 3) {
            Text("0dB")
                .font(.system(size: 7.5, weight: .bold, design: .monospaced))
                .foregroundColor(clipping ? .white : Color(white: 0.42))
                .frame(maxWidth: .infinity)
                .padding(.vertical, 2)
                .background(clipping ? Color.red : Color.black.opacity(0.55))
                .cornerRadius(2)

            Canvas { ctx, size in
                let rmsNorm = dbToNorm(rmsDb)
                let peakNorm = dbToNorm(peakDb)
                let activeSegments = Int((rmsNorm * CGFloat(segmentCount)).rounded(.down))
                let peakSegment = min(max(Int((peakNorm * CGFloat(segmentCount)).rounded(.down)) - 1, 0), segmentCount - 1)
                let spacing: CGFloat = 1.5
                let segH = max(1.0, (size.height - spacing * CGFloat(segmentCount - 1)) / CGFloat(segmentCount))

                for idx in 0..<segmentCount {
                    let rowFromTop = segmentCount - 1 - idx
                    let y = CGFloat(rowFromTop) * (segH + spacing)
                    let rect = CGRect(x: 0, y: y, width: size.width, height: segH)
                    let isLit = idx < activeSegments
                    let isPeak = (peakDb > -57.0) && (idx == peakSegment)
                    let fill: Color = isPeak
                        ? (idx >= Int(Double(segmentCount) * 0.9) ? Color.red : Color.white)
                        : (isLit ? segmentColor(indexFromBottom: idx) : Color.white.opacity(0.07))
                    ctx.fill(Path(roundedRect: rect, cornerRadius: 1), with: .color(fill))
                }
            }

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
