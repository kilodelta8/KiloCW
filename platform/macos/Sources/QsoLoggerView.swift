// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 John Durham (KD8UFZ)

import SwiftUI

/// Dedicated 3rd Pane: Rapid Keyboard-Only QSO ADIF 3.1.4 Logger.
struct QsoLoggerView: View {
    @ObservedObject var vm: EngineViewModel

    private enum Field: Hashable {
        case freq
        case callsign
        case rstRcvd
        case rstSent
        case notes
    }

    @FocusState private var focusedField: Field?
    @State private var showRecentQsos: Bool = true

    private var formattedUtcDate: String {
        guard vm.utcDate.count == 8 else { return vm.utcDate }
        let y = vm.utcDate.prefix(4)
        let m = vm.utcDate.dropFirst(4).prefix(2)
        let d = vm.utcDate.dropFirst(6).prefix(2)
        return "\(y)-\(m)-\(d)"
    }

    private func formatUtcTime(_ hhmmss: String) -> String {
        guard hhmmss.count == 6 else { return hhmmss }
        let h = hhmmss.prefix(2)
        let m = hhmmss.dropFirst(2).prefix(2)
        let s = hhmmss.dropFirst(4).prefix(2)
        return "\(h):\(m):\(s)"
    }

    var body: some View {
        VStack(spacing: 0) {
            // Header: QSO Logger Title + Live QSO Counter + Export ADIF Button
            HStack(spacing: 6) {
                Text("QSO LOG")
                    .font(.system(size: 11, weight: .bold, design: .monospaced))
                    .foregroundColor(.white)

                Text("\(vm.qsoCount)")
                    .font(.system(size: 10.5, weight: .bold, design: .monospaced))
                    .foregroundColor(.black)
                    .padding(.horizontal, 6)
                    .padding(.vertical, 1)
                    .background(Color.cyan)
                    .cornerRadius(3)

                Spacer()

                Button(action: { vm.exportAdifPanel() }) {
                    HStack(spacing: 4) {
                        Image(systemName: "square.and.arrow.up")
                            .font(.system(size: 10, weight: .semibold))
                        Text("Export ADIF")
                            .font(.system(size: 10.5, weight: .semibold, design: .monospaced))
                    }
                    .foregroundColor(Color(red: 1.0, green: 0.72, blue: 0.14))
                    .padding(.horizontal, 7)
                    .padding(.vertical, 3)
                    .background(Color.white.opacity(0.08))
                    .cornerRadius(4)
                }
                .buttonStyle(.plain)
                .help("Export full ADIF 3.1.4 logbook (.adi)")
            }
            .padding(.horizontal, 10)
            .padding(.vertical, 7)
            .background(Color(red: 0.08, green: 0.105, blue: 0.15))

            Divider().background(Color.white.opacity(0.08))

            // Live UTC Date & Time ON / OFF Telemetry Strip
            VStack(spacing: 4) {
                HStack {
                    Text(formattedUtcDate)
                        .font(.system(size: 11, weight: .semibold, design: .monospaced))
                        .foregroundColor(Color(white: 0.7))
                    Spacer()
                    Text("\(formatUtcTime(vm.utcTime)) UTC")
                        .font(.system(size: 12, weight: .bold, design: .monospaced))
                        .foregroundColor(Color(red: 0.22, green: 0.90, blue: 0.55))
                }
                HStack {
                    Text("ON: \(vm.qsoTimeOn.isEmpty ? formatUtcTime(vm.utcTime) : formatUtcTime(vm.qsoTimeOn))Z")
                        .font(.system(size: 10, design: .monospaced))
                        .foregroundColor(Color(white: 0.55))
                    Spacer()
                    Text("OFF: \(formatUtcTime(vm.utcTime))Z")
                        .font(.system(size: 10, design: .monospaced))
                        .foregroundColor(Color(white: 0.55))
                }
            }
            .padding(.horizontal, 10)
            .padding(.vertical, 7)
            .background(Color(red: 0.055, green: 0.072, blue: 0.105))

            Divider().background(Color.white.opacity(0.08))

            // Rapid Entry Form
            VStack(alignment: .leading, spacing: 9) {
                // Sticky Frequency (MHz) -> Auto Band + CW Mode
                HStack(spacing: 6) {
                    VStack(alignment: .leading, spacing: 3) {
                        Text("FREQ (MHz)")
                            .font(.system(size: 9.5, weight: .semibold, design: .monospaced))
                            .foregroundColor(Color(white: 0.52))
                        TextField("7.030", text: $vm.stickyFreqMhz)
                            .textFieldStyle(.plain)
                            .font(.system(size: 13.5, weight: .bold, design: .monospaced))
                            .foregroundColor(Color.cyan)
                            .padding(.horizontal, 8)
                            .padding(.vertical, 5)
                            .background(Color.black.opacity(0.55))
                            .overlay(
                                RoundedRectangle(cornerRadius: 4)
                                    .stroke(focusedField == .freq ? Color.cyan : Color.white.opacity(0.14), lineWidth: 1)
                            )
                            .cornerRadius(4)
                            .focused($focusedField, equals: .freq)
                            .onSubmit { focusedField = .callsign }
                    }

                    VStack(alignment: .leading, spacing: 3) {
                        Text("BAND")
                            .font(.system(size: 9.5, weight: .semibold, design: .monospaced))
                            .foregroundColor(Color(white: 0.52))
                        Text(vm.derivedBand.isEmpty ? "—" : vm.derivedBand)
                            .font(.system(size: 13, weight: .bold, design: .monospaced))
                            .foregroundColor(Color(red: 1.0, green: 0.72, blue: 0.14))
                            .frame(width: 52, height: 27)
                            .background(Color.white.opacity(0.06))
                            .cornerRadius(4)
                    }

                    VStack(alignment: .leading, spacing: 3) {
                        Text("MODE")
                            .font(.system(size: 9.5, weight: .semibold, design: .monospaced))
                            .foregroundColor(Color(white: 0.52))
                        Text("CW")
                            .font(.system(size: 13, weight: .bold, design: .monospaced))
                            .foregroundColor(.green)
                            .frame(width: 42, height: 27)
                            .background(Color.white.opacity(0.06))
                            .cornerRadius(4)
                    }
                }

                // Tab 1: Callsign
                VStack(alignment: .leading, spacing: 3) {
                    Text("CALLSIGN")
                        .font(.system(size: 9.5, weight: .semibold, design: .monospaced))
                        .foregroundColor(Color(white: 0.58))
                    TextField("KD8UFZ", text: Binding(
                        get: { vm.callsignInput },
                        set: { vm.onCallsignEdited($0) }
                    ))
                    .textFieldStyle(.plain)
                    .font(.system(size: 18, weight: .bold, design: .monospaced))
                    .foregroundColor(Color(red: 1.0, green: 0.80, blue: 0.25))
                    .padding(.horizontal, 9)
                    .padding(.vertical, 6)
                    .background(Color.black.opacity(0.65))
                    .overlay(
                        RoundedRectangle(cornerRadius: 4)
                            .stroke(focusedField == .callsign ? Color(red: 1.0, green: 0.72, blue: 0.14) : Color.white.opacity(0.16), lineWidth: 1.2)
                    )
                    .cornerRadius(4)
                    .focused($focusedField, equals: .callsign)
                    .onSubmit { focusedField = .rstRcvd }
                }

                // Tab 2 & 3: RST Rcvd -> RST Sent
                HStack(spacing: 8) {
                    VStack(alignment: .leading, spacing: 3) {
                        Text("RST RCVD")
                            .font(.system(size: 9.5, weight: .semibold, design: .monospaced))
                            .foregroundColor(Color(white: 0.55))
                        TextField("599", text: $vm.rstRcvdInput)
                            .textFieldStyle(.plain)
                            .font(.system(size: 14, weight: .bold, design: .monospaced))
                            .foregroundColor(.white)
                            .padding(.horizontal, 8)
                            .padding(.vertical, 5)
                            .background(Color.black.opacity(0.6))
                            .overlay(
                                RoundedRectangle(cornerRadius: 4)
                                    .stroke(focusedField == .rstRcvd ? Color.cyan : Color.white.opacity(0.14), lineWidth: 1)
                            )
                            .cornerRadius(4)
                            .focused($focusedField, equals: .rstRcvd)
                            .onSubmit { focusedField = .rstSent }
                    }

                    VStack(alignment: .leading, spacing: 3) {
                        Text("RST SENT")
                            .font(.system(size: 9.5, weight: .semibold, design: .monospaced))
                            .foregroundColor(Color(white: 0.55))
                        TextField("599", text: $vm.rstSentInput)
                            .textFieldStyle(.plain)
                            .font(.system(size: 14, weight: .bold, design: .monospaced))
                            .foregroundColor(.white)
                            .padding(.horizontal, 8)
                            .padding(.vertical, 5)
                            .background(Color.black.opacity(0.6))
                            .overlay(
                                RoundedRectangle(cornerRadius: 4)
                                    .stroke(focusedField == .rstSent ? Color.cyan : Color.white.opacity(0.14), lineWidth: 1)
                            )
                            .cornerRadius(4)
                            .focused($focusedField, equals: .rstSent)
                            .onSubmit { focusedField = .notes }
                    }
                }

                // Tab 4: Name / QTH / Notes (Enter commits QSO!)
                VStack(alignment: .leading, spacing: 3) {
                    Text("NAME / QTH / NOTES")
                        .font(.system(size: 9.5, weight: .semibold, design: .monospaced))
                        .foregroundColor(Color(white: 0.55))
                    TextField("Name, QTH, rig, POTA… (Enter to log)", text: $vm.notesInput)
                        .textFieldStyle(.plain)
                        .font(.system(size: 12.5, weight: .medium, design: .monospaced))
                        .foregroundColor(.white)
                        .padding(.horizontal, 8)
                        .padding(.vertical, 6)
                        .background(Color.black.opacity(0.6))
                        .overlay(
                            RoundedRectangle(cornerRadius: 4)
                                .stroke(focusedField == .notes ? Color.green : Color.white.opacity(0.14), lineWidth: 1)
                        )
                        .cornerRadius(4)
                        .focused($focusedField, equals: .notes)
                        .onSubmit { vm.commitQso() }
                }

                // Single High-Visibility Log QSO Button
                Button(action: { vm.commitQso() }) {
                    HStack {
                        Image(systemName: "checkmark.circle.fill")
                            .font(.system(size: 12))
                        Text("Log QSO")
                            .font(.system(size: 12.5, weight: .bold, design: .monospaced))
                    }
                    .foregroundColor(.black)
                    .frame(maxWidth: .infinity)
                    .padding(.vertical, 7)
                    .background(vm.callsignInput.trimmingCharacters(in: .whitespaces).isEmpty
                                ? Color(white: 0.35)
                                : Color(red: 0.22, green: 0.85, blue: 0.45))
                    .cornerRadius(5)
                }
                .buttonStyle(.plain)
                .disabled(vm.callsignInput.trimmingCharacters(in: .whitespaces).isEmpty)

                if !vm.logToastMessage.isEmpty {
                    Text(vm.logToastMessage)
                        .font(.system(size: 10, weight: .semibold, design: .monospaced))
                        .foregroundColor(Color(red: 0.22, green: 0.90, blue: 0.55))
                        .lineLimit(1)
                }
            }
            .padding(10)
            .background(Color(red: 0.055, green: 0.072, blue: 0.105))

            Divider().background(Color.white.opacity(0.08))

            // Collapsible Recent QSOs List
            VStack(spacing: 0) {
                Button(action: { showRecentQsos.toggle() }) {
                    HStack {
                        Image(systemName: showRecentQsos ? "chevron.down" : "chevron.right")
                            .font(.system(size: 9, weight: .bold))
                        Text("RECENT QSOs (\(vm.recentQsos.count))")
                            .font(.system(size: 10, weight: .bold, design: .monospaced))
                        Spacer()
                        Text("ADIF 3.1.4")
                            .font(.system(size: 9, design: .monospaced))
                            .foregroundColor(Color(white: 0.45))
                    }
                    .foregroundColor(Color(white: 0.7))
                    .padding(.horizontal, 10)
                    .padding(.vertical, 6)
                    .background(Color(red: 0.07, green: 0.09, blue: 0.13))
                }
                .buttonStyle(.plain)

                if showRecentQsos {
                    ScrollView {
                        LazyVStack(alignment: .leading, spacing: 4) {
                            if vm.recentQsos.isEmpty {
                                Text("No QSOs logged yet.\nAuto-saves to ~/Documents/KiloCW/kilocw_log.adi")
                                    .font(.system(size: 10.5, design: .monospaced))
                                    .foregroundColor(Color(white: 0.42))
                                    .padding(10)
                            } else {
                                ForEach(vm.recentQsos) { qso in
                                    VStack(alignment: .leading, spacing: 2) {
                                        HStack(spacing: 5) {
                                            Text(qso.callsign)
                                                .font(.system(size: 12, weight: .bold, design: .monospaced))
                                                .foregroundColor(Color(red: 1.0, green: 0.80, blue: 0.25))
                                            Spacer()
                                            Text("\(qso.band.isEmpty ? qso.freqMhz : qso.band) \(qso.mode)")
                                                .font(.system(size: 10, weight: .semibold, design: .monospaced))
                                                .foregroundColor(.cyan)
                                            Text("\(qso.timeOn.prefix(4))Z")
                                                .font(.system(size: 10, design: .monospaced))
                                                .foregroundColor(Color(white: 0.5))
                                        }
                                        HStack(spacing: 6) {
                                            Text("S:\(qso.rstSent) R:\(qso.rstRcvd)")
                                                .font(.system(size: 9.5, design: .monospaced))
                                                .foregroundColor(Color(white: 0.6))
                                            if !qso.comment.isEmpty {
                                                Text(qso.comment)
                                                    .font(.system(size: 9.5, design: .monospaced))
                                                    .foregroundColor(Color(white: 0.5))
                                                    .lineLimit(1)
                                            }
                                        }
                                    }
                                    .padding(.horizontal, 8)
                                    .padding(.vertical, 5)
                                    .background(Color.white.opacity(0.04))
                                    .cornerRadius(4)
                                }
                            }
                        }
                        .padding(8)
                    }
                    .background(Color(red: 0.04, green: 0.052, blue: 0.078))
                }
            }
            .frame(maxHeight: .infinity)
        }
        .overlay(
            RoundedRectangle(cornerRadius: 6)
                .stroke(Color.white.opacity(0.10), lineWidth: 1)
        )
        .clipShape(RoundedRectangle(cornerRadius: 6))
        .onChange(of: vm.qsoFocusCallsignTrigger) { _ in
            DispatchQueue.main.asyncAfter(deadline: .now() + 0.03) {
                focusedField = .callsign
            }
        }
    }
}
