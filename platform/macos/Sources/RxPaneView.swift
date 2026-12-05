// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 John Durham (KD8UFZ)

import AppKit
import SwiftUI

/// High-legibility monospace RX Decoded Text Stream with live WPM badge,
/// auto-scroll lock, clear button, and double-click / right-click token capture
/// straight into the QSO Logger.
struct RxPaneView: View {
    @ObservedObject var vm: EngineViewModel

    private var tokens: [String] {
        vm.rxText
            .split(whereSeparator: { $0.isWhitespace })
            .map(String.init)
    }

    var body: some View {
        VStack(spacing: 0) {
            // RX Header Bar
            HStack(spacing: 8) {
                // Live Lock / Keying LED
                HStack(spacing: 5) {
                    Circle()
                        .fill(vm.isRxKeyDown ? Color.green : (vm.isSignalLocked ? Color.cyan : Color(white: 0.3)))
                        .frame(width: 8, height: 8)
                    Text("RX STREAM")
                        .font(.system(size: 11, weight: .bold, design: .monospaced))
                        .foregroundColor(.white)
                }

                // Live WPM Readout Badge
                Text("\(Int(vm.estimatedWpm.rounded())) WPM")
                    .font(.system(size: 11, weight: .bold, design: .monospaced))
                    .foregroundColor(.black)
                    .padding(.horizontal, 7)
                    .padding(.vertical, 2)
                    .background(vm.isSignalLocked ? Color(red: 0.22, green: 0.85, blue: 0.45) : Color(red: 1.0, green: 0.72, blue: 0.14))
                    .cornerRadius(4)

                // SNR Readout
                Text(String(format: "SNR %+.0f dB", vm.snrDb))
                    .font(.system(size: 10.5, weight: .medium, design: .monospaced))
                    .foregroundColor(vm.snrDb >= vm.squelchDb ? Color.cyan : Color(white: 0.5))

                Spacer()

                // Compact Squelch Adjustment
                HStack(spacing: 4) {
                    Text("SQL")
                        .font(.system(size: 9.5, weight: .semibold, design: .monospaced))
                        .foregroundColor(Color(white: 0.5))
                    Slider(
                        value: Binding(
                            get: { Double(vm.squelchDb) },
                            set: { vm.setSquelchDb(Float($0)) }
                        ),
                        in: 6.0...24.0
                    )
                    .frame(width: 64)
                    .controlSize(.mini)
                }
                .help("Adaptive noise-floor squelch threshold (dB)")

                // Auto-Scroll Lock Toggle
                Button(action: { vm.autoScrollRx.toggle() }) {
                    Image(systemName: vm.autoScrollRx ? "arrow.down.to.line" : "pause.fill")
                        .font(.system(size: 10.5, weight: .semibold))
                        .foregroundColor(vm.autoScrollRx ? Color.cyan : Color.orange)
                        .padding(4)
                        .background(Color.white.opacity(0.07))
                        .cornerRadius(4)
                }
                .buttonStyle(.plain)
                .help(vm.autoScrollRx ? "Auto-scroll locked to bottom (click to pause)" : "Auto-scroll paused")

                // One-Click Clear
                Button(action: { vm.clearRxText() }) {
                    Text("Clear")
                        .font(.system(size: 10.5, weight: .medium, design: .monospaced))
                        .foregroundColor(Color(white: 0.75))
                        .padding(.horizontal, 7)
                        .padding(.vertical, 3)
                        .background(Color.white.opacity(0.08))
                        .cornerRadius(4)
                }
                .buttonStyle(.plain)
            }
            .padding(.horizontal, 10)
            .padding(.vertical, 6)
            .background(Color(red: 0.08, green: 0.105, blue: 0.15))

            Divider().background(Color.white.opacity(0.08))

            // Decoded Monospace Token Stream
            ScrollViewReader { proxy in
                ScrollView {
                    if tokens.isEmpty {
                        VStack(alignment: .leading, spacing: 6) {
                            Text("Waiting for CW signal at \(Int(vm.lockFreqHz.rounded())) Hz…")
                                .font(.system(size: 14, weight: .medium, design: .monospaced))
                                .foregroundColor(Color(white: 0.45))
                            Text("Click any trace on the waterfall, enable Test Signal, or press ⌘I to compose TX.")
                                .font(.system(size: 11.5, design: .monospaced))
                                .foregroundColor(Color(white: 0.35))
                        }
                        .frame(maxWidth: .infinity, alignment: .leading)
                        .padding(14)
                    } else {
                        TokenFlowLayout(spacing: 6, rowSpacing: 5) {
                            ForEach(Array(tokens.enumerated()), id: \.offset) { idx, token in
                                RxTokenChip(token: token, vm: vm)
                                    .id(idx)
                            }
                        }
                        .frame(maxWidth: .infinity, alignment: .leading)
                        .padding(12)

                        Color.clear
                            .frame(height: 1)
                            .id("RX_BOTTOM")
                    }
                }
                .onChange(of: vm.rxText) { _ in
                    if vm.autoScrollRx {
                        withAnimation(.easeOut(duration: 0.08)) {
                            proxy.scrollTo("RX_BOTTOM", anchor: .bottom)
                        }
                    }
                }
            }
            .background(Color(red: 0.04, green: 0.055, blue: 0.08))

            // Subtle Token Capture Footer
            HStack {
                Text("Double-click token → Callsign  •  Right-click → Callsign / RST / Notes")
                    .font(.system(size: 9.5, design: .monospaced))
                    .foregroundColor(Color(white: 0.42))
                Spacer()
                Text("⌘I / ^I TX")
                    .font(.system(size: 9.5, weight: .semibold, design: .monospaced))
                    .foregroundColor(Color(red: 1.0, green: 0.72, blue: 0.14).opacity(0.8))
            }
            .padding(.horizontal, 10)
            .padding(.vertical, 4)
            .background(Color(red: 0.06, green: 0.08, blue: 0.115))
        }
        .overlay(
            RoundedRectangle(cornerRadius: 6)
                .stroke(Color.white.opacity(0.10), lineWidth: 1)
        )
        .clipShape(RoundedRectangle(cornerRadius: 6))
    }
}

