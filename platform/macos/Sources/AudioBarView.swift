//---------------------------------------------
// @file: platform/macos/Sources/AudioBarView.swift
// @author: John Durham (KD8UFZ)
// @date: 2026-12-06
// @description: Top control toolbar hosting CoreAudio device routing, live speaker monitor pass-through, peak/RMS level meter, offline test tone, sidetone pitch snap, hardware keyer registry popover, and workspace pane toggles.
// @license: SPDX-License-Identifier: GPL-3.0-or-later
//---------------------------------------------

import SwiftUI

/// @brief Slim top audio control bar displaying live RX/TX LED, smart source classification badge,
///        CoreAudio device selector, speaker monitor pass-through, RMS/Peak meter, offline test signal,
///        200–750 Hz sidetone pitch snap, keyer registry popover, and TX/QSL/Settings triggers.
struct AudioBarView: View {
    // MARK: - ViewModel & Popover State

    /// @brief Shared reactive ViewModel supplying live audio telemetry, device lists, and keyer state.
    @ObservedObject var vm: EngineViewModel
    /// @brief Controls presentation of the hardware keyer registry & serial port popover.
    @State private var showKeyerPopover = false

    /// @brief Standard CW sidetone pitch presets (Hz) exposed in the one-click pitch snap picker.
    private let sidetonePresets: [Float] = [200, 300, 400, 500, 600, 650, 700, 750]

    // MARK: - Derived Styling Helpers

    /// @brief Accent color representing the active 5-tier CoreAudio input classification (`AudioSourceClass`).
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

