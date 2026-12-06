// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 John Durham (KD8UFZ)

import SwiftUI

/// Adjacent Split TX Compose & Sequential FIFO Queue Pane (toggled via Cmd+I / Ctrl+I).
/// Respects the Keyer Presence Gate: locks text entry when no supported USB keyer is connected.
/// Dual-stage Esc: 1st Esc closes this compose box (active TX continues draining in background);
/// 2nd Esc immediately aborts active TX & flushes hardware keyer.
struct TxComposeView: View {
    @ObservedObject var vm: EngineViewModel
    @State private var draftText: String = ""
    @State private var lastLiveLength: Int = 0
    @FocusState private var composeFocused: Bool

    var body: some View {
        VStack(spacing: 0) {
            // Header Bar
            HStack(spacing: 8) {
                HStack(spacing: 5) {
                    Circle()
                        .fill(vm.isTxKeyDown ? Color.red : (vm.isTxTransmitting ? Color.orange : Color(white: 0.35)))
                        .frame(width: 8, height: 8)
                    Text("TX COMPOSE")
                        .font(.system(size: 11, weight: .bold, design: .monospaced))
                        .foregroundColor(Color(red: 1.0, green: 0.72, blue: 0.14))
                }

                Spacer()

                Picker("", selection: Binding(
                    get: { vm.txMode },
                    set: { newMode in
                        vm.setTxMode(newMode)
                        draftText = ""
                        lastLiveLength = 0
                    }
                )) {
                    Text("Enter FIFO").tag(TxModeOption.sendOnEnter)
                    Text("Live Type").tag(TxModeOption.sendAsYouType)
                }
                .pickerStyle(.segmented)
                .labelsHidden()
                .frame(width: 156)
                .controlSize(.small)
                .disabled(!vm.isTextTxUnlocked)

                // Close compose pane (1st Esc action — does not cancel active background TX)
                Button(action: { _ = vm.handleEscapeKey() }) {
                    Image(systemName: "xmark")
                        .font(.system(size: 10, weight: .bold))
                        .foregroundColor(Color(white: 0.6))
                        .padding(4)
                }
                .buttonStyle(.plain)
                .help("1st Esc: Hide TX Compose (keeps active TX running) • 2nd Esc: Abort TX")
            }
            .padding(.horizontal, 10)
            .padding(.vertical, 6)
            .background(Color(red: 0.10, green: 0.09, blue: 0.12))

            // Keyer Presence Gate Lockout Banner when Disconnected
            if !vm.isTextTxUnlocked {
                VStack(alignment: .leading, spacing: 6) {
                    HStack(spacing: 6) {
                        Image(systemName: "lock.shield.fill")
                            .font(.system(size: 12))
                            .foregroundColor(.orange)
                        Text("Manual Key Mode — Connect USB Keyer to Enable Text TX")
                            .font(.system(size: 10.5, weight: .bold, design: .monospaced))
                            .foregroundColor(Color(red: 1.0, green: 0.80, blue: 0.35))
                    }
                    Text("No verified KiloCW Keyer, K1EL WinKeyer, or USB-Serial keyer detected. Physical straight key / paddle operation assumed.")
                        .font(.system(size: 10, design: .monospaced))
                        .foregroundColor(Color(white: 0.62))

                    HStack(spacing: 8) {
                        Button("Simulate KiloCW Keyer") {
                            vm.setSimulatedKiloCwKeyer(true)
                        }
                        .font(.system(size: 10, weight: .bold, design: .monospaced))
                        .foregroundColor(.black)
                        .padding(.horizontal, 8)
                        .padding(.vertical, 4)
                        .background(Color.cyan)
                        .cornerRadius(4)
                        .buttonStyle(.plain)

                        Button("Keyer Settings…") {
                            vm.showSettingsSheet = true
                        }
                        .font(.system(size: 10, weight: .medium, design: .monospaced))
                        .foregroundColor(Color(white: 0.78))
                        .padding(.horizontal, 8)
                        .padding(.vertical, 4)
                        .background(Color.white.opacity(0.08))
                        .cornerRadius(4)
                        .buttonStyle(.plain)
                    }
                }
                .padding(10)
                .frame(maxWidth: .infinity, alignment: .leading)
                .background(Color.orange.opacity(0.12))
                .overlay(
                    Rectangle()
                        .frame(height: 1)
                        .foregroundColor(Color.orange.opacity(0.35)),
                    alignment: .bottom
                )
            }

            // TX WPM Control Strip
            HStack(spacing: 8) {
                Button(action: { vm.setTxSyncToRx(!vm.txSyncToRx) }) {
                    HStack(spacing: 4) {
                        Image(systemName: vm.txSyncToRx ? "link" : "link.badge.plus")
                            .font(.system(size: 9.5, weight: .bold))
                        Text("Sync RX")
                            .font(.system(size: 10, weight: .semibold, design: .monospaced))
                    }
                    .foregroundColor(vm.txSyncToRx ? .black : Color(white: 0.72))
                    .padding(.horizontal, 7)
                    .padding(.vertical, 3)
                    .background(vm.txSyncToRx ? Color.cyan : Color.white.opacity(0.08))
                    .cornerRadius(4)
                }
                .buttonStyle(.plain)

                Slider(
                    value: Binding(
                        get: { Double(vm.txWpm) },
                        set: { vm.setTxWpm(Float($0)) }
                    ),
                    in: 5.0...45.0,
                    step: 1.0
                )
                .controlSize(.mini)

                Text("\(Int(vm.txWpm.rounded())) WPM")
                    .font(.system(size: 11, weight: .bold, design: .monospaced))
                    .foregroundColor(Color(red: 1.0, green: 0.72, blue: 0.14))
                    .frame(width: 56, alignment: .trailing)
            }
            .padding(.horizontal, 10)
            .padding(.vertical, 5)
            .background(Color(red: 0.075, green: 0.085, blue: 0.115))

            Divider().background(Color.white.opacity(0.08))

            // Sequential FIFO Queue Stream
            ScrollViewReader { proxy in
                ScrollView {
                    LazyVStack(alignment: .leading, spacing: 5) {
                        if vm.txQueueItems.isEmpty {
                            Text(vm.isTextTxUnlocked
                                 ? (vm.txMode == .sendOnEnter
                                    ? "Type CW text below and press Enter to queue. Hit Enter again while transmitting to stack messages back-to-back."
                                    : "Send As You Type active — characters key immediately at \(Int(vm.txWpm.rounded())) WPM.")
                                 : "Connect a supported USB keyer (or toggle Simulate KiloCW Keyer) to unlock text TX queuing.")
                                .font(.system(size: 11.5, design: .monospaced))
                                .foregroundColor(Color(white: 0.42))
                                .padding(10)
                        } else {
                            ForEach(vm.txQueueItems) { item in
                                TxQueueRowView(item: item)
                                    .id(item.id)
                            }
                        }
                    }
                    .padding(8)
                }
                .onChange(of: vm.txQueueItems.count) { _ in
                    if let last = vm.txQueueItems.last {
                        withAnimation(.easeOut(duration: 0.1)) {
                            proxy.scrollTo(last.id, anchor: .bottom)
                        }
                    }
                }
            }
            .background(Color(red: 0.04, green: 0.05, blue: 0.075))

            Divider().background(Color.white.opacity(0.08))

            // Compose Input (strictly locked when Keyer Presence Gate is active)
            VStack(spacing: 6) {
                HStack(spacing: 6) {
                    TextField(
                        vm.isTextTxUnlocked
                            ? (vm.txMode == .sendOnEnter ? "Compose CW message (Enter to queue)…" : "Live keying (type to transmit)…")
                            : "Locked — Manual Key Mode",
                        text: $draftText
                    )
                    .textFieldStyle(.plain)
                    .font(.system(size: 14, weight: .semibold, design: .monospaced))
                    .foregroundColor(vm.isTextTxUnlocked ? .white : Color(white: 0.45))
                    .padding(.horizontal, 9)
                    .padding(.vertical, 7)
                    .background(Color.black.opacity(vm.isTextTxUnlocked ? 0.65 : 0.35))
                    .overlay(
                        RoundedRectangle(cornerRadius: 5)
                            .stroke(composeFocused && vm.isTextTxUnlocked
                                    ? Color(red: 1.0, green: 0.72, blue: 0.14)
                                    : Color.white.opacity(0.12), lineWidth: 1.2)
                    )
                    .cornerRadius(5)
                    .disabled(!vm.isTextTxUnlocked)
                    .focused($composeFocused)
                    .onSubmit {
                        guard vm.isTextTxUnlocked else { return }
                        if vm.txMode == .sendOnEnter {
                            let line = draftText.trimmingCharacters(in: .whitespacesAndNewlines)
                            if !line.isEmpty {
                                vm.enqueueTxLine(line)
                                draftText = ""
                            }
                        } else {
                            vm.sendLiveTxChar(" ")
                            draftText = ""
                            lastLiveLength = 0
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
                        if vm.txMode == .sendAsYouType {
                            if upper.count > lastLiveLength {
                                let added = upper.dropFirst(lastLiveLength)
                                for ch in added {
                                    vm.sendLiveTxChar(ch)
                                }
                            }
                            lastLiveLength = upper.count
                        }
                    }

                    if vm.isTxTransmitting {
                        Button(action: { vm.abortTx() }) {
                            Text("ABORT")
                                .font(.system(size: 11, weight: .bold, design: .monospaced))
                                .foregroundColor(.white)
                                .padding(.horizontal, 10)
                                .padding(.vertical, 7)
                                .background(Color.red)
                                .cornerRadius(5)
                        }
                        .buttonStyle(.plain)
                        .help("Abort active transmission & flush keyer buffer immediately")
                    } else if vm.txMode == .sendOnEnter {
                        Button(action: {
                            guard vm.isTextTxUnlocked else { return }
                            let line = draftText.trimmingCharacters(in: .whitespacesAndNewlines)
                            if !line.isEmpty {
                                vm.enqueueTxLine(line)
                                draftText = ""
                            }
                            composeFocused = true
                        }) {
                            Text("Queue")
                                .font(.system(size: 11, weight: .bold, design: .monospaced))
                                .foregroundColor(vm.isTextTxUnlocked ? .black : Color(white: 0.4))
                                .padding(.horizontal, 10)
                                .padding(.vertical, 7)
                                .background(vm.isTextTxUnlocked ? Color(red: 1.0, green: 0.72, blue: 0.14) : Color.white.opacity(0.08))
                                .cornerRadius(5)
                        }
                        .buttonStyle(.plain)
                        .disabled(!vm.isTextTxUnlocked)
                    }
                }

                // Dual-Stage Esc Hint Footer
                HStack(spacing: 8) {
                    Text(vm.isTxTransmitting
                         ? "1st Esc: Close box (keeps TX) • 2nd Esc: Abort TX"
                         : "Esc: Close TX compose box")
                        .font(.system(size: 9.5, design: .monospaced))
                        .foregroundColor(vm.isTxTransmitting ? Color.orange : Color(white: 0.45))

                    Spacer()

                    if !vm.txQueueItems.isEmpty {
                        Button("Clear Sent") {
                            vm.clearTxHistory()
                        }
                        .font(.system(size: 9.5, weight: .medium, design: .monospaced))
                        .foregroundColor(Color(white: 0.6))
                        .buttonStyle(.plain)
                    }
                }
            }
            .padding(8)
            .background(Color(red: 0.065, green: 0.08, blue: 0.11))
        }
        .overlay(
            RoundedRectangle(cornerRadius: 6)
                .stroke(vm.isTxTransmitting ? Color.red.opacity(0.6) :
                        (!vm.isTextTxUnlocked ? Color.orange.opacity(0.45) : Color(red: 1.0, green: 0.72, blue: 0.14).opacity(0.35)),
                        lineWidth: 1)
        )
        .clipShape(RoundedRectangle(cornerRadius: 6))
        .onAppear {
            if vm.isTextTxUnlocked {
                DispatchQueue.main.asyncAfter(deadline: .now() + 0.05) {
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

private struct TxQueueRowView: View {
    let item: TxQueueItemModel

    private var badgeColor: Color {
        switch item.state {
        case 1: return Color(red: 1.0, green: 0.72, blue: 0.14)  // [SENDING]
        case 0: return Color.cyan                                 // [QUEUED]
        case 2: return Color(white: 0.45)                         // [SENT]
        default: return Color.red.opacity(0.75)                   // [STOPPED]
        }
    }

    private var rowBg: Color {
        switch item.state {
        case 1: return Color(red: 0.22, green: 0.16, blue: 0.05)
        case 0: return Color(red: 0.06, green: 0.13, blue: 0.18)
        default: return Color.white.opacity(0.03)
        }
    }

    var body: some View {
        HStack(alignment: .firstTextBaseline, spacing: 8) {
            Text(item.badgeText)
                .font(.system(size: 9.5, weight: .bold, design: .monospaced))
                .foregroundColor(item.state == 1 ? .black : badgeColor)
                .padding(.horizontal, 5)
                .padding(.vertical, 2)
                .background(item.state == 1 ? badgeColor : badgeColor.opacity(0.14))
                .cornerRadius(3)
                .frame(width: 72, alignment: .center)

            if item.state == 1 {
                let sentCount = min(item.charsSent, item.text.count)
                let sentPart = String(item.text.prefix(sentCount))
                let remPart = String(item.text.dropFirst(sentCount))
                (
                    Text(sentPart).foregroundColor(Color.green) +
                    Text(remPart).foregroundColor(.white)
                )
                .font(.system(size: 13.5, weight: .bold, design: .monospaced))
                .lineLimit(3)
            } else {
                Text(item.text)
                    .font(.system(size: 13, weight: item.state == 0 ? .semibold : .regular, design: .monospaced))
                    .foregroundColor(item.state == 0 ? Color(white: 0.92) : Color(white: 0.46))
                    .lineLimit(3)
            }

            Spacer(minLength: 0)
        }
        .padding(.horizontal, 8)
        .padding(.vertical, 6)
        .background(rowBg)
        .overlay(
            RoundedRectangle(cornerRadius: 4)
                .stroke(item.state == 1 ? Color(red: 1.0, green: 0.72, blue: 0.14).opacity(0.75) :
                        (item.state == 0 ? Color.cyan.opacity(0.35) : Color.clear), lineWidth: 1)
        )
        .cornerRadius(4)
    }
}
