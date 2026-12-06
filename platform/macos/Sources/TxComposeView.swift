//---------------------------------------------
// @file: platform/macos/Sources/TxComposeView.swift
// @author: John Durham (KD8UFZ)
// @date: 2026-12-06
// @description: Inline docked bottom CW transmit compose bar supporting Enter-queued FIFO keying, SAIT live character keying, Keyer Presence Gate lockout, and dual-stage Esc abort.
// @license: SPDX-License-Identifier: GPL-3.0-or-later
//---------------------------------------------

import SwiftUI

/// @brief Long horizontal rectangular TX bar docked directly at the bottom of the chat-room window.
///        Toggled via `Ctrl+I` / `Cmd+I` (never opens a 4th side window).
///        - SAIT ("Send As I Text") toggle: checked = live character-by-character keying,
///          unchecked (default) = Enter-buffered sequential FIFO queue.
///        - Keyer Presence Gate: locked when no supported USB keyer is detected (unless simulated/disabled).
///        - Dual-stage Esc: 1st Esc hides bar while queued TX drains; 2nd Esc halts TX + sends `0x18` abort.
struct InlineBottomTxBar: View {
    // MARK: - Observed ViewModel & Local Input State

    /// @brief Shared reactive ViewModel managing TX FIFO queue, keyer presence gate, and keying telemetry.
    @ObservedObject var vm: EngineViewModel
    /// @brief Local uppercase draft buffer bound to the horizontal TX entry field.
    @State private var draftText: String = ""
    /// @brief Tracks previously transmitted string length in SAIT mode so only newly typed characters are sent.
    @State private var lastLiveLength: Int = 0
    /// @brief SwiftUI focus binding automatically focused on open, submit, SAIT toggle, or hardware unlock.
    @FocusState private var composeFocused: Bool

    // MARK: - Derived Queue Telemetry

    /// @brief Count of buffered FIFO lines waiting behind the currently transmitting line (`state == 0`).
    private var queuedPendingCount: Int {
        vm.txQueueItems.filter { $0.state == 0 }.count
    }

    /// @brief Currently keying FIFO item (`state == 1`), or `nil` when transmitter is idle.
    private var activeSendingItem: TxQueueItemModel? {
        vm.txQueueItems.first(where: { $0.state == 1 })
    }

    // MARK: - View Body

