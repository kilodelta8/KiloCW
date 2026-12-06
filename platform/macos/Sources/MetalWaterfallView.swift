// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 John Durham (KD8UFZ)

import AppKit
import Metal
import MetalKit
import SwiftUI

private struct WaterfallUniforms {
    var headRowNorm: Float
    var lockNorm: Float
    var passbandHalf: Float
    var hoverNorm: Float
    var minDb: Float
    var maxDb: Float
    var keyDown: Float
    var colorMap: Float
}

/// Interactive Metal MTKView subclass supporting Click-to-Lock, drag-to-tune,
/// scroll-wheel fine tuning (+/- 5 Hz), and hover frequency tracking.
final class InteractiveWaterfallMTKView: MTKView {
    var onSelectFrequency: ((Float) -> Void)?
    var onNudgeFrequency: ((Float) -> Void)?
    var onHoverFrequency: ((Float?) -> Void)?

    private var trackingArea: NSTrackingArea?
    private var scrollAccum: CGFloat = 0

    override var acceptsFirstResponder: Bool { true }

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

    private func frequencyForPoint(_ pt: NSPoint) -> Float {
        let w = max(bounds.width, 1.0)
        let norm = Float(min(max(pt.x / w, 0.0), 1.0))
        return KILOCW_WATERFALL_MIN_HZ + norm * (KILOCW_WATERFALL_MAX_HZ - KILOCW_WATERFALL_MIN_HZ)
    }

    override func mouseDown(with event: NSEvent) {
        let pt = convert(event.locationInWindow, from: nil)
        onSelectFrequency?(frequencyForPoint(pt))
    }

    override func mouseDragged(with event: NSEvent) {
        let pt = convert(event.locationInWindow, from: nil)
        onSelectFrequency?(frequencyForPoint(pt))
    }

    override func mouseMoved(with event: NSEvent) {
        let pt = convert(event.locationInWindow, from: nil)
        onHoverFrequency?(frequencyForPoint(pt))
    }

    override func mouseExited(with event: NSEvent) {
        onHoverFrequency?(nil)
    }

    override func scrollWheel(with event: NSEvent) {
        let delta = abs(event.scrollingDeltaX) > abs(event.scrollingDeltaY)
            ? event.scrollingDeltaX
            : event.scrollingDeltaY
        if event.hasPreciseScrollingDeltas {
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

final class WaterfallRenderer: NSObject, MTKViewDelegate {
    private let device: MTLDevice
    private let commandQueue: MTLCommandQueue
    private let pipelineState: MTLRenderPipelineState
    private let texture: MTLTexture
    private let buffer: WaterfallBuffer

    private var headRow: Int = 0
    var lockFreqHz: Float = 700.0
    var hoverFreqHz: Float?
    var keyDown: Bool = false
    var colorMapIndex: Int = 0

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

        // Load Waterfall.metal from app bundle (or compile source directly — zero Xcode-GUI dependency)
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

        // Initialize texture with quiet noise floor (-96 dBFS)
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

    func mtkView(_ view: MTKView, drawableSizeWillChange size: CGSize) {}

    func draw(in view: MTKView) {
        // Upload newly produced FFT rows into the GPU ring-buffer texture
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
        encoder.drawPrimitives(type: .triangleStrip, vertexStart: 0, vertexCount: 4)
        encoder.endEncoding()

        cmdBuf.present(drawable)
        cmdBuf.commit()
    }

    // Fallback copy in case bundle resource lookup is bypassed during dev runs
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

struct MetalWaterfallCanvas: NSViewRepresentable {
    let buffer: WaterfallBuffer
    let lockFreqHz: Float
    let keyDown: Bool
    let colorMapIndex: Int
    @Binding var hoverFreqHz: Float?
    let onSelectFrequency: (Float) -> Void
    let onNudgeFrequency: (Float) -> Void

    final class Coordinator {
        var renderer: WaterfallRenderer?
    }

    func makeCoordinator() -> Coordinator {
        Coordinator()
    }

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

    func updateNSView(_ nsView: InteractiveWaterfallMTKView, context: Context) {
        context.coordinator.renderer?.lockFreqHz = lockFreqHz
        context.coordinator.renderer?.hoverFreqHz = hoverFreqHz
        context.coordinator.renderer?.keyDown = keyDown
        context.coordinator.renderer?.colorMapIndex = colorMapIndex
    }
}

/// Complete waterfall panel with frequency ruler (200 - 1200 Hz), locked frequency pill,
/// hover tooltip, click-to-lock / scroll-wheel interaction, and docked vertical audio level strip.
struct WaterfallPanelView: View {
    @ObservedObject var vm: EngineViewModel
    @State private var hoverFreqHz: Float? = nil

    private let tickFreqs: [Int] = [200, 400, 600, 800, 1000, 1200]

    var body: some View {
        HStack(spacing: 0) {
            VStack(spacing: 0) {
                // Frequency ruler strip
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

                        // Active lock frequency indicator pill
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

                // Hardware-accelerated Metal waterfall canvas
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

            // Slim Vertical Incoming Audio Level Meter Strip docked right beside the waterfall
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

/// Vertical real-time RMS + Peak-Hold Audio Level Strip with 0 dBFS clipping LED.
private struct VerticalWaterfallAudioMeter: View {
    let rmsDb: Float
    let peakDb: Float
    let clipping: Bool

    private let segmentCount = 24

    private func dbToNorm(_ db: Float) -> CGFloat {
        // Map [-60 dBFS, 0 dBFS] -> [0, 1]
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
        VStack(spacing: 3) {
            // Top 0 dBFS Clipping Indicator LED
            Text("0dB")
                .font(.system(size: 7.5, weight: .bold, design: .monospaced))
                .foregroundColor(clipping ? .white : Color(white: 0.42))
                .frame(maxWidth: .infinity)
                .padding(.vertical, 2)
                .background(clipping ? Color.red : Color.black.opacity(0.55))
                .cornerRadius(2)

            // Segmented RMS + Peak-Hold Column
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

            // Bottom live dB numeric micro-readout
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
