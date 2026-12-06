//---------------------------------------------
// @file: platform/macos/Sources/SettingsView.swift
// @author: John Durham (KD8UFZ)
// @date: 2026-12-06
// @description: Modal SwiftUI Settings sheet (Cmd+,) providing four tabs for Audio & Waterfall, Keyer Hardware, Station & ADIF, and OrdnanceOS Team Sync.
// @license: SPDX-License-Identifier: GPL-3.0-or-later
//---------------------------------------------

import SwiftUI

/// @brief Minimal high-contrast modal Settings sheet (`Cmd+,`) with 4 focused configuration tabs:
///        1. Audio & Waterfall (default sidetone pitch, squelch sensitivity, waterfall color palette)
///        2. Keyer Hardware (detected profile, Presence Gate lockout, offline simulation, TX WPM & Farnsworth)
///        3. Station & ADIF (operator callsign, grid square, persistent `.adi` logbook path)
///        4. OrdnanceOS Team (mesh/node sync scaffold backed by C++20 `OrdnanceSyncClient`)
struct SettingsView: View {
    // MARK: - View State & Constants

    /// @brief Shared reactive ViewModel holding persisted station, audio, keyer, and sync configuration.
    @ObservedObject var vm: EngineViewModel
    /// @brief SwiftUI environment action used by the Done button to dismiss the sheet.
    @Environment(\.dismiss) private var dismiss
    /// @brief Index of the active settings tab (`0`..`3`).
    @State private var selectedTab: Int = 0

    /// @brief Standard CW sidetone pitch offsets (Hz) offered in the default offset picker.
    private let sidetonePresets: [Float] = [200, 300, 400, 500, 600, 650, 700, 750]

    // MARK: - View Body

    /// @brief Renders the sheet header (`Cmd+Return` to save & close) and the 4-tab grouped form layout.
    var body: some View {
        VStack(spacing: 0) {
            // Sheet Title Bar: brand header, version label, and Cmd+Return Done button.
            HStack {
                Text("KiloCW SETTINGS")
                    .font(.system(size: 13, weight: .bold, design: .monospaced))
                    .foregroundColor(Color(red: 1.0, green: 0.72, blue: 0.14))
                Text("v0.0.4-alpha")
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

            // 4-Tab Preferences Container
            TabView(selection: $selectedTab) {
                // Tab 0: Audio & Waterfall (default pitch snap, squelch threshold, shader colormap, input classification).
                Form {
                    Section("Receiver Audio & Pitch (200–1,200 Hz)") {
                        Picker("Default Sidetone Offset", selection: $vm.sidetonePresetHz) {
                            ForEach(sidetonePresets, id: \.self) { hz in
                                Text("\(Int(hz)) Hz").tag(hz)
                            }
                        }
                        .onChange(of: vm.sidetonePresetHz) { newHz in
                            vm.snapToSidetonePreset(newHz)
                            vm.saveSettings()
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

                    Section("Active Input Classification") {
                        LabeledContent("Detected Path", value: vm.activeAudioSourceClass.descriptionText)
                    }
                }
                .formStyle(.grouped)
                .tabItem { Label("Audio & Waterfall", systemImage: "waveform") }
                .tag(0)

                // Tab 1: Keyer Hardware (detected profile telemetry, presence gate, simulation toggle, TX/Farnsworth speed).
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
                            Text("TX Character Speed")
                            Slider(
                                value: Binding(
                                    get: { Double(vm.txWpm) },
                                    set: { vm.setTxWpm(Float($0)) }
                                ),
                                in: 5.0...45.0,
                                step: 1.0
                            )
                            Text("\(Int(vm.txWpm.rounded())) WPM")
                                .font(.system(size: 11, design: .monospaced))
                                .frame(width: 56, alignment: .trailing)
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
                }
                .formStyle(.grouped)
                .tabItem { Label("Keyer Hardware", systemImage: "cable.connector.horizontal") }
                .tag(1)

                // Tab 2: Station & ADIF (operator callsign/grid metadata and persistent ADIF 3.1.4 path).
                Form {
                    Section("Operator Station") {
                        TextField("My Callsign (e.g. KD8UFZ)", text: $vm.myCallsign)
                            .font(.system(.body, design: .monospaced))
                            .onChange(of: vm.myCallsign) { _ in vm.saveSettings() }

                        TextField("Grid Square (e.g. EN80)", text: $vm.myGridSquare)
                            .font(.system(.body, design: .monospaced))
                            .onChange(of: vm.myGridSquare) { _ in vm.saveSettings() }
                    }

                    Section("ADIF 3.1.4 Logbook") {
                        TextField("Default .adi Log Path", text: $vm.logFilePath)
                            .font(.system(size: 11.5, design: .monospaced))
                            .onSubmit { vm.saveSettings() }

                        Text("Committed QSOs automatically embed their active session RX/TX chat transcript into the ADIF 3.1.4 <NOTES> tag. Raw session chat stays RAM-only and is wiped on exit.")
                            .font(.system(size: 10.5))
                            .foregroundColor(.secondary)
                    }
                }
                .formStyle(.grouped)
                .tabItem { Label("Station & ADIF", systemImage: "antenna.radiowaves.left.and.right") }
                .tag(2)

                // Tab 3: OrdnanceOS Team Integration (endpoint/node/channel fields + live stub connectivity test).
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

                    Section("Architecture Hook") {
                        Text("Backed by core/net/OrdnanceSyncClient (C++20) — ready to bind to OrdnanceOS mesh / TAK / shared field logbook transport once finalized.")
                            .font(.system(size: 10.5))
                            .foregroundColor(.secondary)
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
                .tag(3)
            }
            .padding(8)
        }
        .frame(width: 540, height: 420)
        .background(Color(red: 0.045, green: 0.058, blue: 0.088))
        .preferredColorScheme(.dark)
    }
}
