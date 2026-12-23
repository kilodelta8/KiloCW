//---------------------------------------------
// @file: platform/macos/Sources/SettingsView.swift
// @author: John Durham (KD8UFZ)
// @date: 2026-12-07
// @description: Modal Settings sheet (Cmd+,) with tabs for Audio, Keyer, Station/ADIF, ProSigns, and OrdnanceOS.
// @license: SPDX-License-Identifier: GPL-3.0-or-later
//---------------------------------------------

import SwiftUI

/// @brief Modal Settings sheet (`Cmd+,`) with 5 configuration tabs:
///        1. Audio & Waterfall (sidetone pitch with N/n->9 entry, squelch, palette)
///        2. Keyer Hardware (profile, Presence Gate, simulator, WPM & Farnsworth, ESP32-S3 NVS)
///        3. Station & ADIF (ADIF 3.1.4 station profile and logbook path)
///        4. ProSigns (standard & custom CW ProSigns with turn-end control)
///        5. OrdnanceOS (team/node sync scaffold and bug reporting)
struct SettingsView: View {
    // MARK: - View State & Constants

    @ObservedObject var vm: EngineViewModel
    @Environment(\.dismiss) private var dismiss
    @State private var selectedTab: Int = 0

    // Custom ProSign draft fields
    @State private var newProSignCode: String = ""
    @State private var newProSignMeaning: String = ""
    @State private var newProSignToken: String = ""
    @State private var newProSignEndOfTurn: Bool = false

    // Numeric cut-number entry drafts (WPM & Sidetone Pitch)
    @State private var wpmDraft: String = ""
    @State private var pitchDraft: String = ""

    private let sidetonePresets: [Float] = [200, 300, 400, 500, 600, 650, 700, 750]

