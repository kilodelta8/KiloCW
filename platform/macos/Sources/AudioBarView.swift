//---------------------------------------------
// @file: platform/macos/Sources/AudioBarView.swift
// @author: John Durham (KD8UFZ)
// @date: 2026-12-23
// @description: Top toolbar for CoreAudio input and Monitor Output routing, speaker monitor toggle/volume, test tone, filter bandwidth cursor control, nearest-signal SNAP, Contest Mode, keyer popover, and pane toggles.
// @andMore: Isolates 15 Hz RX/TX LED and monitor TX-mute badges into leaf views so toolbar controls never rebuild on telemetry ticks.
// @license: SPDX-License-Identifier: GPL-3.0-or-later
//---------------------------------------------

import SwiftUI

/// @brief Isolated 15 Hz RX/TX carrier LED leaf view preventing top-bar rebuilds on telemetry ticks.
private struct AudioBarStatusLed: View {
    @ObservedObject var telemetry: TelemetryViewModel

    var body: some View {
        Circle()
            .fill(telemetry.isTxKeyDown ? Color.red : (telemetry.isRxKeyDown ? Color.green : Color(red: 1.0, green: 0.72, blue: 0.14)))
            .frame(width: 8, height: 8)
    }
}

/// @brief Isolated speaker monitor toggle button observing only `TelemetryViewModel.isSpeakerMonitorTxMuted`.
private struct AudioBarMonitorButton: View {
    @ObservedObject var telemetry: TelemetryViewModel
    let isMonitorOn: Bool
    let onToggle: () -> Void

    var body: some View {
        Button(action: onToggle) {
            HStack(spacing: 3) {
                Image(systemName: telemetry.isSpeakerMonitorTxMuted
                      ? "speaker.slash.fill"
                      : (isMonitorOn ? "speaker.wave.2.fill" : "speaker.slash"))
                    .font(.system(size: 9.5, weight: .bold))
                Text(telemetry.isSpeakerMonitorTxMuted
                     ? "TX MUTE"
                     : (isMonitorOn ? "Mon ON" : "Mon OFF"))
                    .font(.system(size: 9.5, weight: .bold, design: .monospaced))
            }
            .foregroundColor(telemetry.isSpeakerMonitorTxMuted
                             ? .black
                             : (isMonitorOn ? Color.black : Color(white: 0.68)))
            .padding(.horizontal, 6)
            .padding(.vertical, 4)
            .background(telemetry.isSpeakerMonitorTxMuted
                        ? Color.orange
                        : (isMonitorOn ? Color.cyan : Color.white.opacity(0.08)))
            .cornerRadius(4)
        }
        .buttonStyle(.plain)
        .help("Live incoming RX audio pass-through to Mac speakers (auto-mutes during active TX; defaults OFF on internal laptop mic)")
    }
}

/// @brief Top audio bar: RX/TX LED, input classification badge, CoreAudio device picker,
///        speaker monitor pass-through, test tone, 200-750 Hz filter bandwidth + nearest-signal SNAP,
///        Contest Mode selector, keyer popover, and pane toggles.
struct AudioBarView: View {
    // MARK: - ViewModel & Popover State

    /// @brief Shared ViewModel supplying audio state, device lists, contest mode, and keyer status.
    @ObservedObject var vm: EngineViewModel
    /// @brief Controls the hardware keyer & serial port popover.
    @State private var showKeyerPopover = false

    /// @brief Filter passband width presets (Hz) synced to DSP bandpass and waterfall cursor width.
    private let bandwidthPresets: [Float] = [200, 300, 400, 500, 600, 650, 700, 750]

    // MARK: - Derived Styling Helpers

    /// @brief Badge color for the active 5-tier CoreAudio input class.
    private var sourceBadgeColor: Color {
        switch vm.activeAudioSourceClass {
        case .kiloCwHardware: return Color(red: 0.22, green: 0.90, blue: 0.55)
        case .thirdPartyRadio: return Color(red: 0.35, green: 0.85, blue: 1.0)
        case .usbRigAudio: return Color.cyan
        case .builtInTrrs: return Color(red: 1.0, green: 0.72, blue: 0.14)
        case .unknown: return Color(white: 0.55)
        }
    }

