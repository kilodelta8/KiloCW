// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 John Durham (KD8UFZ)

import SwiftUI

/// Slim top audio & hardware control bar designed for dim shack / portable CW operations.
struct AudioBarView: View {
    @ObservedObject var vm: EngineViewModel
    @State private var showKeyerPopover = false

    private let sidetonePresets: [Float] = [600, 650, 700, 750]

    var body: some View {
        HStack(spacing: 10) {
            // Brand mark
            HStack(spacing: 5) {
                Circle()
                    .fill(vm.isTxKeyDown ? Color.red : (vm.isRxKeyDown ? Color.green : Color(red: 1.0, green: 0.72, blue: 0.14)))
                    .frame(width: 8, height: 8)
                Text("KiloCW")
                    .font(.system(size: 13, weight: .bold, design: .monospaced))
                    .foregroundColor(.white)
            }
            .padding(.trailing, 2)

            Divider().frame(height: 18)

            // Native CoreAudio input device dropdown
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
            .frame(maxWidth: 195)
            .controlSize(.small)

            // Start / Stop audio capture
            Button(action: { vm.toggleAudioInput() }) {
                HStack(spacing: 4) {
                    Image(systemName: vm.isAudioRunning ? "stop.fill" : "waveform")
                        .font(.system(size: 10, weight: .bold))
                    Text(vm.isAudioRunning ? "Stop" : "Start")
                        .font(.system(size: 11, weight: .semibold, design: .monospaced))
                }
                .foregroundColor(vm.isAudioRunning ? .black : .white)
                .padding(.horizontal, 9)
                .padding(.vertical, 4)
                .background(vm.isAudioRunning ? Color(red: 0.22, green: 0.85, blue: 0.45) : Color.white.opacity(0.12))
                .cornerRadius(4)
            }
            .buttonStyle(.plain)

            // Real-time Peak / RMS Level Meter + CLIP LED
            AudioLevelMeterView(rmsDb: vm.rmsDb, peakDb: vm.peakDb, clipping: vm.isClipping)
                .frame(width: 112, height: 18)

            // Subtle built-in Test Signal toggle
            Button(action: { vm.toggleTestSignal() }) {
                HStack(spacing: 4) {
                    Circle()
                        .fill(vm.isTestSignalOn ? Color(red: 0.15, green: 0.85, blue: 0.95) : Color(white: 0.4))
                        .frame(width: 6, height: 6)
                    Text("Test Signal")
                        .font(.system(size: 10.5, weight: .medium, design: .monospaced))
                }
                .foregroundColor(vm.isTestSignalOn ? Color(red: 0.65, green: 0.95, blue: 1.0) : Color(white: 0.68))
                .padding(.horizontal, 7)
                .padding(.vertical, 4)
                .background(vm.isTestSignalOn ? Color(red: 0.08, green: 0.25, blue: 0.34) : Color.white.opacity(0.06))
                .overlay(
                    RoundedRectangle(cornerRadius: 4)
                        .stroke(vm.isTestSignalOn ? Color.cyan.opacity(0.6) : Color.white.opacity(0.08), lineWidth: 1)
                )
                .cornerRadius(4)
            }
            .buttonStyle(.plain)
            .help("Feed simulated 700 Hz CW signal (CQ CQ DE KD8UFZ K) + band noise into DSP")

            Divider().frame(height: 18)

            // Sidetone Offset / One-Click Snap Selector (600, 650, 700, 750 Hz)
            HStack(spacing: 4) {
                Text("PITCH")
                    .font(.system(size: 9.5, weight: .semibold, design: .monospaced))
                    .foregroundColor(Color(white: 0.52))

                Picker("", selection: $vm.sidetonePresetHz) {
                    ForEach(sidetonePresets, id: \.self) { hz in
                        Text("\(Int(hz)) Hz").tag(hz)
                    }
                }
                .labelsHidden()
                .frame(width: 78)
                .controlSize(.small)

                Button(action: { vm.snapToSidetonePreset() }) {
                    Text("Snap")
                        .font(.system(size: 10.5, weight: .bold, design: .monospaced))
                        .foregroundColor(.black)
                        .padding(.horizontal, 7)
                        .padding(.vertical, 4)
                        .background(Color(red: 1.0, green: 0.72, blue: 0.14))
                        .cornerRadius(4)
                }
                .buttonStyle(.plain)
                .help("Snap waterfall reticle & bandpass filter directly to transceiver sidetone pitch")
            }

            Spacer(minLength: 4)

            // Hardware Keyer Popover Button (Built-in Sidetone + External USB Serial)
            Button(action: {
                vm.refreshSerialPorts()
                showKeyerPopover.toggle()
            }) {
                HStack(spacing: 4) {
                    Image(systemName: vm.isSerialKeyerConnected ? "cable.connector.horizontal" : "speaker.wave.2.fill")
                        .font(.system(size: 10))
                    Text(vm.isSerialKeyerConnected ? "USB Keyer" : "Sidetone")
                        .font(.system(size: 10.5, weight: .medium, design: .monospaced))
                }
                .foregroundColor(vm.isSerialKeyerConnected ? Color.green : Color(white: 0.8))
                .padding(.horizontal, 8)
                .padding(.vertical, 4)
                .background(Color.white.opacity(0.08))
                .cornerRadius(4)
            }
            .buttonStyle(.plain)
            .popover(isPresented: $showKeyerPopover, arrowEdge: .bottom) {
                KeyerSettingsPopover(vm: vm)
            }

            // TX Compose Split Toggle (Cmd+I / Ctrl+I)
            Button(action: { vm.toggleTxPane() }) {
                HStack(spacing: 4) {
                    Text("TX")
                        .font(.system(size: 11, weight: .bold, design: .monospaced))
                    Text("⌘I")
                        .font(.system(size: 9.5, weight: .medium, design: .monospaced))
                        .foregroundColor(vm.isTxPaneOpen ? .black.opacity(0.7) : Color(white: 0.6))
                }
                .foregroundColor(vm.isTxPaneOpen ? .black : Color(red: 1.0, green: 0.72, blue: 0.14))
                .padding(.horizontal, 9)
                .padding(.vertical, 4)
                .background(vm.isTxPaneOpen ? Color(red: 1.0, green: 0.72, blue: 0.14) : Color.white.opacity(0.08))
                .cornerRadius(4)
            }
            .buttonStyle(.plain)
            .help("Toggle TX Compose & FIFO Queue pane (Cmd+I / Ctrl+I)")
        }
        .padding(.horizontal, 12)
        .padding(.vertical, 7)
        .background(Color(red: 0.065, green: 0.085, blue: 0.12))
        .overlay(
            Rectangle()
                .frame(height: 1)
                .foregroundColor(Color.white.opacity(0.08)),
            alignment: .bottom
        )
    }
}

