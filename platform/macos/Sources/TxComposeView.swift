//---------------------------------------------
// @file: platform/macos/Sources/TxComposeView.swift
// @author: John Durham (KD8UFZ)
// @date: 2026-12-07
// @description: Permanent docked bottom CW transmit compose bar with grayed-out disabled state when no USB keyer is attached, SAIT live keying, quick station/ProSign macros, and dual-stage Esc abort.
// @license: SPDX-License-Identifier: GPL-3.0-or-later
//---------------------------------------------

import SwiftUI

/// @brief Permanent horizontal rectangular TX bar docked at the bottom of the chat-room pane.
///        - Always visible (`Cmd+I` / `Ctrl+I` focuses cursor inside it).
///        - Disabled and clearly grayed out with `"Connect USB Keyer to Enable Text TX"` when no
///          supported USB keyer (or simulator) is connected; lights up automatically upon USB connect.
///        - Includes `SAIT` ("Send As I Text") toggle, WPM sync pill, quick station/ProSign macro buttons,
///          live FIFO progress banner, and immediate `ABORT` (`0x18`).
struct InlineBottomTxBar: View {
    // MARK: - Observed ViewModel & Local Input State

    /// @brief Shared reactive ViewModel managing TX FIFO queue, keyer presence gate, station macros, and ProSigns.
    @ObservedObject var vm: EngineViewModel
    /// @brief Local uppercase draft buffer bound to the horizontal TX entry field.
    @State private var draftText: String = ""
    /// @brief Tracks previously transmitted string length in SAIT mode so only newly typed characters are sent.
    @State private var lastLiveLength: Int = 0
    /// @brief SwiftUI focus binding focused via `Cmd+I`/`Ctrl+I`, submit, SAIT toggle, or hardware unlock.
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

    /// @brief Inserts a station macro or CW ProSign snippet cleanly into `draftText` (or live TX in SAIT mode).
    private func insertSnippet(_ snippet: String) {
        guard vm.isTextTxUnlocked else { return }
        let trimmed = snippet.trimmingCharacters(in: .whitespacesAndNewlines).uppercased()
        guard !trimmed.isEmpty else { return }
        if vm.saitEnabled {
            let payload = trimmed + " "
            for ch in payload {
                vm.sendLiveTxChar(ch)
            }
            draftText += payload
            lastLiveLength = draftText.count
        } else {
            if draftText.isEmpty || draftText.hasSuffix(" ") {
                draftText += trimmed + " "
            } else {
                draftText += " " + trimmed + " "
            }
        }
        composeFocused = true
    }

    // MARK: - View Body