    // MARK: - View Body

    /// @brief Top toolbar layout + dedicated Contest Mode strip when Contest Mode is active.
    var body: some View {
        VStack(spacing: 0) {
            HStack(spacing: 7) {
            HStack(spacing: 5) {
                AudioBarStatusLed(telemetry: vm.telemetry)
                Text("KiloCW")
                    .font(.system(size: 13, weight: .bold, design: .monospaced))
                    .foregroundColor(.white)
            }

            Divider().frame(height: 18)

            Picker("", selection: Binding(
                get: { vm.selectedDeviceID },
                set: { vm.selectAudioDevice($0) }
            )) {
                if vm.inputDevices.isEmpty {
                    Text("No Audio Input").tag(UInt32(0))
                } else {
                    ForEach(vm.inputDevices) { dev in
                        Text(dev.name).tag(dev.deviceID)
                    }
                }
            }
            .labelsHidden()
            .frame(maxWidth: 150)
            .controlSize(.small)

            Text(vm.activeAudioBadgeLabel)
                .font(.system(size: 8.5, weight: .bold, design: .monospaced))
                .foregroundColor(sourceBadgeColor)
                .padding(.horizontal, 5)
                .padding(.vertical, 3)
                .background(sourceBadgeColor.opacity(0.14))
                .overlay(
                    RoundedRectangle(cornerRadius: 4)
                        .stroke(sourceBadgeColor.opacity(0.4), lineWidth: 1)
                )
                .cornerRadius(4)
                .help(vm.activeAudioSourceClass.descriptionText)

            Button(action: { vm.toggleAudioInput() }) {
                HStack(spacing: 4) {
                    Image(systemName: vm.isAudioRunning ? "stop.fill" : "waveform")
                        .font(.system(size: 9.5, weight: .bold))
                    Text(vm.isAudioRunning ? "Stop" : "Start")
                        .font(.system(size: 10.5, weight: .semibold, design: .monospaced))
                }
                .foregroundColor(vm.isAudioRunning ? .black : .white)
                .padding(.horizontal, 8)
                .padding(.vertical, 4)
                .background(vm.isAudioRunning ? Color(red: 0.22, green: 0.85, blue: 0.45) : Color.white.opacity(0.12))
                .cornerRadius(4)
            }
            .buttonStyle(.plain)

            HStack(spacing: 5) {
                AudioBarMonitorButton(
                    telemetry: vm.telemetry,
                    isMonitorOn: vm.isSpeakerMonitorOn,
                    onToggle: { vm.toggleSpeakerMonitor() }
                )

                Picker("", selection: Binding(
                    get: { vm.selectedOutputDeviceID },
                    set: { vm.selectOutputDevice($0) }
                )) {
                    if vm.outputDevices.isEmpty {
                        Text("Built-in Speakers").tag(UInt32(0))
                    } else {
                        ForEach(vm.outputDevices) { dev in
                            Text(dev.name).tag(dev.deviceID)
                        }
                    }
                }
                .labelsHidden()
                .frame(maxWidth: 124)
                .controlSize(.small)
                .help("Monitor Output Device (defaults to built-in speakers instead of External Headphones when a TRRS splitter is connected)")

                Slider(
                    value: Binding(
                        get: { Double(vm.speakerMonitorVolume) },
                        set: { vm.setSpeakerMonitorVolume(Float($0)) }
                    ),
                    in: 0.0...1.0
                )
                .frame(width: 48)
                .controlSize(.mini)
                .disabled(!vm.isSpeakerMonitorOn)
                .help("Speaker Monitor pass-through volume (\(Int(vm.speakerMonitorVolume * 100))%)")
            }

            Button(action: { vm.toggleTestSignal() }) {
                HStack(spacing: 4) {
                    Circle()
                        .fill(vm.isTestSignalOn ? Color(red: 0.15, green: 0.85, blue: 0.95) : Color(white: 0.4))
                        .frame(width: 6, height: 6)
                    Text("Test \(Int(vm.testSignalFreqHz))Hz")
                        .font(.system(size: 10, weight: .medium, design: .monospaced))
                }
                .foregroundColor(vm.isTestSignalOn ? Color(red: 0.65, green: 0.95, blue: 1.0) : Color(white: 0.68))
                .padding(.horizontal, 6)
                .padding(.vertical, 4)
                .background(vm.isTestSignalOn ? Color(red: 0.08, green: 0.25, blue: 0.34) : Color.white.opacity(0.06))
                .overlay(
                    RoundedRectangle(cornerRadius: 4)
                        .stroke(vm.isTestSignalOn ? Color.cyan.opacity(0.6) : Color.white.opacity(0.08), lineWidth: 1)
                )
                .cornerRadius(4)
            }
            .buttonStyle(.plain)
            .help("Toggle simulated CW test signal (CQ CQ DE KD8UFZ K)")

            Divider().frame(height: 18)

            HStack(spacing: 4) {
                Text("BW")
                    .font(.system(size: 9, weight: .semibold, design: .monospaced))
                    .foregroundColor(Color(white: 0.52))

                Picker("", selection: Binding(
                    get: { vm.filterBandwidthHz },
                    set: { vm.setFilterBandwidthHz($0) }
                )) {
                    ForEach(bandwidthPresets, id: \.self) { hz in
                        Text("\(Int(hz)) Hz").tag(hz)
                    }
                }
                .labelsHidden()
                .frame(width: 72)
                .controlSize(.small)
                .help("CW filter & waterfall passband cursor width (200–750 Hz)")

                Button(action: { vm.snapToNearestSignal() }) {
                    Text("SNAP")
                        .font(.system(size: 10, weight: .bold, design: .monospaced))
                        .foregroundColor(.black)
                        .frame(width: 46, height: 24)
                        .background(Color(red: 1.0, green: 0.72, blue: 0.14))
                        .cornerRadius(4)
                }
                .buttonStyle(.plain)
                .fixedSize()
                .help("Snap waterfall center line dead-on to the nearest identifiable CW signal peak")
            }

            Divider().frame(height: 18)

            Button(action: { vm.isContestModeOn.toggle() }) {
                HStack(spacing: 4) {
                    Image(systemName: vm.isContestModeOn ? "trophy.fill" : "trophy")
                        .font(.system(size: 9.5, weight: .bold))
                    Text(vm.isContestModeOn
                         ? (vm.activeContestId.isEmpty ? "CONTEST" : vm.activeContestId)
                         : "CONTEST")
                        .font(.system(size: 9.5, weight: .bold, design: .monospaced))
                        .lineLimit(1)
                }
                .foregroundColor(vm.isContestModeOn ? .black : Color(white: 0.72))
                .padding(.horizontal, 7)
                .padding(.vertical, 4)
                .background(vm.isContestModeOn ? Color(red: 1.0, green: 0.72, blue: 0.14) : Color.white.opacity(0.08))
                .overlay(
                    RoundedRectangle(cornerRadius: 4)
                        .stroke(vm.isContestModeOn ? Color(red: 1.0, green: 0.84, blue: 0.35) : Color.white.opacity(0.12), lineWidth: 1)
                )
                .cornerRadius(4)
            }
            .buttonStyle(.plain)
            .fixedSize()
            .help(vm.isContestModeOn
                  ? "Contest Mode ON (\(vm.activeContestId.isEmpty ? "Enter manual contest ID below" : vm.activeContestId)) — click to turn off"
                  : "Enable Contest Mode (choose preset or custom Contest ID for all logged QSOs)")

            Spacer(minLength: 2)

            // Shown after 1st Esc hides the TX bar while the FIFO is still draining.
            if vm.isTxTransmitting && !vm.isTxPaneOpen {
                Button(action: { vm.abortTx() }) {
                    HStack(spacing: 4) {
                        Circle()
                            .fill(Color.white)
                            .frame(width: 6, height: 6)
                        Text("TX ACTIVE • Esc Abort")
                            .font(.system(size: 9.5, weight: .bold, design: .monospaced))
                    }
                    .foregroundColor(.white)
                    .padding(.horizontal, 7)
                    .padding(.vertical, 4)
                    .background(Color.red)
                    .cornerRadius(4)
                }
                .buttonStyle(.plain)
                .help("Active FIFO transmission draining in background — press Esc to abort immediately")
            }

            Button(action: {
                vm.refreshSerialPortsAndAutoProbe()
                showKeyerPopover.toggle()
            }) {
                HStack(spacing: 5) {
                    Circle()
                        .fill(vm.isKeyerConnected ? Color.green : Color(white: 0.45))
                        .frame(width: 6, height: 6)
                    Text(keyerBadgeLabel)
                        .font(.system(size: 10, weight: .semibold, design: .monospaced))
                }
                .foregroundColor(vm.isKeyerConnected ? Color(red: 0.30, green: 0.95, blue: 0.55) : Color(white: 0.72))
                .padding(.horizontal, 8)
                .padding(.vertical, 4)
                .background(vm.isKeyerConnected ? Color.green.opacity(0.16) : Color.white.opacity(0.07))
                .overlay(
                    RoundedRectangle(cornerRadius: 4)
                        .stroke(vm.isKeyerConnected ? Color.green.opacity(0.45) : Color.white.opacity(0.1), lineWidth: 1)
                )
                .cornerRadius(4)
            }
            .buttonStyle(.plain)
            .popover(isPresented: $showKeyerPopover, arrowEdge: .bottom) {
                KeyerSettingsPopover(vm: vm)
            }

            Button(action: { vm.focusTxCompose() }) {
                HStack(spacing: 4) {
                    if !vm.isTextTxUnlocked {
                        Image(systemName: "lock.fill")
                            .font(.system(size: 9))
                    }
                    Text("TX")
                        .font(.system(size: 10.5, weight: .bold, design: .monospaced))
                    Text("⌘I")
                        .font(.system(size: 9, weight: .medium, design: .monospaced))
                        .foregroundColor(vm.isTextTxUnlocked ? Color(white: 0.65) : Color(white: 0.42))
                }
                .foregroundColor(vm.isTextTxUnlocked ? Color(red: 1.0, green: 0.72, blue: 0.14) : Color(white: 0.48))
                .padding(.horizontal, 8)
                .padding(.vertical, 4)
                .background(Color.white.opacity(0.08))
                .cornerRadius(4)
            }
            .buttonStyle(.plain)
            .fixedSize()
            .help(vm.isTextTxUnlocked
                  ? "Focus permanent bottom TX entry bar (Cmd+I / Ctrl+I)"
                  : "Connect USB Keyer to Enable Text TX")

            Button(action: { vm.toggleQsoLogger() }) {
                Image(systemName: "sidebar.right")
                    .font(.system(size: 12, weight: .semibold))
                    .foregroundColor(vm.isQsoLoggerVisible ? Color.cyan : Color(white: 0.55))
                    .padding(5)
                    .background(vm.isQsoLoggerVisible ? Color.cyan.opacity(0.14) : Color.white.opacity(0.07))
                    .cornerRadius(4)
            }
            .buttonStyle(.plain)
            .help(vm.isQsoLoggerVisible ? "Hide QSL Logger Pane (⌘L)" : "Show QSL Logger Pane (⌘L)")

            Button(action: { vm.showSettingsSheet = true }) {
                Image(systemName: "gearshape.fill")
                    .font(.system(size: 12))
                    .foregroundColor(Color(white: 0.72))
                    .padding(5)
                    .background(Color.white.opacity(0.07))
                    .cornerRadius(4)
            }
            .buttonStyle(.plain)
            .help("Settings & OrdnanceOS Team Sync (⌘,)")
            }
            .padding(.horizontal, 10)
            .padding(.vertical, 6)

            // Dedicated Contest Mode selector bar: always visible and never clipped when Contest Mode is ON.
            if vm.isContestModeOn {
                Divider().background(Color(red: 1.0, green: 0.72, blue: 0.14).opacity(0.30))
                HStack(spacing: 10) {
                    HStack(spacing: 5) {
                        Image(systemName: "trophy.fill")
                            .font(.system(size: 10, weight: .bold))
                            .foregroundColor(Color(red: 1.0, green: 0.72, blue: 0.14))
                        Text("CONTEST MODE ACTIVE")
                            .font(.system(size: 10, weight: .bold, design: .monospaced))
                            .foregroundColor(Color(red: 1.0, green: 0.78, blue: 0.25))
                    }

                    Picker("Contest", selection: $vm.selectedContestPreset) {
                        ForEach(EngineViewModel.contestPresets, id: \.self) { preset in
                            Text(preset).tag(preset)
                        }
                    }
                    .labelsHidden()
                    .frame(width: 175)
                    .controlSize(.small)

                    if vm.selectedContestPreset == "Manual..." {
                        TextField("Enter Manual Contest ID (e.g. OH-QSO-PARTY)", text: Binding(
                            get: { vm.customContestName },
                            set: { vm.customContestName = $0.uppercased() }
                        ))
                        .textFieldStyle(.plain)
                        .font(.system(size: 11, weight: .bold, design: .monospaced))
                        .foregroundColor(Color(red: 1.0, green: 0.88, blue: 0.40))
                        .padding(.horizontal, 8)
                        .padding(.vertical, 4)
                        .frame(width: 240)
                        .background(Color.black.opacity(0.65))
                        .overlay(
                            RoundedRectangle(cornerRadius: 4)
                                .stroke(Color(red: 1.0, green: 0.72, blue: 0.14).opacity(0.75), lineWidth: 1)
                        )
                        .cornerRadius(4)
                    }

                    if !vm.activeContestId.isEmpty {
                        Text("Tagging QSOs: <CONTEST_ID> = \(vm.activeContestId)")
                            .font(.system(size: 10, weight: .semibold, design: .monospaced))
                            .foregroundColor(Color.cyan)
                            .lineLimit(1)
                    } else {
                        Text("Enter a custom contest name to tag new QSOs")
                            .font(.system(size: 10, weight: .semibold, design: .monospaced))
                            .foregroundColor(Color.orange)
                            .lineLimit(1)
                    }

                    Spacer()

                    Button("Turn Off") {
                        vm.isContestModeOn = false
                    }
                    .buttonStyle(.plain)
                    .font(.system(size: 9.5, weight: .bold, design: .monospaced))
                    .foregroundColor(.white)
                    .padding(.horizontal, 8)
                    .padding(.vertical, 3)
                    .background(Color.white.opacity(0.12))
                    .cornerRadius(4)
                }
                .padding(.horizontal, 10)
                .padding(.vertical, 5)
                .background(Color(red: 0.13, green: 0.10, blue: 0.04))
            }
        }
        .background(Color(red: 0.065, green: 0.085, blue: 0.12))
        .overlay(
            Rectangle()
                .frame(height: 1)
                .foregroundColor(Color.white.opacity(0.08)),
            alignment: .bottom
        )
    }