    var body: some View {
        VStack(spacing: 0) {
            HStack {
                Text("KiloCW SETTINGS")
                    .font(.system(size: 13, weight: .bold, design: .monospaced))
                    .foregroundColor(Color(red: 1.0, green: 0.72, blue: 0.14))
                Text("v1.1.1-Alpha")
                    .font(.system(size: 10, design: .monospaced))
                    .foregroundColor(Color(white: 0.5))
                Spacer()
                Button("Done") {
                    vm.saveSettings()
                    dismiss()
                }
                .keyboardShortcut(.return, modifiers: [.command])
                .controlSize(.small)
            }
            .padding(.horizontal, 16)
            .padding(.vertical, 10)
            .background(Color(red: 0.07, green: 0.09, blue: 0.13))

            Divider().background(Color.white.opacity(0.08))

            TabView(selection: $selectedTab) {
                // Tab 0: Audio & Waterfall
                Form {
                    Section("Receiver Audio & Pitch (200–1,200 Hz)") {
                        Picker("Default Sidetone Offset", selection: $vm.sidetonePresetHz) {
                            ForEach(sidetonePresets, id: \.self) { hz in
                                Text("\(Int(hz)) Hz").tag(hz)
                            }
                        }
                        .onChange(of: vm.sidetonePresetHz) { newHz in
                            pitchDraft = "\(Int(newHz))"
                            vm.snapToSidetonePreset(newHz)
                            vm.saveSettings()
                        }

                        HStack {
                            Text("Custom Pitch (Hz, N→9)")
                            Spacer()
                            TextField("700", text: Binding(
                                get: { pitchDraft.isEmpty ? "\(Int(vm.lockFreqHz.rounded()))" : pitchDraft },
                                set: { raw in
                                    let clean = CutNumberConverter.sanitizeNumeric(raw, allowDecimal: false, maxLength: 4)
                                    pitchDraft = clean
                                    if let hz = Float(clean), hz >= 200, hz <= 1200 {
                                        vm.setLockFrequency(hz)
                                    }
                                }
                            ))
                            .font(.system(size: 12, design: .monospaced))
                            .frame(width: 72)
                            .multilineTextAlignment(.trailing)
                        }

                        HStack {
                            Text("Noise Squelch Sensitivity")
                            Slider(
                                value: Binding(
                                    get: { Double(vm.squelchDb) },
                                    set: { vm.setSquelchDb(Float($0)); vm.saveSettings() }
                                ),
                                in: 6.0...24.0
                            )
                            Text(String(format: "%.1f dB", vm.squelchDb))
                                .font(.system(size: 11, design: .monospaced))
                                .frame(width: 52, alignment: .trailing)
                        }

                        Picker("Waterfall Color Map", selection: $vm.waterfallColorMap) {
                            ForEach(WaterfallColorMapOption.allCases) { opt in
                                Text(opt.label).tag(opt)
                            }
                        }
                        .onChange(of: vm.waterfallColorMap) { _ in vm.saveSettings() }
                    }

                    Section("Transcript Auto-Clear Policy (RAM-Only Session)") {
                        Toggle("Auto-clear visible chat when a QSO/QSL is logged", isOn: $vm.autoClearChatOnQsoLogged)
                            .onChange(of: vm.autoClearChatOnQsoLogged) { _ in vm.saveSettings() }

                        Toggle("Auto-clear visible chat when locking onto a new signal", isOn: $vm.autoClearChatOnSignalLock)
                            .onChange(of: vm.autoClearChatOnSignalLock) { _ in vm.saveSettings() }

                        Text("When both options are off, chat clears manually only. Left-clicking Clear hides only the visible display; right-clicking Clear permanently deletes all session chat messages. Chat is never saved on app exit.")
                            .font(.system(size: 10))
                            .foregroundColor(.secondary)
                    }

                    Section("Active Input Classification") {
                        LabeledContent("Detected Path", value: vm.activeAudioSourceClass.descriptionText)
                    }
                }
                .formStyle(.grouped)
                .tabItem { Label("Audio", systemImage: "waveform") }
                .tag(0)

                // Tab 1: Keyer Hardware
                Form {
                    Section("Detected Keyer Profile") {
                        LabeledContent("Status", value: vm.isKeyerConnected ? "Connected" : "Manual Key Mode")
                        LabeledContent("Profile", value: vm.keyerProfileName)
                        if !vm.keyerFirmwareBanner.isEmpty {
                            LabeledContent("Handshake", value: vm.keyerFirmwareBanner)
                        }
                    }

                    Section("Keyer Presence Gate & Simulation") {
                        Toggle("Auto-lockout Text TX when no USB keyer is connected", isOn: Binding(
                            get: { vm.keyerPresenceGateEnabled },
                            set: { vm.setKeyerPresenceGate($0) }
                        ))

                        Toggle("Simulate KiloCW Hardware Keyer (Offline Testing)", isOn: Binding(
                            get: { vm.isSimulatedKiloCwKeyer },
                            set: { vm.setSimulatedKiloCwKeyer($0) }
                        ))
                    }

                    Section("TX Speed & Farnsworth Timing") {
                        HStack {
                            Text("TX Character Speed (N→9)")
                            Slider(
                                value: Binding(
                                    get: { Double(vm.txWpm) },
                                    set: {
                                        vm.setTxWpm(Float($0))
                                        wpmDraft = "\(Int($0.rounded()))"
                                    }
                                ),
                                in: 5.0...45.0,
                                step: 1.0
                            )
                            TextField("20", text: Binding(
                                get: { wpmDraft.isEmpty ? "\(Int(vm.txWpm.rounded()))" : wpmDraft },
                                set: { raw in
                                    let clean = CutNumberConverter.sanitizeNumeric(raw, allowDecimal: false, maxLength: 2)
                                    wpmDraft = clean
                                    if let val = Float(clean), val >= 5, val <= 45 {
                                        vm.setTxWpm(val)
                                    }
                                }
                            ))
                            .font(.system(size: 11.5, design: .monospaced))
                            .frame(width: 44)
                            .multilineTextAlignment(.trailing)
                            Text("WPM")
                                .font(.system(size: 10.5, design: .monospaced))
                        }

                        HStack {
                            Text("Farnsworth Spacing")
                            Slider(
                                value: Binding(
                                    get: { Double(vm.farnsworthWpm) },
                                    set: { vm.farnsworthWpm = Float($0); vm.saveSettings() }
                                ),
                                in: 0.0...35.0,
                                step: 1.0
                            )
                            Text(vm.farnsworthWpm < 5.0 ? "Off" : "\(Int(vm.farnsworthWpm.rounded())) WPM")
                                .font(.system(size: 11, design: .monospaced))
                                .frame(width: 56, alignment: .trailing)
                        }
                    }

                    Section("KiloCW Keyer Hub Hardware (ESP32-S3 Composite USB & NVS)") {
                        Picker("USB / HID Output Profile", selection: Binding(
                            get: { vm.keyerHubPreset },
                            set: { vm.keyerHubPreset = $0; vm.applyKeyerHubHardwareConfig() }
                        )) {
                            Text("Mode 1 — KiloCW Native Serial + Audio Hub").tag("KILOCW")
                            Text("Mode 2 — VBand / HRD Bot (Left & Right Ctrl)").tag("HID_VBAND_CTRL")
                            Text("Mode 2 — VBand Brackets ( [ / ] )").tag("HID_VBAND_BRACKET")
                            Text("Mode 2 — Vail Adapter (Raw Dual Paddle Ctrl)").tag("HID_VAIL_RAW")
                            Text("Mode 2 — Vail (Onboard Iambic → Left Ctrl)").tag("HID_VAIL_IAMBIC")
                            Text("Mode 2 — Single-Key Spacebar (MorseChat / Mobile)").tag("HID_SINGLE_SPACE")
                            Text("Mode 2 — Single-Key Period '.' (Web / Mobile)").tag("HID_SINGLE_PERIOD")
                            Text("Mode 2 — Single-Key Enter (Web / Mobile)").tag("HID_SINGLE_ENTER")
                            Text("Mode 3 — K3NG / Winkeyer2 Emulation (CWCom / N1MM)").tag("WINKEY")
                        }

                        Picker("Physical Paddle Keyer Mode", selection: Binding(
                            get: { vm.keyerHubPaddleMode },
                            set: { vm.keyerHubPaddleMode = $0; vm.applyKeyerHubHardwareConfig() }
                        )) {
                            Text("Straight Key").tag("STRAIGHT")
                            Text("Iambic Mode A").tag("IAMBIC_A")
                            Text("Iambic Mode B (Default)").tag("IAMBIC_B")
                            Text("Ultimatic").tag("ULTIMATIC")
                        }

                        Toggle("Reverse Paddle Polarity (Swap Dit / Dah)", isOn: Binding(
                            get: { vm.keyerHubPaddleSwap },
                            set: { vm.keyerHubPaddleSwap = $0; vm.applyKeyerHubHardwareConfig() }
                        ))

                        Toggle("Enable Local Hardware Piezo Sidetone Buzzer (GPIO9)", isOn: Binding(
                            get: { vm.keyerHubBuzzerEnabled },
                            set: { vm.keyerHubBuzzerEnabled = $0; vm.applyKeyerHubHardwareConfig() }
                        ))

                        HStack {
                            Button("Apply & Save to ESP32-S3 Flash") {
                                vm.applyKeyerHubHardwareConfig()
                            }
                            .buttonStyle(.borderedProminent)
                            .tint(Color(red: 0.98, green: 0.72, blue: 0.16))

                            if !vm.keyerHubConfigStatus.isEmpty {
                                Text(vm.keyerHubConfigStatus)
                                    .font(.system(size: 10, design: .monospaced))
                                    .foregroundColor(.secondary)
                                    .lineLimit(1)
                            }
                        }

                        Text("Settings persist in ESP32-S3 NVS flash so the Keyer Hub boots straight into VBand, Vail, MorseChat, or iOS/Android mobile mode even without KiloCW running. Physical button GPIO7 also cycles modes 1→2→3.")
                            .font(.system(size: 10))
                            .foregroundColor(.secondary)
                    }
                }
                .formStyle(.grouped)
                .tabItem { Label("Keyer", systemImage: "cable.connector.horizontal") }
                .tag(1)

                // Tab 2: Operator / Station Info & ADIF 3.1.4 Auto-Populate
                Form {
                    Section("Operator & Station Profile (Auto-Populates ADIF 3.1.4, PDF & TX Macros)") {
                        TextField("Call Sign (e.g. KD8UFZ)", text: Binding(
                            get: { vm.myCallsign },
                            set: { vm.myCallsign = $0.uppercased(); vm.saveSettings() }
                        ))
                        .font(.system(.body, design: .monospaced))

                        TextField("Operator Name (e.g. John Durham)", text: Binding(
                            get: { vm.myOperatorName },
                            set: { vm.myOperatorName = $0; vm.saveSettings() }
                        ))

                        TextField("Grid Square (4/6-char, e.g. EM79)", text: Binding(
                            get: { vm.myGridSquare },
                            set: { vm.myGridSquare = $0.uppercased(); vm.saveSettings() }
                        ))
                        .font(.system(.body, design: .monospaced))

                        TextField("QTH / City & State (e.g. Dayton, OH)", text: Binding(
                            get: { vm.myQth },
                            set: { vm.myQth = $0; vm.saveSettings() }
                        ))

                        TextField("Rig (e.g. YouKits HB-1B Mk3)", text: Binding(
                            get: { vm.myRig },
                            set: { vm.myRig = $0; vm.saveSettings() }
                        ))

                        TextField("Antenna (e.g. EFHW 40-10m)", text: Binding(
                            get: { vm.myAntenna },
                            set: { vm.myAntenna = $0; vm.saveSettings() }
                        ))

                        HStack(spacing: 12) {
                            TextField("Power (W)", text: Binding(
                                get: { vm.myTxPower },
                                set: {
                                    vm.myTxPower = CutNumberConverter.sanitizeNumeric($0, allowDecimal: true, maxLength: 6)
                                    vm.saveSettings()
                                }
                            ))
                            .font(.system(.body, design: .monospaced))

                            TextField("CQ Zone", text: Binding(
                                get: { vm.myCqZone },
                                set: {
                                    vm.myCqZone = CutNumberConverter.sanitizeNumeric($0, allowDecimal: false, maxLength: 2)
                                    vm.saveSettings()
                                }
                            ))
                            .font(.system(.body, design: .monospaced))

                            TextField("ITU Zone", text: Binding(
                                get: { vm.myItuZone },
                                set: {
                                    vm.myItuZone = CutNumberConverter.sanitizeNumeric($0, allowDecimal: false, maxLength: 2)
                                    vm.saveSettings()
                                }
                            ))
                            .font(.system(.body, design: .monospaced))
                        }

                        Picker("Time Zone Display", selection: Binding(
                            get: { vm.timezoneMode },
                            set: { vm.timezoneMode = $0; vm.saveSettings() }
                        )) {
                            Text("UTC (Zulu — Standard Amateur Radio)").tag("UTC")
                            Text("Local System Timezone").tag("LOCAL")
                        }
                    }

                    Section("ADIF 3.1.4 Logbook") {
                        TextField("Default .adi Log Path", text: $vm.logFilePath)
                            .font(.system(size: 11.5, design: .monospaced))
                            .onSubmit { vm.saveSettings() }

                        Text("Auto-populates <STATION_CALLSIGN>, <OPERATOR>, <MY_GRIDSQUARE>, <MY_RIG>, <TX_PWR>, <MY_CQ_ZONE>, <MY_ITU_ZONE>, and active RX/TX chat <NOTES> in every ADIF 3.1.4 record.")
                            .font(.system(size: 10))
                            .foregroundColor(.secondary)
                    }
                }
                .formStyle(.grouped)
                .tabItem { Label("Station", systemImage: "antenna.radiowaves.left.and.right") }
                .tag(2)

                // Tab 3: CW ProSigns Manager (BT, EE, AR, SK, KN, K, BK, CQ + Custom)
                VStack(spacing: 8) {
                    Text("Configure CW ProSigns for TX quick-insert chips, RX highlighting, and End-of-Turn multi-line chat bubble splitting.")
                        .font(.system(size: 10.5))
                        .foregroundColor(.secondary)
                        .frame(maxWidth: .infinity, alignment: .leading)
                        .padding(.horizontal, 12)
                        .padding(.top, 8)

                    List {
                        ForEach($vm.proSigns) { $ps in
                            HStack(spacing: 8) {
                                Toggle("", isOn: $ps.enabled)
                                    .labelsHidden()
                                    .toggleStyle(.checkbox)
                                    .onChange(of: ps.enabled) { _ in vm.saveSettings() }

                                TextField("Code", text: $ps.code)
                                    .font(.system(size: 11.5, weight: .bold, design: .monospaced))
                                    .frame(width: 48)
                                    .onChange(of: ps.code) { newVal in
                                        ps.code = newVal.uppercased()
                                        vm.saveSettings()
                                    }

                                TextField("Meaning / Label", text: $ps.meaning)
                                    .font(.system(size: 11))
                                    .onChange(of: ps.meaning) { _ in vm.saveSettings() }

                                TextField("Fmt", text: $ps.formattedToken)
                                    .font(.system(size: 10.5, design: .monospaced))
                                    .frame(width: 54)
                                    .onChange(of: ps.formattedToken) { _ in vm.saveSettings() }

                                Toggle("Turn End", isOn: $ps.isEndOfTurn)
                                    .toggleStyle(.checkbox)
                                    .font(.system(size: 10))
                                    .onChange(of: ps.isEndOfTurn) { _ in vm.saveSettings() }

                                Button(action: { vm.deleteProSign(id: ps.id) }) {
                                    Image(systemName: "trash")
                                        .font(.system(size: 10.5))
                                        .foregroundColor(.red.opacity(0.8))
                                }
                                .buttonStyle(.plain)
                                .help("Delete ProSign")
                            }
                        }
                    }
                    .listStyle(.inset)

                    // Add Custom ProSign row
                    HStack(spacing: 6) {
                        TextField("Code (e.g. CL)", text: $newProSignCode)
                            .font(.system(size: 11, design: .monospaced))
                            .frame(width: 82)
                        TextField("Meaning (e.g. Closing Station)", text: $newProSignMeaning)
                            .font(.system(size: 11))
                        TextField("Token", text: $newProSignToken)
                            .font(.system(size: 11, design: .monospaced))
                            .frame(width: 58)
                        Toggle("Turn End", isOn: $newProSignEndOfTurn)
                            .toggleStyle(.checkbox)
                            .font(.system(size: 10))
                        Button("Add") {
                            vm.addProSign(
                                code: newProSignCode,
                                meaning: newProSignMeaning,
                                formattedToken: newProSignToken,
                                isEndOfTurn: newProSignEndOfTurn
                            )
                            newProSignCode = ""
                            newProSignMeaning = ""
                            newProSignToken = ""
                            newProSignEndOfTurn = false
                        }
                        .controlSize(.small)
                        .disabled(newProSignCode.trimmingCharacters(in: .whitespaces).isEmpty)
                    }
                    .padding(.horizontal, 12)
                    .padding(.bottom, 10)
                }
                .tabItem { Label("ProSigns", systemImage: "character.textbox") }
                .tag(3)

                // Tab 4: OrdnanceOS Team Integration & Bug Reporting
                Form {
                    Section("OrdnanceOS Team Node (Scaffold)") {
                        Toggle("Sync with OrdnanceOS Team Node", isOn: $vm.ordnanceSyncEnabled)
                            .onChange(of: vm.ordnanceSyncEnabled) { _ in vm.saveSettings() }

                        TextField("Host / Endpoint URL", text: $vm.ordnanceEndpointUrl)
                            .font(.system(size: 11.5, design: .monospaced))
                            .disabled(!vm.ordnanceSyncEnabled)
                            .onChange(of: vm.ordnanceEndpointUrl) { _ in vm.saveSettings() }

                        TextField("Node / Operator Callsign ID", text: $vm.ordnanceNodeCallsign)
                            .font(.system(.body, design: .monospaced))
                            .disabled(!vm.ordnanceSyncEnabled)
                            .onChange(of: vm.ordnanceNodeCallsign) { _ in vm.saveSettings() }

                        TextField("Team / Mesh Channel", text: $vm.ordnanceTeamChannel)
                            .font(.system(.body, design: .monospaced))
                            .disabled(!vm.ordnanceSyncEnabled)
                            .onChange(of: vm.ordnanceTeamChannel) { _ in vm.saveSettings() }

                        HStack {
                            Button("Test Node Stub") {
                                vm.testOrdnanceSync()
                            }
                            .disabled(!vm.ordnanceSyncEnabled)

                            Spacer()

                            Text(vm.ordnanceSyncStatus)
                                .font(.system(size: 10.5, design: .monospaced))
                                .foregroundColor(vm.ordnanceSyncEnabled ? .cyan : .secondary)
                                .lineLimit(2)
                        }
                    }

                    Section("Bug Reports & Diagnostics") {
                        HStack(spacing: 10) {
                            Button("Report Issue on GitHub") {
                                vm.openErrorReportOnGitHub()
                            }
                            Button("Email Maintainer") {
                                vm.openErrorReportByEmail()
                            }
                            Spacer()
                            Text("kilo.kilo.delta8@gmail.com")
                                .font(.system(size: 10.5, design: .monospaced))
                                .foregroundColor(.secondary)
                        }
                    }
                }
                .formStyle(.grouped)
                .tabItem { Label("OrdnanceOS", systemImage: "network") }
                .tag(4)
            }
            .padding(8)
        }
        .frame(width: 610, height: 490)
        .background(Color(red: 0.045, green: 0.058, blue: 0.088))
        .preferredColorScheme(.dark)
    }
}