private struct AudioLevelMeterView: View {
    let rmsDb: Float
    let peakDb: Float
    let clipping: Bool

    private func dbToNorm(_ db: Float) -> CGFloat {
        // Map [-60 dBFS, 0 dBFS] -> [0, 1]
        let clamped = min(max(db, -60.0), 0.0)
        return CGFloat((clamped + 60.0) / 60.0)
    }

    var body: some View {
        HStack(spacing: 5) {
            GeometryReader { geo in
                let w = geo.size.width
                let rmsW = w * dbToNorm(rmsDb)
                let peakX = w * dbToNorm(peakDb)

                ZStack(alignment: .leading) {
                    RoundedRectangle(cornerRadius: 3)
                        .fill(Color.black.opacity(0.65))

                    // RMS bar gradient
                    RoundedRectangle(cornerRadius: 2)
                        .fill(
                            LinearGradient(
                                colors: [Color.green, Color.yellow, Color.orange],
                                startPoint: .leading,
                                endPoint: .trailing
                            )
                        )
                        .frame(width: max(0, rmsW))

                    // Peak hold marker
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

            Text("CLIP")
                .font(.system(size: 8.5, weight: .bold, design: .monospaced))
                .foregroundColor(clipping ? .white : Color(white: 0.35))
                .padding(.horizontal, 4)
                .padding(.vertical, 2)
                .background(clipping ? Color.red : Color.white.opacity(0.05))
                .cornerRadius(3)
        }
    }
}

private struct KeyerSettingsPopover: View {
    @ObservedObject var vm: EngineViewModel

    var body: some View {
        VStack(alignment: .leading, spacing: 10) {
            Text("KEYER HARDWARE ABSTRACTION")
                .font(.system(size: 11, weight: .bold, design: .monospaced))
                .foregroundColor(Color(red: 1.0, green: 0.72, blue: 0.14))

            // Built-in Audio Sidetone
            VStack(alignment: .leading, spacing: 4) {
                HStack {
                    Text("Built-in Audio Sidetone")
                        .font(.system(size: 12, weight: .semibold))
                    Spacer()
                    Text("ACTIVE")
                        .font(.system(size: 9.5, weight: .bold, design: .monospaced))
                        .foregroundColor(.green)
                }
                HStack {
                    Text("Level")
                        .font(.system(size: 11, design: .monospaced))
                        .foregroundColor(.secondary)
                    Slider(
                        value: Binding(
                            get: { Double(vm.sidetoneVolume) },
                            set: { vm.setSidetoneVolume(Float($0)) }
                        ),
                        in: 0.0...0.8
                    )
                    Text("\(Int(vm.sidetoneVolume * 100))%")
                        .font(.system(size: 10.5, design: .monospaced))
                        .frame(width: 34, alignment: .trailing)
                }
            }

            Divider()

            // External USB Serial Straight-Key Controller (ESP32-S3 / RP2040 / YouKits HB-1B Mk3)
            VStack(alignment: .leading, spacing: 6) {
                HStack {
                    Text("External USB Straight-Key")
                        .font(.system(size: 12, weight: .semibold))
                    Spacer()
                    Button(action: { vm.refreshSerialPorts() }) {
                        Image(systemName: "arrow.clockwise")
                            .font(.system(size: 11))
                    }
                    .buttonStyle(.plain)
                    .help("Rescan /dev/cu.* serial ports")
                }

                Picker("Port", selection: $vm.selectedSerialPort) {
                    if vm.serialPorts.isEmpty {
                        Text("No /dev/cu.* ports found").tag("")
                    } else {
                        ForEach(vm.serialPorts) { p in
                            Text(p.name).tag(p.path)
                        }
                    }
                }
                .controlSize(.small)

                Picker("Mode", selection: $vm.serialBackend) {
                    ForEach(SerialBackendOption.allCases) { opt in
                        Text(opt.label).tag(opt)
                    }
                }
                .controlSize(.small)

                HStack {
                    Button(vm.isSerialKeyerConnected ? "Disconnect" : "Connect (115200)") {
                        vm.toggleSerialKeyer()
                    }
                    .controlSize(.small)
                    .disabled(!vm.isSerialKeyerConnected && vm.selectedSerialPort.isEmpty)

                    Spacer()
                    if !vm.serialStatusMessage.isEmpty {
                        Text(vm.serialStatusMessage)
                            .font(.system(size: 10, design: .monospaced))
                            .foregroundColor(vm.isSerialKeyerConnected ? .green : .orange)
                            .lineLimit(1)
                    }
                }
            }
        }
        .padding(14)
        .frame(width: 310)
    }
}
