//---------------------------------------------
// @file: platform/macos/Sources/RxPaneView.swift
// @author: John Durham (KD8UFZ)
// @date: 2026-12-23
// @description: High-efficiency RAM-only two-color RX/TX QSO chat stream with Equatable pre-resolved token chips, single-click callsign capture, Left/Right Clear semantics, PDF export, and docked TX bar.
// @license: SPDX-License-Identifier: GPL-3.0-or-later
//---------------------------------------------

import AppKit
import SwiftUI

/// @brief Isolated 15 Hz telemetry header badges observed ONLY by this leaf view so chat bubbles never re-evaluate on telemetry ticks.
private struct RxTelemetryBadgesView: View {
    @ObservedObject var telemetry: TelemetryViewModel
    let squelchDb: Float

    var body: some View {
        HStack(spacing: 8) {
            HStack(spacing: 5) {
                Circle()
                    .fill(telemetry.isTxKeyDown ? Color.red : (telemetry.isRxKeyDown ? Color.green : (telemetry.isSignalLocked ? Color.cyan : Color(white: 0.3))))
                    .frame(width: 8, height: 8)
                Text("QSO CHAT STREAM")
                    .font(.system(size: 11, weight: .bold, design: .monospaced))
                    .foregroundColor(.white)
            }

            Text("\(Int(telemetry.estimatedWpm.rounded())) WPM")
                .font(.system(size: 10.5, weight: .bold, design: .monospaced))
                .foregroundColor(.black)
                .padding(.horizontal, 7)
                .padding(.vertical, 2)
                .background(telemetry.isSignalLocked ? Color(red: 0.22, green: 0.85, blue: 0.45) : Color(red: 1.0, green: 0.72, blue: 0.14))
                .cornerRadius(4)

            Text(String(format: "SNR %+.0f dB", telemetry.snrDb))
                .font(.system(size: 10, weight: .medium, design: .monospaced))
                .foregroundColor(telemetry.snrDb >= squelchDb ? Color.cyan : Color(white: 0.5))
        }
    }
}

/// @brief Identity-equatable action dispatcher passed to `ChatBubbleRowView` and `RxTokenChip`
///        so SwiftUI `.equatable()` skips diffing finalized bubbles without observing `EngineViewModel`.
private final class RxTokenActionHandler: Equatable {
    let onCallsign: @MainActor (String) -> Void
    let onRst: @MainActor (String) -> Void
    let onNotes: @MainActor (String) -> Void

    init(
        onCallsign: @escaping @MainActor (String) -> Void,
        onRst: @escaping @MainActor (String) -> Void,
        onNotes: @escaping @MainActor (String) -> Void
    ) {
        self.onCallsign = onCallsign
        self.onRst = onRst
        self.onNotes = onNotes
    }

    static func == (lhs: RxTokenActionHandler, rhs: RxTokenActionHandler) -> Bool {
        lhs === rhs
    }
}

/// @brief Ephemeral two-color RX/TX QSO transcript pane.
///        - RX turns render in cyan/green (`[HH:MMZ RX]`); TX turns render in amber (`[HH:MMZ TX]`).
///        - Single-click recognized callsigns to populate Callsign; double-click/right-click any token for Callsign/RST/Notes.
///        - Left-click Clear clears visible display only; Right-click Clear offers "Delete All Chat Messages".
///        - Held strictly in RAM (never saved to disk on exit).
struct RxPaneView: View {
    // MARK: - Observed State

    @ObservedObject var vm: EngineViewModel
    @State private var actionHandler: RxTokenActionHandler? = nil

    // MARK: - View Body

