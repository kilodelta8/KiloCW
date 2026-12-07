//---------------------------------------------
// @file: platform/macos/Sources/RxPaneView.swift
// @author: John Durham (KD8UFZ)
// @date: 2026-12-06
// @description: Unified RAM-only two-color RX/TX QSO chat stream view with interactive token capture chips, custom flow layout, PDF export, and docked inline TX bar host.
// @license: SPDX-License-Identifier: GPL-3.0-or-later
//---------------------------------------------

import AppKit
import SwiftUI

/// @brief Unified, ephemeral chat-room style RX/TX QSO transcript window.
///        - Incoming RX lines render live in Color A (phosphor cyan/green) with `[HH:MMZ RX]`.
///        - Outgoing TX lines render live in Color B (warm amber) with `[HH:MMZ TX]`.
///        - Double-click / right-click token capture sends callsigns, RST, or notes directly to `QsoLoggerView`.
///        - One-click Export PDF writes a color-coded session transcript via `PdfTranscriptExporter`.
///        - Strictly RAM-only (wiped on exit; committed QSOs embed active lines into ADIF 3.1.4 `<NOTES>`).
struct RxPaneView: View {
    // MARK: - Observed State

    /// @brief Shared reactive ViewModel providing live WPM/SNR telemetry, chat messages, squelch, and TX pane visibility.
    @ObservedObject var vm: EngineViewModel

    // MARK: - View Body