    /// @brief Horizontal toolbar layout partitioned into audio routing, metering/diagnostics, pitch snap, and TX/hardware controls.
    var body: some View {
        HStack(spacing: 8) {
            // Section 1: Brand mark + live RX/TX key-down status LED (red=TX, green=RX, amber=idle).
            HStack(spacing: 5) {
                Circle()
                    .fill(vm.isTxKeyDown ? Color.red : (vm.isRxKeyDown ? Color.green : Color(red: 1.0, green: 0.72, blue: 0.14)))
                    .frame(width: 8, height: 8)
                Text("KiloCW")
                    .font(.system(size: 13, weight: .bold, design: .monospaced))
                    .foregroundColor(.white)
            }

            Divider().frame(height: 18)

            // Section 2: Native CoreAudio input device dropdown + 5-tier smart source priority badge.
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

            // Section 3: Start / Stop live CoreAudio RX input capture toggle.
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

            // Section 4: Live Speaker Monitor Pass-Through Toggle (ON / OFF / TX MUTE) + Output Gain Slider.
            HStack(spacing: 5) {
                Button(action: { vm.toggleSpeakerMonitor() }) {
                    HStack(spacing: 3) {
                        Image(systemName: vm.isSpeakerMonitorTxMuted
                              ? "speaker.slash.fill"
                              : (vm.isSpeakerMonitorOn ? "speaker.wave.2.fill" : "speaker.slash"))
                            .font(.system(size: 9.5, weight: .bold))
                        Text(vm.isSpeakerMonitorTxMuted
                             ? "TX MUTE"
                             : (vm.isSpeakerMonitorOn ? "Mon ON" : "Mon OFF"))
                            .font(.system(size: 9.5, weight: .bold, design: .monospaced))
                    }
                    .foregroundColor(vm.isSpeakerMonitorTxMuted
                                     ? .black
                                     : (vm.isSpeakerMonitorOn ? Color.black : Color(white: 0.68)))
                    .padding(.horizontal, 6)
                    .padding(.vertical, 4)
                    .background(vm.isSpeakerMonitorTxMuted
                                ? Color.orange
                                : (vm.isSpeakerMonitorOn ? Color.cyan : Color.white.opacity(0.08)))
                    .cornerRadius(4)
                }
                .buttonStyle(.plain)
                .help("Live incoming RX audio pass-through to Mac speakers (auto-mutes during active TX; defaults OFF on internal laptop mic)")

                Slider(
                    value: Binding(
                        get: { Double(vm.speakerMonitorVolume) },
                        set: { vm.setSpeakerMonitorVolume(Float($0)) }
                    ),
                    in: 0.0...1.0
                )
                .frame(width: 54)
                .controlSize(.mini)
                .disabled(!vm.isSpeakerMonitorOn)
                .help("Speaker Monitor pass-through volume (\(Int(vm.speakerMonitorVolume * 100))%)")
            }

            // Section 5: Horizontal RMS + Peak-Hold Level Meter & 0 dBFS CLIP LED.
            AudioLevelMeterView(rmsDb: vm.rmsDb, peakDb: vm.peakDb, clipping: vm.isClipping)
                .frame(width: 84, height: 18)

            // Section 6: Offline CW Test Signal generator toggle + quick 200 Hz / 700 Hz pitch flip button.
            HStack(spacing: 3) {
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

                // Quick 200 Hz / 700 Hz test pitch flip also snapping the decoder lock reticle to match.
                Button(action: {
                    let nextHz: Float = (vm.testSignalFreqHz < 400.0) ? 700.0 : 200.0
                    vm.configureTestSignalPitch(nextHz)
                    vm.snapToSidetonePreset(nextHz)
                }) {
                    Text(vm.testSignalFreqHz < 400.0 ? "→700" : "→200")
                        .font(.system(size: 9, weight: .semibold, design: .monospaced))
                        .foregroundColor(Color(white: 0.62))
                        .padding(.horizontal, 4)
                        .padding(.vertical, 4)
                        .background(Color.white.opacity(0.05))
                        .cornerRadius(3)
                }
                .buttonStyle(.plain)
                .help("Flip Test Signal & lock reticle between 200 Hz and 700 Hz")
            }

            Divider().frame(height: 18)

            // Section 7: Sidetone Offset Picker & One-Click Waterfall Snap (200 Hz – 750 Hz).
            HStack(spacing: 4) {
                Text("PITCH")
                    .font(.system(size: 9, weight: .semibold, design: .monospaced))
                    .foregroundColor(Color(white: 0.52))

                Picker("", selection: $vm.sidetonePresetHz) {
                    ForEach(sidetonePresets, id: \.self) { hz in
                        Text("\(Int(hz)) Hz").tag(hz)
                    }
                }
                .labelsHidden()
                .frame(width: 74)
                .controlSize(.small)

                Button(action: { vm.snapToSidetonePreset() }) {
                    Text("Snap")
                        .font(.system(size: 10, weight: .bold, design: .monospaced))
                        .foregroundColor(.black)
                        .padding(.horizontal, 6)
                        .padding(.vertical, 4)
                        .background(Color(red: 1.0, green: 0.72, blue: 0.14))
                        .cornerRadius(4)
                }
                .buttonStyle(.plain)
                .help("Snap waterfall reticle & bandpass filter to selected pitch (200–750 Hz)")
            }

            Spacer(minLength: 2)

            // Section 8: Background TX Active Warning Pill (visible after 1st Esc hides TX bar while FIFO drains).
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

            // Section 9: Live Keyer Hardware Status Badge & Serial Registry Popover trigger.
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

            // Section 10: TX Compose Bar Toggle (Cmd+I / Ctrl+I) — shows lock icon when Keyer Presence Gate is engaged.
            Button(action: { vm.toggleTxPane() }) {
                HStack(spacing: 4) {
                    if !vm.isTextTxUnlocked {
                        Image(systemName: "lock.fill")
                            .font(.system(size: 9))
                    }
                    Text("TX")
                        .font(.system(size: 10.5, weight: .bold, design: .monospaced))
                    Text("⌘I")
                        .font(.system(size: 9, weight: .medium, design: .monospaced))
                        .foregroundColor(vm.isTxPaneOpen ? .black.opacity(0.7) : Color(white: 0.55))
                }
                .foregroundColor(vm.isTxPaneOpen ? .black : (vm.isTextTxUnlocked ? Color(red: 1.0, green: 0.72, blue: 0.14) : Color(white: 0.55)))
                .padding(.horizontal, 8)
                .padding(.vertical, 4)
                .background(vm.isTxPaneOpen ? Color(red: 1.0, green: 0.72, blue: 0.14) : Color.white.opacity(0.08))
                .cornerRadius(4)
            }
            .buttonStyle(.plain)
            .help(vm.isTextTxUnlocked
                  ? "Toggle TX Compose & FIFO Queue pane (Cmd+I / Ctrl+I)"
                  : "Manual Key Mode — Connect USB Keyer to unlock Text TX")

            // Section 11: Compact Hide/Show QSL Logger Pane Toggle (Cmd+L).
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

            // Section 12: Modal Settings Sheet Button (Cmd+,).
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
        .background(Color(red: 0.065, green: 0.085, blue: 0.12))
        .overlay(
            Rectangle()
                .frame(height: 1)
                .foregroundColor(Color.white.opacity(0.08)),
            alignment: .bottom
        )
    }

    /// @brief Computes the operator-facing label for the hardware keyer badge (Simulated, Native, Generic USB, or Manual).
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

/// @brief Compact horizontal audio level meter displaying green-yellow-orange RMS fill, peak-hold tick, and CLIP LED.
private struct AudioLevelMeterView: View {
    // MARK: - Meter Inputs

    /// @brief Current RMS input level in dBFS.
    let rmsDb: Float
    /// @brief Decaying peak-hold input level in dBFS.
    let peakDb: Float
    /// @brief `true` when input samples hit full-scale clipping (`>= 0 dBFS`).
    let clipping: Bool

    /// @brief Normalizes a dBFS value in `[-60, 0]` onto `[0.0, 1.0]` for bar width calculation.
    /// @param db Signal level in dBFS.
    /// @return Clamped normalized scalar in `[0.0, 1.0]`.
    private func dbToNorm(_ db: Float) -> CGFloat {
        let clamped = min(max(db, -60.0), 0.0)
        return CGFloat((clamped + 60.0) / 60.0)
    }

    /// @brief Renders the horizontal RMS gradient bar, sliding peak-hold indicator, and right-aligned CLIP badge.
    var body: some View {
        HStack(spacing: 4) {
            // Horizontal RMS gradient track with peak-hold cursor.
            GeometryReader { geo in
                let w = geo.size.width
                let rmsW = w * dbToNorm(rmsDb)
                let peakX = w * dbToNorm(peakDb)

                ZStack(alignment: .leading) {
                    RoundedRectangle(cornerRadius: 3)
                        .fill(Color.black.opacity(0.65))

                    RoundedRectangle(cornerRadius: 2)
                        .fill(
                            LinearGradient(
                                colors: [Color.green, Color.yellow, Color.orange],
                                startPoint: .leading,
                                endPoint: .trailing
                            )
                        )
                        .frame(width: max(0, rmsW))

                    if peakDb > -58.0 {
                        Rectangle()
                            .fill(peakDb > -3.0 ? Color.red : Color.white)
                            .frame(width: 2)
                            .offset(x: min(max(0, peakX - 1), w - 2))
                    }
                }
                .overlay(
                    RoundedRectangle(cornerRadius: 3)
                        .stroke(Color.white.opacity(0.12), lineWidth: 1)
                )
            }
            .frame(height: 10)

            // Red CLIP warning indicator illuminated when input headroom is exceeded.
            Text("CLIP")
                .font(.system(size: 8, weight: .bold, design: .monospaced))
                .foregroundColor(clipping ? .white : Color(white: 0.35))
                .padding(.horizontal, 3)
                .padding(.vertical, 2)
                .background(clipping ? Color.red : Color.white.opacity(0.05))
                .cornerRadius(3)
        }
    }
}

/// @brief Popover inspector displaying the active USB keyer profile, firmware handshake, offline simulator toggle,
///        TX sidetone volume slider, and manual IOKit serial port connection controls.
private struct KeyerSettingsPopover: View {
    /// @brief Shared reactive ViewModel managing keyer profiles, IOKit serial ports, and sidetone volume.
    @ObservedObject var vm: EngineViewModel

    /// @brief Vertical popover form listing active keyer telemetry, simulator switch, sidetone gain, and serial picker.
    var body: some View {
        VStack(alignment: .leading, spacing: 10) {
            // Popover Title Header & Verification Status Pill
            HStack {
                Text("KEYER DEVICE REGISTRY")
                    .font(.system(size: 11, weight: .bold, design: .monospaced))
                    .foregroundColor(Color(red: 1.0, green: 0.72, blue: 0.14))
                Spacer()
                Text(vm.isKeyerConnected ? "VERIFIED" : "MANUAL")
                    .font(.system(size: 9.5, weight: .bold, design: .monospaced))
                    .foregroundColor(vm.isKeyerConnected ? .green : .orange)
            }

            // Active status summary card (profile name, handshake banner, paired audio routing path).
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

            // Offline Simulated KiloCW Hardware Keyer Toggle (for verifying Presence Gate & Type C audio routing).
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

            // Built-in Audio Sidetone Monitor Level (0%–80% headroom cap).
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

            // Physical USB Keyer Profile & `/dev/cu.*` Serial Port Selector with rescan and connect/disconnect actions.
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