private struct RxTokenChip: View {
    let token: String
    @ObservedObject var vm: EngineViewModel
    @State private var hovering = false

    private var looksLikeCallsign: Bool {
        let letters = token.filter(\.isLetter).count
        let digits = token.filter(\.isNumber).count
        return token.count >= 3 && token.count <= 10 && letters >= 2 && digits >= 1
    }

    var body: some View {
        Text(token)
            .font(.system(size: 16, weight: looksLikeCallsign ? .bold : .medium, design: .monospaced))
            .foregroundColor(looksLikeCallsign ? Color(red: 1.0, green: 0.80, blue: 0.25) : Color(red: 0.86, green: 0.94, blue: 0.92))
            .padding(.horizontal, 4)
            .padding(.vertical, 1)
            .background(hovering ? Color.cyan.opacity(0.22) : Color.clear)
            .cornerRadius(3)
            .onHover { hovering = $0 }
            .onTapGesture(count: 2) {
                vm.captureTokenAsCallsign(token)
            }
            .contextMenu {
                Button("Send to Callsign") {
                    vm.captureTokenAsCallsign(token)
                }
                Button("Send to RST Rcvd") {
                    vm.captureTokenAsRstRcvd(token)
                }
                Button("Append to Notes") {
                    vm.appendTokenToNotes(token)
                }
                Divider()
                Button("Copy Token") {
                    NSPasteboard.general.clearContents()
                    NSPasteboard.general.setString(token, forType: .string)
                }
            }
    }
}

/// Lightweight wrapping flow layout for interactive monospace CW tokens (macOS 13+).
private struct TokenFlowLayout: Layout {
    var spacing: CGFloat = 6
    var rowSpacing: CGFloat = 4

    func sizeThatFits(proposal: ProposedViewSize, subviews: Subviews, cache: inout ()) -> CGSize {
        let maxW = proposal.width ?? 600
        var x: CGFloat = 0
        var y: CGFloat = 0
        var rowH: CGFloat = 0

        for view in subviews {
            let sz = view.sizeThatFits(.unspecified)
            if x + sz.width > maxW && x > 0 {
                x = 0
                y += rowH + rowSpacing
                rowH = 0
            }
            rowH = max(rowH, sz.height)
            x += sz.width + spacing
        }
        return CGSize(width: maxW, height: y + rowH)
    }

    func placeSubviews(in bounds: CGRect, proposal: ProposedViewSize, subviews: Subviews, cache: inout ()) {
        var x = bounds.minX
        var y = bounds.minY
        var rowH: CGFloat = 0

        for view in subviews {
            let sz = view.sizeThatFits(.unspecified)
            if x + sz.width > bounds.maxX && x > bounds.minX {
                x = bounds.minX
                y += rowH + rowSpacing
                rowH = 0
            }
            view.place(at: CGPoint(x: x, y: y), proposal: ProposedViewSize(sz))
            rowH = max(rowH, sz.height)
            x += sz.width + spacing
        }
    }
}