    /// @brief Status label for the hardware keyer badge.
    private var keyerBadgeLabel: String {
        if vm.isSimulatedKiloCwKeyer {
            return "KiloCW Keyer: Connected (Sim)"
        }
        if vm.isKeyerConnected {
            return vm.keyerIsKiloCwNative ? "KiloCW Keyer: Connected" : "USB Keyer: Connected"
        }
        return "Manual Key Mode"
    }
}

/// @brief Popover for inspecting the active USB keyer profile, simulator toggle, sidetone gain, and serial port connection.
private struct KeyerSettingsPopover: View {
    /// @brief Shared ViewModel managing keyer profiles, serial ports, and sidetone volume.
    @ObservedObject var vm: EngineViewModel

    /// @brief Popover form body.
    var body: some View {
        VStack(alignment: .leading, spacing: 10) {
            HStack {
                Text("KEYER DEVICE REGISTRY")
                    .font(.system(size: 11, weight: .bold, design: .monospaced))
                    .foregroundColor(Color(red: 1.0, green: 0.72, blue: 0.14))
                Spacer()
                Text(vm.isKeyerConnected ? "VERIFIED" : "MANUAL")
                    .font(.system(size: 9.5, weight: .bold, design: .monospaced))
                    .foregroundColor(vm.isKeyerConnected ? .green : .orange)
            }

            VStack(alignment: .leading, spacing: 2) {
                Text(vm.keyerProfileName)
                    .font(.system(size: 12, weight: .semibold, design: .monospaced))
                if !vm.keyerFirmwareBanner.isEmpty {
                    Text("Handshake: \(vm.keyerFirmwareBanner)")
                        .font(.system(size: 10, design: .monospaced))
                        .foregroundColor(.green)
                }
                Text("Audio Path: \(vm.activeAudioSourceClass.descriptionText)")
                    .font(.system(size: 10, design: .monospaced))
                    .foregroundColor(.secondary)
            }
            .padding(8)
            .frame(maxWidth: .infinity, alignment: .leading)
            .background(Color.black.opacity(0.25))
            .cornerRadius(5)

            Toggle(isOn: Binding(
                get: { vm.isSimulatedKiloCwKeyer },
                set: { vm.setSimulatedKiloCwKeyer($0) }
            )) {
                VStack(alignment: .leading, spacing: 1) {
                    Text("Simulate KiloCW USB Keyer (Offline Test)")
                        .font(.system(size: 11.5, weight: .semibold))
                    Text("Unlocks Text TX & activates Type C TRS-USB audio badge")
                        .font(.system(size: 9.5))
                        .foregroundColor(.secondary)
                }
            }
            .toggleStyle(.switch)
            .controlSize(.small)

            Divider()

            // Capped at 80% for output headroom.
            VStack(alignment: .leading, spacing: 4) {
                HStack {
                    Text("Sidetone Monitor")
                        .font(.system(size: 11.5, weight: .semibold))
                    Spacer()
                    Text("\(Int(vm.sidetoneVolume * 100))%")
                        .font(.system(size: 10.5, design: .monospaced))
                }
                Slider(
                    value: Binding(
                        get: { Double(vm.sidetoneVolume) },
                        set: { vm.setSidetoneVolume(Float($0)) }
                    ),
                    in: 0.0...0.8
                )
            }

            Divider()

            VStack(alignment: .leading, spacing: 6) {
                HStack {
                    Text("Physical USB Keyer")
                        .font(.system(size: 11.5, weight: .semibold))
                    Spacer()
                    Button(action: { vm.refreshSerialPortsAndAutoProbe() }) {
                        Image(systemName: "arrow.clockwise")
                            .font(.system(size: 11))
                    }
                    .buttonStyle(.plain)
                    .help("Rescan IOKit USB serial ports & auto-probe registry")
                }

                Picker("Profile", selection: $vm.selectedKeyerProfileID) {
                    ForEach(vm.keyerProfiles) { prof in
                        Text(prof.displayName).tag(prof.id)
                    }
                }
                .controlSize(.small)

                Picker("Port", selection: $vm.selectedSerialPort) {
                    if vm.serialPorts.isEmpty {
                        Text("No /dev/cu.* ports found").tag("")
                    } else {
                        ForEach(vm.serialPorts) { p in
                            Text(p.displayLabel).tag(p.path)
                        }
                    }
                }
                .controlSize(.small)

                HStack {
                    Button(vm.isKeyerConnected && !vm.isSimulatedKiloCwKeyer ? "Disconnect" : "Connect & Verify") {
                        vm.toggleConnectSelectedKeyer()
                    }
                    .controlSize(.small)
                    .disabled(!(vm.isKeyerConnected && !vm.isSimulatedKiloCwKeyer) && vm.selectedSerialPort.isEmpty)

                    Spacer()
                    if !vm.serialStatusMessage.isEmpty {
                        Text(vm.serialStatusMessage)
                            .font(.system(size: 9.5, design: .monospaced))
                            .foregroundColor(vm.isKeyerConnected ? .green : .orange)
                            .lineLimit(1)
                    }
                }
            }
        }
        .padding(14)
        .frame(width: 350)
    }
}