    /// @brief Renders optional presence-gate lockout banner, live per-character FIFO progress strip, and main TX input bar.
    var body: some View {
        VStack(spacing: 5) {
            // Section 1: Keyer Presence Gate lockout pill when no supported USB keyer is detected.
            if !vm.isTextTxUnlocked {
                HStack(spacing: 8) {
                    Image(systemName: "lock.shield.fill")
                        .font(.system(size: 11))
                        .foregroundColor(.orange)
                    Text("Manual Key Mode — Connect USB Keyer to Enable Text TX")
                        .font(.system(size: 10.5, weight: .bold, design: .monospaced))
                        .foregroundColor(Color(red: 1.0, green: 0.80, blue: 0.35))
                    Spacer()
                    // One-click offline hardware simulator button for testing without physical USB hardware.
                    Button("Simulate KiloCW Keyer") {
                        vm.setSimulatedKiloCwKeyer(true)
                    }
                    .font(.system(size: 9.5, weight: .bold, design: .monospaced))
                    .foregroundColor(.black)
                    .padding(.horizontal, 7)
                    .padding(.vertical, 3)
                    .background(Color.cyan)
                    .cornerRadius(4)
                    .buttonStyle(.plain)
                }
                .padding(.horizontal, 9)
                .padding(.vertical, 5)
                .background(Color.orange.opacity(0.14))
                .overlay(
                    RoundedRectangle(cornerRadius: 4)
                        .stroke(Color.orange.opacity(0.4), lineWidth: 1)
                )
                .cornerRadius(4)
            }

            // Section 2: Compact live FIFO progress banner splitting sent characters (green) vs remaining characters (white).
            if let sending = activeSendingItem {
                HStack(spacing: 8) {
                    Text("[SENDING]")
                        .font(.system(size: 9, weight: .bold, design: .monospaced))
                        .foregroundColor(.black)
                        .padding(.horizontal, 5)
                        .padding(.vertical, 2)
                        .background(Color(red: 1.0, green: 0.72, blue: 0.14))
                        .cornerRadius(3)

                    let sentCount = min(sending.charsSent, sending.text.count)
                    let sentPart = String(sending.text.prefix(sentCount))
                    let remPart = String(sending.text.dropFirst(sentCount))
                    (
                        Text(sentPart).foregroundColor(Color.green) +
                        Text(remPart).foregroundColor(.white)
                    )
                    .font(.system(size: 11.5, weight: .bold, design: .monospaced))
                    .lineLimit(1)

                    Spacer(minLength: 4)

                    // Stacked queue badge when multiple lines are buffered behind the active transmission.
                    if queuedPendingCount > 0 {
                        Text("+\(queuedPendingCount) QUEUED")
                            .font(.system(size: 9.5, weight: .bold, design: .monospaced))
                            .foregroundColor(.cyan)
                            .padding(.horizontal, 5)
                            .padding(.vertical, 2)
                            .background(Color.cyan.opacity(0.14))
                            .cornerRadius(3)
                    }
                }
                .padding(.horizontal, 8)
                .padding(.vertical, 4)
                .background(Color(red: 0.14, green: 0.10, blue: 0.04))
                .cornerRadius(4)
            }

            // Section 3: Main Horizontal Rectangular TX Input Bar (LED, SAIT toggle, TextField, WPM sync, Send/Abort, Close).
            HStack(spacing: 8) {
                // Live TX key-down / active / ready LED indicator.
                HStack(spacing: 5) {
                    Circle()
                        .fill(vm.isTxKeyDown ? Color.red : (vm.isTxTransmitting ? Color.orange : Color(red: 1.0, green: 0.72, blue: 0.14)))
                        .frame(width: 7, height: 7)
                    Text("TX")
                        .font(.system(size: 11, weight: .bold, design: .monospaced))
                        .foregroundColor(Color(red: 1.0, green: 0.72, blue: 0.14))
                }

                // SAIT ("Send As I Text") Checkbox Toggle — resets draft state on mode switch to avoid double-sending.
                Button(action: {
                    vm.setSaitEnabled(!vm.saitEnabled)
                    draftText = ""
                    lastLiveLength = 0
                    if vm.isTextTxUnlocked {
                        composeFocused = true
                    }
                }) {
                    HStack(spacing: 4) {
                        Image(systemName: vm.saitEnabled ? "checkmark.square.fill" : "square")
                            .font(.system(size: 11.5, weight: .semibold))
                            .foregroundColor(vm.saitEnabled ? Color.cyan : Color(white: 0.55))
                        Text("SAIT")
                            .font(.system(size: 10, weight: .bold, design: .monospaced))
                            .foregroundColor(vm.saitEnabled ? Color.cyan : Color(white: 0.72))
                    }
                    .padding(.horizontal, 7)
                    .padding(.vertical, 5)
                    .background(vm.saitEnabled ? Color.cyan.opacity(0.14) : Color.white.opacity(0.06))
                    .overlay(
                        RoundedRectangle(cornerRadius: 4)
                            .stroke(vm.saitEnabled ? Color.cyan.opacity(0.5) : Color.white.opacity(0.12), lineWidth: 1)
                    )
                    .cornerRadius(4)
                }
                .buttonStyle(.plain)
                .disabled(!vm.isTextTxUnlocked)
                .help("SAIT (Send As I Text): Checked transmits each character immediately as typed; Unchecked buffers until Enter (FIFO queue).")

                // Long Horizontal Rectangular Text Entry Field (auto-uppercases CW characters; dispatches per-char in SAIT or per-line on Enter).
                TextField(
                    vm.isTextTxUnlocked
                        ? (vm.saitEnabled
                           ? "SAIT LIVE — type CW text to transmit immediately at \(Int(vm.txWpm.rounded())) WPM…"
                           : "Type CW text and press Enter to transmit / stack FIFO queue…")
                        : "Locked — Connect USB Keyer to Enable Text TX",
                    text: $draftText
                )
                .textFieldStyle(.plain)
                .font(.system(size: 14, weight: .semibold, design: .monospaced))
                .foregroundColor(vm.isTextTxUnlocked ? Color(red: 1.0, green: 0.92, blue: 0.70) : Color(white: 0.45))
                .padding(.horizontal, 10)
                .padding(.vertical, 7)
                .background(Color.black.opacity(vm.isTextTxUnlocked ? 0.72 : 0.35))
                .overlay(
                    RoundedRectangle(cornerRadius: 5)
                        .stroke(composeFocused && vm.isTextTxUnlocked
                                ? Color(red: 1.0, green: 0.72, blue: 0.14)
                                : Color.white.opacity(0.14), lineWidth: 1.3)
                )
                .cornerRadius(5)
                .disabled(!vm.isTextTxUnlocked)
                .focused($composeFocused)
                // Enter submission: sends word-space & clears line in SAIT mode, or enqueues full line to FIFO queue.
                .onSubmit {
                    guard vm.isTextTxUnlocked else { return }
                    if vm.saitEnabled {
                        vm.sendLiveTxChar(" ")
                        draftText = ""
                        lastLiveLength = 0
                    } else {
                        let line = draftText.trimmingCharacters(in: .whitespacesAndNewlines)
                        if !line.isEmpty {
                            vm.enqueueTxLine(line)
                            draftText = ""
                        }
                    }
                    composeFocused = true
                }
                // Live text observer: enforces uppercase Morse notation and streams newly typed delta chars in SAIT mode.
                .onChange(of: draftText) { newValue in
                    guard vm.isTextTxUnlocked else {
                        if !newValue.isEmpty { draftText = "" }
                        return
                    }
                    let upper = newValue.uppercased()
                    if upper != newValue {
                        draftText = upper
                    }
                    if vm.saitEnabled {
                        if upper.count > lastLiveLength {
                            let added = upper.dropFirst(lastLiveLength)
                            for ch in added {
                                vm.sendLiveTxChar(ch)
                            }
                        }
                        lastLiveLength = upper.count
                    }
                }

                // Compact TX WPM / Sync-to-RX Toggle Pill.
                Button(action: { vm.setTxSyncToRx(!vm.txSyncToRx) }) {
                    HStack(spacing: 3) {
                        Image(systemName: vm.txSyncToRx ? "link" : "speedometer")
                            .font(.system(size: 9.5, weight: .bold))
                        Text("\(Int(vm.txWpm.rounded()))W")
                            .font(.system(size: 10, weight: .bold, design: .monospaced))
                    }
                    .foregroundColor(vm.txSyncToRx ? .black : Color(red: 1.0, green: 0.72, blue: 0.14))
                    .padding(.horizontal, 6)
                    .padding(.vertical, 5)
                    .background(vm.txSyncToRx ? Color.cyan : Color.white.opacity(0.08))
                    .cornerRadius(4)
                }
                .buttonStyle(.plain)
                .help(vm.txSyncToRx ? "TX speed synced to RX WPM (click to unlock)" : "Manual TX WPM (click to sync to RX)")

                // Context-sensitive action button: red ABORT while transmitting, or amber Send in Enter-buffered mode.
                if vm.isTxTransmitting {
                    Button(action: { vm.abortTx() }) {
                        Text("ABORT")
                            .font(.system(size: 10.5, weight: .bold, design: .monospaced))
                            .foregroundColor(.white)
                            .padding(.horizontal, 9)
                            .padding(.vertical, 6)
                            .background(Color.red)
                            .cornerRadius(4)
                    }
                    .buttonStyle(.plain)
                    .help("Halt keying, flush FIFO queue & send 0x18 hardware abort (2nd Esc)")
                } else if !vm.saitEnabled {
                    Button(action: {
                        guard vm.isTextTxUnlocked else { return }
                        let line = draftText.trimmingCharacters(in: .whitespacesAndNewlines)
                        if !line.isEmpty {
                            vm.enqueueTxLine(line)
                            draftText = ""
                        }
                        composeFocused = true
                    }) {
                        Text("Send")
                            .font(.system(size: 10.5, weight: .bold, design: .monospaced))
                            .foregroundColor(vm.isTextTxUnlocked ? .black : Color(white: 0.4))
                            .padding(.horizontal, 9)
                            .padding(.vertical, 6)
                            .background(vm.isTextTxUnlocked ? Color(red: 1.0, green: 0.72, blue: 0.14) : Color.white.opacity(0.08))
                            .cornerRadius(4)
                    }
                    .buttonStyle(.plain)
                    .disabled(!vm.isTextTxUnlocked)
                }

                // Close bar button invoking Stage-1 Esc (hides bar while active FIFO transmission continues).
                Button(action: { _ = vm.handleEscapeKey() }) {
                    Image(systemName: "xmark")
                        .font(.system(size: 10, weight: .bold))
                        .foregroundColor(Color(white: 0.6))
                        .padding(5)
                }
                .buttonStyle(.plain)
                .help("1st Esc: Hide TX bar (active TX keeps sending) • 2nd Esc: Abort 0x18")
            }
        }
        .padding(.horizontal, 10)
        .padding(.vertical, 8)
        .background(Color(red: 0.08, green: 0.095, blue: 0.135))
        .overlay(
            Rectangle()
                .frame(height: 1.5)
                .foregroundColor(vm.isTxTransmitting ? Color.red.opacity(0.7) : Color(red: 1.0, green: 0.72, blue: 0.14).opacity(0.5)),
            alignment: .top
        )
        // Auto-focus keyboard flow whenever the bar opens, receives a Cmd+I focus trigger, or unlocks via USB keyer connect.
        .onAppear {
            if vm.isTextTxUnlocked {
                DispatchQueue.main.asyncAfter(deadline: .now() + 0.04) {
                    composeFocused = true
                }
            }
        }
        .onChange(of: vm.txFocusTrigger) { _ in
            if vm.isTextTxUnlocked {
                DispatchQueue.main.asyncAfter(deadline: .now() + 0.03) {
                    composeFocused = true
                }
            }
        }
        .onChange(of: vm.isTextTxUnlocked) { unlocked in
            if unlocked {
                DispatchQueue.main.asyncAfter(deadline: .now() + 0.04) {
                    composeFocused = true
                }
            }
        }
    }
}