    var body: some View {
        let handler = actionHandler ?? RxTokenActionHandler(
            onCallsign: { [weak vm] tok in vm?.captureTokenAsCallsign(tok) },
            onRst: { [weak vm] tok in vm?.captureTokenAsRstRcvd(tok) },
            onNotes: { [weak vm] tok in vm?.appendTokenToNotes(tok) }
        )

        VStack(spacing: 0) {
            HStack(spacing: 8) {
                RxTelemetryBadgesView(telemetry: vm.telemetry, squelchDb: vm.squelchDb)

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

                Button(action: { vm.clearVisibleChat() }) {
                    Text("Clear")
                        .font(.system(size: 10, weight: .medium, design: .monospaced))
                        .foregroundColor(Color(white: 0.78))
                        .padding(.horizontal, 7)
                        .padding(.vertical, 3)
                        .background(Color.white.opacity(0.08))
                        .cornerRadius(4)
                }
                .buttonStyle(.plain)
                .help("Left-click: Clear visible chat display (keeps session history)  •  Right-click: Delete All Chat Messages")
                .contextMenu {
                    Button(role: .destructive) {
                        vm.deleteAllChatMessages()
                    } label: {
                        Label("Delete All Chat Messages", systemImage: "trash")
                    }
                }
            }
            .padding(.horizontal, 10)
            .padding(.vertical, 6)
            .background(Color(red: 0.08, green: 0.105, blue: 0.15))

            Divider().background(Color.white.opacity(0.08))

            ScrollViewReader { proxy in
                ScrollView {
                    if vm.chatMessages.isEmpty {
                        VStack(alignment: .leading, spacing: 6) {
                            Text("Waiting for CW signal at \(Int(vm.lockFreqHz.rounded())) Hz…")
                                .font(.system(size: 14, weight: .medium, design: .monospaced))
                                .foregroundColor(Color(white: 0.45))
                            Text("Click any trace on the waterfall (200–1,200 Hz), click SNAP for nearest signal, or toggle Test Signal.")
                                .font(.system(size: 11.5, design: .monospaced))
                                .foregroundColor(Color(white: 0.35))
                        }
                        .frame(maxWidth: .infinity, alignment: .leading)
                        .padding(14)
                    } else {
                        LazyVStack(alignment: .leading, spacing: 7) {
                            ForEach(vm.chatMessages) { msg in
                                ChatBubbleRowView(msg: msg, actions: handler)
                                    .equatable()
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
                        proxy.scrollTo("CHAT_BOTTOM", anchor: .bottom)
                    }
                }
            }
            .background(Color(red: 0.04, green: 0.055, blue: 0.08))

            InlineBottomTxBar(vm: vm)

            HStack(spacing: 8) {
                Text("Click callsign → Log  •  Right-click token → Callsign / RST / Notes  •  Right-click Clear → Delete All")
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
        .onAppear {
            if actionHandler == nil {
                actionHandler = RxTokenActionHandler(
                    onCallsign: { [weak vm] tok in vm?.captureTokenAsCallsign(tok) },
                    onRst: { [weak vm] tok in vm?.captureTokenAsRstRcvd(tok) },
                    onNotes: { [weak vm] tok in vm?.appendTokenToNotes(tok) }
                )
            }
        }
    }
}

/// @brief Equatable chronological message card rendering either a selectable TX turn (amber) or pre-resolved RX token chips (emerald/cyan).
private struct ChatBubbleRowView: View, Equatable {
    let msg: ChatMessageModel
    let actions: RxTokenActionHandler

    static func == (lhs: ChatBubbleRowView, rhs: ChatBubbleRowView) -> Bool {
        lhs.msg == rhs.msg && lhs.actions == rhs.actions
    }

    private var badgeColor: Color {
        msg.isTx ? Color(red: 1.0, green: 0.72, blue: 0.14) : Color(red: 0.18, green: 0.88, blue: 0.72)
    }

    private var bubbleBg: Color {
        msg.isTx ? Color(red: 0.16, green: 0.115, blue: 0.045) : Color(red: 0.045, green: 0.12, blue: 0.125)
    }

    private var bubbleBorder: Color {
        msg.isTx ? Color(red: 1.0, green: 0.72, blue: 0.14).opacity(0.35) : Color(red: 0.18, green: 0.88, blue: 0.72).opacity(0.28)
    }

    var body: some View {
        HStack(alignment: .top, spacing: 8) {
            Text("[\(msg.utcTime) \(msg.isTx ? "TX" : "RX")]")
                .font(.system(size: 10.5, weight: .bold, design: .monospaced))
                .foregroundColor(msg.isTx ? .black : Color(red: 0.02, green: 0.12, blue: 0.10))
                .padding(.horizontal, 6)
                .padding(.vertical, 3)
                .background(badgeColor)
                .cornerRadius(4)
                .fixedSize()

            if msg.isTx {
                Text(msg.text)
                    .font(.system(size: 15, weight: .semibold, design: .monospaced))
                    .foregroundColor(Color(red: 1.0, green: 0.90, blue: 0.65))
                    .textSelection(.enabled)
                    .fixedSize(horizontal: false, vertical: true)
                    .frame(maxWidth: .infinity, alignment: .leading)
            } else {
                TokenFlowLayout(spacing: 6, rowSpacing: 4) {
                    ForEach(msg.resolvedTokens) { token in
                        RxTokenChip(token: token, actions: actions)
                            .equatable()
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

/// @brief Equatable pre-resolved RX CW word chip with zero ProSign array scans inside `body`.
///        Recognized ITU callsigns render as clickable links whose single-click populates the QSO Logger Callsign.
private struct RxTokenChip: View, Equatable {
    let token: ResolvedRxToken
    let actions: RxTokenActionHandler
    @State private var hovering = false

    static func == (lhs: RxTokenChip, rhs: RxTokenChip) -> Bool {
        lhs.token == rhs.token && lhs.actions == rhs.actions
    }

    var body: some View {
        let baseView = Text(token.displayText)
            .font(.system(size: token.isProSign ? 13 : 15.5,
                          weight: (token.isCallsign || token.isProSign) ? .bold : .medium,
                          design: .monospaced))
            .underline(token.isCallsign, color: Color(red: 0.45, green: 1.0, blue: 0.85).opacity(0.75))
            .foregroundColor(token.isProSign
                             ? Color(red: 1.0, green: 0.78, blue: 0.25)
                             : (token.isCallsign ? Color(red: 0.45, green: 1.0, blue: 0.85) : Color(red: 0.78, green: 0.96, blue: 0.92)))
            .padding(.horizontal, token.isProSign ? 5 : 3)
            .padding(.vertical, 1)
            .background(token.isProSign
                        ? Color(red: 1.0, green: 0.72, blue: 0.14).opacity(0.16)
                        : (hovering ? Color.cyan.opacity(token.isCallsign ? 0.30 : 0.20) : Color.clear))
            .cornerRadius(3)
            .help(token.isProSign ? token.proSignTooltip : (token.isCallsign ? "Click to populate Callsign: \(token.raw)" : ""))
            .onHover { isOver in
                hovering = isOver
                if token.isCallsign {
                    if isOver {
                        NSCursor.pointingHand.push()
                    } else {
                        NSCursor.pop()
                    }
                }
            }
            .contextMenu {
                Button("Send to Callsign") {
                    Task { @MainActor in actions.onCallsign(token.raw) }
                }
                Button("Send to RST Rcvd") {
                    Task { @MainActor in actions.onRst(token.raw) }
                }
                Button("Append to Notes") {
                    Task { @MainActor in actions.onNotes(token.raw) }
                }
                Divider()
                Button("Copy Token") {
                    NSPasteboard.general.clearContents()
                    NSPasteboard.general.setString(token.raw, forType: .string)
                }
            }

        if token.isCallsign {
            baseView.onTapGesture(count: 1) {
                Task { @MainActor in actions.onCallsign(token.raw) }
            }
        } else {
            baseView.onTapGesture(count: 2) {
                Task { @MainActor in actions.onCallsign(token.raw) }
            }
        }
    }
}

/// @brief Wrapping horizontal flow layout (`SwiftUI.Layout`, macOS 13+) for monospace CW tokens.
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