    /// @brief Renders the telemetry header, scrollable two-color chat transcript, optional docked `InlineBottomTxBar`, and footer hints.
    var body: some View {
        VStack(spacing: 0) {
            // Section 1: Chat Stream Header Bar (status LED, WPM badge, SNR readout, toasts, squelch, auto-scroll, PDF/Clear).
            HStack(spacing: 8) {
                HStack(spacing: 5) {
                    Circle()
                        .fill(vm.isTxKeyDown ? Color.red : (vm.isRxKeyDown ? Color.green : (vm.isSignalLocked ? Color.cyan : Color(white: 0.3))))
                        .frame(width: 8, height: 8)
                    Text("QSO CHAT STREAM")
                        .font(.system(size: 11, weight: .bold, design: .monospaced))
                        .foregroundColor(.white)
                }

                // Live WPM Readout Badge (green when decoder is locked onto a CW carrier, amber when searching).
                Text("\(Int(vm.estimatedWpm.rounded())) WPM")
                    .font(.system(size: 10.5, weight: .bold, design: .monospaced))
                    .foregroundColor(.black)
                    .padding(.horizontal, 7)
                    .padding(.vertical, 2)
                    .background(vm.isSignalLocked ? Color(red: 0.22, green: 0.85, blue: 0.45) : Color(red: 1.0, green: 0.72, blue: 0.14))
                    .cornerRadius(4)

                // SNR Readout illuminated cyan when signal exceeds adaptive squelch threshold.
                Text(String(format: "SNR %+.0f dB", vm.snrDb))
                    .font(.system(size: 10, weight: .medium, design: .monospaced))
                    .foregroundColor(vm.snrDb >= vm.squelchDb ? Color.cyan : Color(white: 0.5))

                // Ephemeral status toast prioritizing PDF export feedback over self-healing watchdog alerts.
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

                // Compact adaptive noise-floor squelch slider (6–24 dB).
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

                // Auto-Scroll Lock Toggle pausing bottom-pinning while operator inspects earlier copy.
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

                // One-Click Export PDF Button invoking CoreGraphics transcript renderer.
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

                // One-Click Clear wiping RAM-only session transcript immediately.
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

            // Section 2: Chronological Two-Color Chat-Room Transcript with auto-scroll bottom sentinel.
            ScrollViewReader { proxy in
                ScrollView {
                    if vm.chatMessages.isEmpty {
                        // Empty-state prompt guiding operator to click waterfall, toggle test tone, or press Cmd+I.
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
                // Scroll smoothly to bottom anchor on every new decoded token or TX turn while auto-scroll is active.
                .onChange(of: vm.chatMessages) { _ in
                    if vm.autoScrollChat {
                        withAnimation(.easeOut(duration: 0.08)) {
                            proxy.scrollTo("CHAT_BOTTOM", anchor: .bottom)
                        }
                    }
                }
            }
            .background(Color(red: 0.04, green: 0.055, blue: 0.08))

            // Section 3: Permanent Docked Bottom TX Entry Bar (always visible; grayed out when no USB keyer connected).
            InlineBottomTxBar(vm: vm)

            // Section 4: Footer Strip showing token capture instructions and Keyer/RAM privacy status.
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

/// @brief Styled chronological message card rendering either a selectable TX turn (amber) or tokenized RX turn (emerald/cyan).
private struct ChatBubbleRowView: View {
    // MARK: - Message Inputs

    /// @brief Chat turn payload (direction, timestamp, text).
    let msg: ChatMessageModel
    /// @brief Shared ViewModel passed down to `RxTokenChip` for click-to-log capture.
    @ObservedObject var vm: EngineViewModel

    // MARK: - Direction-Based Color Palette

    /// @brief Badge pill background color: warm amber for TX, phosphor emerald/cyan for RX.
    private var badgeColor: Color {
        msg.isTx ? Color(red: 1.0, green: 0.72, blue: 0.14) : Color(red: 0.18, green: 0.88, blue: 0.72)
    }

    /// @brief Tinted card fill matching turn direction.
    private var bubbleBg: Color {
        msg.isTx ? Color(red: 0.16, green: 0.115, blue: 0.045) : Color(red: 0.045, green: 0.12, blue: 0.125)
    }

    /// @brief Subtle 1 pt card stroke matching turn direction.
    private var bubbleBorder: Color {
        msg.isTx ? Color(red: 1.0, green: 0.72, blue: 0.14).opacity(0.35) : Color(red: 0.18, green: 0.88, blue: 0.72).opacity(0.28)
    }

    /// @brief Whitespace-delimited CW word tokens extracted from RX turns for individual click/context-menu interaction.
    private var tokens: [String] {
        msg.text.split(whereSeparator: { $0.isWhitespace }).map(String.init)
    }

    // MARK: - View Body

    /// @brief Renders the UTC direction prefix pill alongside either selectable TX prose or a wrapping `TokenFlowLayout` of RX chips.
    var body: some View {
        HStack(alignment: .top, spacing: 8) {
            // Timestamp & Direction Prefix: [17:24Z RX] or [17:25Z TX].
            Text("[\(msg.utcTime) \(msg.isTx ? "TX" : "RX")]")
                .font(.system(size: 10.5, weight: .bold, design: .monospaced))
                .foregroundColor(msg.isTx ? .black : Color(red: 0.02, green: 0.12, blue: 0.10))
                .padding(.horizontal, 6)
                .padding(.vertical, 3)
                .background(badgeColor)
                .cornerRadius(4)
                .fixedSize()

            // Live monospace token stream: selectable amber text for TX; interactive token chips for RX.
            if msg.isTx {
                Text(msg.text)
                    .font(.system(size: 15, weight: .semibold, design: .monospaced))
                    .foregroundColor(Color(red: 1.0, green: 0.90, blue: 0.65))
                    .textSelection(.enabled)
                    .fixedSize(horizontal: false, vertical: true)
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

/// @brief Interactive decoded CW word chip supporting callsign heuristic highlighting, double-click callsign capture,
///        and right-click context menu routing to Callsign, RST Rcvd, Notes, or macOS clipboard.
private struct RxTokenChip: View {
    // MARK: - Token State

    /// @brief Single whitespace-separated decoded CW word.
    let token: String
    /// @brief Shared ViewModel receiving captured Callsign, RST, or Notes values.
    @ObservedObject var vm: EngineViewModel
    /// @brief Tracks pointer hover to apply a translucent cyan highlight pill.
    @State private var hovering = false

    /// @brief Lightweight amateur callsign heuristic (length 3–10, >=2 letters, >=1 digit) for visual emphasis.
    private var looksLikeCallsign: Bool {
        let letters = token.filter(\.isLetter).count
        let digits = token.filter(\.isNumber).count
        return token.count >= 3 && token.count <= 10 && letters >= 2 && digits >= 1
    }

    // MARK: - View Body

    /// @brief Matches whether this token is an enabled CW ProSign configured in Settings.
    private var matchedProSign: ProSignItem? {
        let clean = token.trimmingCharacters(in: CharacterSet(charactersIn: "<>[]().,")).uppercased()
        return vm.proSigns.first(where: { $0.enabled && $0.code.uppercased() == clean })
    }

    /// @brief Renders the monospace word chip with ProSign badge styling, hover feedback, double-click capture, and context menu actions.
    var body: some View {
        Text(matchedProSign != nil ? "<\(token.uppercased())>" : token)
            .font(.system(size: matchedProSign != nil ? 13 : 15.5,
                          weight: (looksLikeCallsign || matchedProSign != nil) ? .bold : .medium,
                          design: .monospaced))
            .foregroundColor(matchedProSign != nil
                             ? Color(red: 1.0, green: 0.78, blue: 0.25)
                             : (looksLikeCallsign ? Color(red: 0.55, green: 1.0, blue: 0.85) : Color(red: 0.78, green: 0.96, blue: 0.92)))
            .padding(.horizontal, matchedProSign != nil ? 5 : 3)
            .padding(.vertical, 1)
            .background(matchedProSign != nil
                        ? Color(red: 1.0, green: 0.72, blue: 0.14).opacity(0.16)
                        : (hovering ? Color.cyan.opacity(0.24) : Color.clear))
            .cornerRadius(3)
            .help(matchedProSign.map { "\($0.code): \($0.meaning)" } ?? "")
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

/// @brief Lightweight wrapping horizontal flow layout (`SwiftUI.Layout`, macOS 13+) for interactive monospace CW tokens.
private struct TokenFlowLayout: Layout {
    /// @brief Horizontal spacing between adjacent tokens on the same line (pt).
    var spacing: CGFloat = 6
    /// @brief Vertical spacing between wrapped token rows (pt).
    var rowSpacing: CGFloat = 4

    /// @brief Computes total wrapped bounding size needed to lay out all token subviews within the proposed width.
    /// @param proposal Parent width/height proposal (defaults to 600 pt when unspecified).
    /// @param subviews Collection of `RxTokenChip` subviews to measure.
    /// @param cache Unused layout cache parameter.
    /// @return Total `(width, height)` required to fit all wrapped rows.
    func sizeThatFits(proposal: ProposedViewSize, subviews: Subviews, cache: inout ()) -> CGSize {
        let maxW = proposal.width ?? 600
        var x: CGFloat = 0
        var y: CGFloat = 0
        var rowH: CGFloat = 0

        for view in subviews {
            let sz = view.sizeThatFits(.unspecified)
            // Wrap onto a new row whenever the next chip would exceed maxW (unless it's first on the line).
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

    /// @brief Places each measured token subview left-to-right, wrapping to new lines within `bounds`.
    /// @param bounds Target bounding rectangle assigned by the parent container.
    /// @param proposal Proposed view size from the layout engine.
    /// @param subviews Collection of `RxTokenChip` subviews to position.
    /// @param cache Unused layout cache parameter.
    func placeSubviews(in bounds: CGRect, proposal: ProposedViewSize, subviews: Subviews, cache: inout ()) {
        var x = bounds.minX
        var y = bounds.minY
        var rowH: CGFloat = 0

        for view in subviews {
            let sz = view.sizeThatFits(.unspecified)
            // Start a fresh line at bounds.minX when the next chip overflows bounds.maxX.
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
