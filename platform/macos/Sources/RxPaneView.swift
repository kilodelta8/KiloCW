// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 John Durham (KD8UFZ)

import AppKit
import SwiftUI

/// Unified, Ephemeral Chat-Room Style RX/TX QSO Transcript Window.
/// - Incoming RX lines render live in Color A (phosphor cyan/green) with [HH:MMZ RX]
/// - Outgoing TX lines render live in Color B (warm amber) with [HH:MMZ TX]
/// - Double-click / right-click token capture sends callsigns/RST/notes to the QSO Logger
/// - One-click Export PDF saves a color-coded session transcript via native CoreGraphics PDF
/// - Strictly RAM-only (wiped on exit; active QSO lines embed into ADIF 3.1.4 <NOTES>)
struct RxPaneView: View {
    @ObservedObject var vm: EngineViewModel

    var body: some View {
        VStack(spacing: 0) {
            // Chat Stream Header Bar
            HStack(spacing: 8) {
                HStack(spacing: 5) {
                    Circle()
                        .fill(vm.isTxKeyDown ? Color.red : (vm.isRxKeyDown ? Color.green : (vm.isSignalLocked ? Color.cyan : Color(white: 0.3))))
                        .frame(width: 8, height: 8)
                    Text("QSO CHAT STREAM")
                        .font(.system(size: 11, weight: .bold, design: .monospaced))
                        .foregroundColor(.white)
                }

                // Live WPM Readout Badge
                Text("\(Int(vm.estimatedWpm.rounded())) WPM")
                    .font(.system(size: 10.5, weight: .bold, design: .monospaced))
                    .foregroundColor(.black)
                    .padding(.horizontal, 7)
                    .padding(.vertical, 2)
                    .background(vm.isSignalLocked ? Color(red: 0.22, green: 0.85, blue: 0.45) : Color(red: 1.0, green: 0.72, blue: 0.14))
                    .cornerRadius(4)

                // SNR Readout
                Text(String(format: "SNR %+.0f dB", vm.snrDb))
                    .font(.system(size: 10, weight: .medium, design: .monospaced))
                    .foregroundColor(vm.snrDb >= vm.squelchDb ? Color.cyan : Color(white: 0.5))

                if !vm.chatExportToast.isEmpty {
                    Text(vm.chatExportToast)
                        .font(.system(size: 10, weight: .semibold, design: .monospaced))
                        .foregroundColor(Color(red: 0.25, green: 0.92, blue: 0.55))
                        .lineLimit(1)
                } else if !vm.watchdogStatusToast.isEmpty {
                    Text(vm.watchdogStatusToast)
                        .font(.system(size: 10, weight: .semibold, design: .monospaced))
                        .foregroundColor(Color.orange)
                        .lineLimit(1)
                }

                Spacer()

                // Compact Squelch Adjustment
                HStack(spacing: 4) {
                    Text("SQL")
                        .font(.system(size: 9, weight: .semibold, design: .monospaced))
                        .foregroundColor(Color(white: 0.5))
                    Slider(
                        value: Binding(
                            get: { Double(vm.squelchDb) },
                            set: { vm.setSquelchDb(Float($0)) }
                        ),
                        in: 6.0...24.0
                    )
                    .frame(width: 58)
                    .controlSize(.mini)
                }
                .help("Adaptive noise-floor squelch threshold (dB)")

                // Auto-Scroll Lock Toggle
                Button(action: { vm.autoScrollChat.toggle() }) {
                    Image(systemName: vm.autoScrollChat ? "arrow.down.to.line" : "pause.fill")
                        .font(.system(size: 10, weight: .semibold))
                        .foregroundColor(vm.autoScrollChat ? Color.cyan : Color.orange)
                        .padding(4)
                        .background(Color.white.opacity(0.07))
                        .cornerRadius(4)
                }
                .buttonStyle(.plain)
                .help(vm.autoScrollChat ? "Auto-scroll locked to bottom (click to pause)" : "Auto-scroll paused")

                // One-Click Export PDF Button
                Button(action: { vm.exportChatPdf() }) {
                    HStack(spacing: 4) {
                        Image(systemName: "doc.richtext")
                            .font(.system(size: 10, weight: .semibold))
                        Text("Export PDF")
                            .font(.system(size: 10, weight: .semibold, design: .monospaced))
                    }
                    .foregroundColor(Color.cyan)
                    .padding(.horizontal, 7)
                    .padding(.vertical, 3)
                    .background(Color.cyan.opacity(0.12))
                    .overlay(
                        RoundedRectangle(cornerRadius: 4)
                            .stroke(Color.cyan.opacity(0.35), lineWidth: 1)
                    )
                    .cornerRadius(4)
                }
                .buttonStyle(.plain)
                .help("Export current session's color-coded RX/TX chat transcript to PDF")

                // One-Click Clear
                Button(action: { vm.clearChat() }) {
                    Text("Clear")
                        .font(.system(size: 10, weight: .medium, design: .monospaced))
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

            // Chronological Two-Color Chat-Room Transcript
            ScrollViewReader { proxy in
                ScrollView {
                    if vm.chatMessages.isEmpty {
                        VStack(alignment: .leading, spacing: 6) {
                            Text("Waiting for CW signal at \(Int(vm.lockFreqHz.rounded())) Hz…")
                                .font(.system(size: 14, weight: .medium, design: .monospaced))
                                .foregroundColor(Color(white: 0.45))
                            Text("Click any trace on the waterfall (200–1,200 Hz), toggle Test Signal, or press ⌘I to compose TX.")
                                .font(.system(size: 11.5, design: .monospaced))
                                .foregroundColor(Color(white: 0.35))
                        }
                        .frame(maxWidth: .infinity, alignment: .leading)
                        .padding(14)
                    } else {
                        LazyVStack(alignment: .leading, spacing: 7) {
                            ForEach(vm.chatMessages) { msg in
                                ChatBubbleRowView(msg: msg, vm: vm)
                                    .id(msg.id)
                            }
                            Color.clear
                                .frame(height: 1)
                                .id("CHAT_BOTTOM")
                        }
                        .padding(10)
                    }
                }
                .onChange(of: vm.chatMessages) { _ in
                    if vm.autoScrollChat {
                        withAnimation(.easeOut(duration: 0.08)) {
                            proxy.scrollTo("CHAT_BOTTOM", anchor: .bottom)
                        }
                    }
                }
            }
            .background(Color(red: 0.04, green: 0.055, blue: 0.08))

            // Docked Inline Bottom TX Entry Bar (slides smoothly inside chat window on Ctrl+I / Cmd+I)
            if vm.isTxPaneOpen {
                InlineBottomTxBar(vm: vm)
                    .transition(.move(edge: .bottom).combined(with: .opacity))
            }

            // Footer: Token capture + Keyer status + Ephemeral RAM note
            HStack(spacing: 8) {
                Text("Double-click token → Callsign  •  Right-click → Callsign / RST / Notes")
                    .font(.system(size: 9.5, design: .monospaced))
                    .foregroundColor(Color(white: 0.42))
                Spacer()
                if !vm.isTextTxUnlocked {
                    Text("Manual Key Mode — Connect USB Keyer to Enable Text TX")
                        .font(.system(size: 9.5, weight: .semibold, design: .monospaced))
                        .foregroundColor(Color.orange.opacity(0.88))
                } else {
                    Text("Session RAM Only • Auto-links ADIF <NOTES>")
                        .font(.system(size: 9.5, design: .monospaced))
                        .foregroundColor(Color(white: 0.45))
                }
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
        .animation(.easeOut(duration: 0.15), value: vm.isTxPaneOpen)
    }
}

private struct ChatBubbleRowView: View {
    let msg: ChatMessageModel
    @ObservedObject var vm: EngineViewModel

    // Color A (RX): Crisp phosphor emerald/cyan; Color B (TX): Warm phosphor amber/cream
    private var badgeColor: Color {
        msg.isTx ? Color(red: 1.0, green: 0.72, blue: 0.14) : Color(red: 0.18, green: 0.88, blue: 0.72)
    }

    private var bubbleBg: Color {
        msg.isTx ? Color(red: 0.16, green: 0.115, blue: 0.045) : Color(red: 0.045, green: 0.12, blue: 0.125)
    }

    private var bubbleBorder: Color {
        msg.isTx ? Color(red: 1.0, green: 0.72, blue: 0.14).opacity(0.35) : Color(red: 0.18, green: 0.88, blue: 0.72).opacity(0.28)
    }

    private var tokens: [String] {
        msg.text.split(whereSeparator: { $0.isWhitespace }).map(String.init)
    }

    var body: some View {
        HStack(alignment: .top, spacing: 8) {
            // Timestamp & Direction Prefix: [17:24Z RX] or [17:25Z TX]
            Text("[\(msg.utcTime) \(msg.isTx ? "TX" : "RX")]")
                .font(.system(size: 10.5, weight: .bold, design: .monospaced))
                .foregroundColor(msg.isTx ? .black : Color(red: 0.02, green: 0.12, blue: 0.10))
                .padding(.horizontal, 6)
                .padding(.vertical, 3)
                .background(badgeColor)
                .cornerRadius(4)
                .fixedSize()

            // Live monospace token stream
            if msg.isTx {
                Text(msg.text)
                    .font(.system(size: 15, weight: .semibold, design: .monospaced))
                    .foregroundColor(Color(red: 1.0, green: 0.90, blue: 0.65))
                    .textSelection(.enabled)
                    .frame(maxWidth: .infinity, alignment: .leading)
            } else {
                TokenFlowLayout(spacing: 6, rowSpacing: 4) {
                    ForEach(Array(tokens.enumerated()), id: \.offset) { _, token in
                        RxTokenChip(token: token, vm: vm)
                    }
                }
                .frame(maxWidth: .infinity, alignment: .leading)
            }
        }
        .padding(.horizontal, 9)
        .padding(.vertical, 7)
        .background(bubbleBg)
        .overlay(
            RoundedRectangle(cornerRadius: 5)
                .stroke(bubbleBorder, lineWidth: 1)
        )
        .cornerRadius(5)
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
            .font(.system(size: 15.5, weight: looksLikeCallsign ? .bold : .medium, design: .monospaced))
            .foregroundColor(looksLikeCallsign ? Color(red: 0.55, green: 1.0, blue: 0.85) : Color(red: 0.78, green: 0.96, blue: 0.92))
            .padding(.horizontal, 3)
            .padding(.vertical, 1)
            .background(hovering ? Color.cyan.opacity(0.24) : Color.clear)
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