    /// @brief Renders live FIFO progress strip, quick station/ProSign chips, and the permanent horizontal TX input bar.
    var body: some View {
        VStack(spacing: 5) {
            // Section 1: Compact live FIFO progress banner splitting sent characters (green) vs remaining characters (white).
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

            // Section 2: Quick Station Macros (auto-populated from Settings) & Enabled CW ProSigns (when keyer connected).
            if vm.isTextTxUnlocked {
                ScrollView(.horizontal, showsIndicators: false) {
                    HStack(spacing: 5) {
                        if !vm.myCallsign.isEmpty {
                            macroChip("DE \(vm.myCallsign.uppercased())", accent: .cyan) {
                                insertSnippet("DE \(vm.myCallsign.uppercased())")
                            }
                        }
                        if !vm.myGridSquare.isEmpty {
                            macroChip("GRID \(vm.myGridSquare.uppercased())", accent: .cyan) {
                                insertSnippet("GRID \(vm.myGridSquare.uppercased())")
                            }
                        }
                        if !vm.myQth.isEmpty {
                            macroChip("QTH", accent: .cyan) {
                                insertSnippet("QTH \(vm.myQth.uppercased())")
                            }
                        }
                        if !vm.myRig.isEmpty {
                            macroChip("RIG", accent: .cyan) {
                                let pwr = vm.myTxPower.isEmpty ? "" : " \(vm.myTxPower)W"
                                insertSnippet("RIG \(vm.myRig.uppercased())\(pwr)")
                            }
                        }

                        ForEach(vm.proSigns.filter(\.enabled)) { ps in
                            macroChip(ps.code.uppercased(), accent: Color(red: 1.0, green: 0.72, blue: 0.14)) {
                                insertSnippet(ps.code)
                            }
                            .help("\(ps.code): \(ps.meaning)")
                        }
                    }
                }
            }

            // Section 3: Permanent Horizontal Rectangular TX Input Bar (grayed out / disabled when no USB keyer connected).
            HStack(spacing: 8) {
                HStack(spacing: 5) {
                    Circle()
                        .fill(!vm.isTextTxUnlocked
                              ? Color(white: 0.35)
                              : (vm.isTxKeyDown ? Color.red : (vm.isTxTransmitting ? Color.orange : Color(red: 1.0, green: 0.72, blue: 0.14))))
                        .frame(width: 7, height: 7)
                    Text("TX")
                        .font(.system(size: 11, weight: .bold, design: .monospaced))
                        .foregroundColor(vm.isTextTxUnlocked ? Color(red: 1.0, green: 0.72, blue: 0.14) : Color(white: 0.45))
                }

                // SAIT ("Send As I Text") Checkbox Toggle — disabled & grayed out without USB keyer.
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
                            .foregroundColor(vm.isTextTxUnlocked ? (vm.saitEnabled ? Color.cyan : Color(white: 0.55)) : Color(white: 0.35))
                        Text("SAIT")
                            .font(.system(size: 10, weight: .bold, design: .monospaced))
                            .foregroundColor(vm.isTextTxUnlocked ? (vm.saitEnabled ? Color.cyan : Color(white: 0.72)) : Color(white: 0.40))
                    }
                    .padding(.horizontal, 7)
                    .padding(.vertical, 5)
                    .background(vm.isTextTxUnlocked && vm.saitEnabled ? Color.cyan.opacity(0.14) : Color.white.opacity(0.05))
                    .overlay(
                        RoundedRectangle(cornerRadius: 4)
                            .stroke(vm.isTextTxUnlocked && vm.saitEnabled ? Color.cyan.opacity(0.5) : Color.white.opacity(0.10), lineWidth: 1)
                    )
                    .cornerRadius(4)
                }
                .buttonStyle(.plain)
                .disabled(!vm.isTextTxUnlocked)
                .help("SAIT (Send As I Text): Checked transmits each character immediately as typed; Unchecked buffers until Enter (FIFO queue).")

                // Permanent Horizontal Rectangular Text Entry Field
                TextField(
                    vm.isTextTxUnlocked
                        ? (vm.saitEnabled
                           ? "SAIT LIVE — type CW text to transmit immediately at \(Int(vm.txWpm.rounded())) WPM…"
                           : "Type CW text and press Enter to transmit / stack FIFO queue…")
                        : "Connect USB Keyer to Enable Text TX",
                    text: $draftText
                )
                .textFieldStyle(.plain)
                .font(.system(size: 13.5, weight: .semibold, design: .monospaced))
                .foregroundColor(vm.isTextTxUnlocked ? Color(red: 1.0, green: 0.92, blue: 0.70) : Color(white: 0.42))
                .padding(.horizontal, 10)
                .padding(.vertical, 7)
                .background(Color.black.opacity(vm.isTextTxUnlocked ? 0.72 : 0.28))
                .overlay(
                    RoundedRectangle(cornerRadius: 5)
                        .stroke(composeFocused && vm.isTextTxUnlocked
                                ? Color(red: 1.0, green: 0.72, blue: 0.14)
                                : Color.white.opacity(vm.isTextTxUnlocked ? 0.16 : 0.08), lineWidth: 1.2)
                )
                .cornerRadius(5)
                .disabled(!vm.isTextTxUnlocked)
                .focused($composeFocused)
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
                    .foregroundColor(vm.isTextTxUnlocked ? (vm.txSyncToRx ? .black : Color(red: 1.0, green: 0.72, blue: 0.14)) : Color(white: 0.40))
                    .padding(.horizontal, 6)
                    .padding(.vertical, 5)
                    .background(vm.isTextTxUnlocked && vm.txSyncToRx ? Color.cyan : Color.white.opacity(0.06))
                    .cornerRadius(4)
                }
                .buttonStyle(.plain)
                .disabled(!vm.isTextTxUnlocked)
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
                    .help("Halt keying, flush FIFO queue & send 0x18 hardware abort (Esc)")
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
                            .foregroundColor(vm.isTextTxUnlocked ? .black : Color(white: 0.38))
                            .padding(.horizontal, 9)
                            .padding(.vertical, 6)
                            .background(vm.isTextTxUnlocked ? Color(red: 1.0, green: 0.72, blue: 0.14) : Color.white.opacity(0.06))
                            .cornerRadius(4)
                    }
                    .buttonStyle(.plain)
                    .disabled(!vm.isTextTxUnlocked)
                }
            }
            .opacity(vm.isTextTxUnlocked ? 1.0 : 0.62)
        }
        .padding(.horizontal, 10)
        .padding(.vertical, 7)
        .background(Color(red: 0.075, green: 0.090, blue: 0.128))
        .overlay(
            Rectangle()
                .frame(height: 1.2)
                .foregroundColor(vm.isTxTransmitting
                                 ? Color.red.opacity(0.7)
                                 : (vm.isTextTxUnlocked ? Color(red: 1.0, green: 0.72, blue: 0.14).opacity(0.45) : Color.white.opacity(0.08))),
            alignment: .top
        )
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

    /// @brief Compact quick-insert macro / ProSign pill button rendered above the TX entry field.
    private func macroChip(_ title: String, accent: Color, action: @escaping () -> Void) -> some View {
        Button(action: action) {
            Text(title)
                .font(.system(size: 9.5, weight: .bold, design: .monospaced))
                .foregroundColor(accent)
                .padding(.horizontal, 6)
                .padding(.vertical, 2.5)
                .background(accent.opacity(0.12))
                .overlay(
                    RoundedRectangle(cornerRadius: 3)
                        .stroke(accent.opacity(0.32), lineWidth: 1)
                )
                .cornerRadius(3)
        }
        .buttonStyle(.plain)
    }
}
