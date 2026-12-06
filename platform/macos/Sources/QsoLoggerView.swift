// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 John Durham (KD8UFZ)

import SwiftUI

/// Collapsible 3rd Pane: Rapid Keyboard-Only QSL / ADIF 3.1.4 Logger
/// with UTC Date & Contest Grouping (`<CONTEST_ID>`) and 3-scope Filtered ADIF Export
/// (All QSOs, By Contest, or By Date Range).
struct QsoLoggerView: View {
    @ObservedObject var vm: EngineViewModel

    private enum Field: Hashable {
        case freq
        case contest
        case callsign
        case rstRcvd
        case rstSent
        case notes
    }

    @FocusState private var focusedField: Field?
    @State private var showExportPopover: Bool = false
    @State private var collapsedGroups = Set<String>()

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

    private struct QsoGroup: Identifiable {
        let key: String
        let title: String
        let records: [QsoRecordModel]
        var id: String { key }
    }

    /// Groups QSOs by UTC Date (newest first) or by Contest ID (`<CONTEST_ID>`).
    private var groupedQsos: [QsoGroup] {
        switch vm.logGroupMode {
        case .date:
            var dict: [String: [QsoRecordModel]] = [:]
            for rec in vm.recentQsos {
                let k = rec.qsoDate.isEmpty ? "00000000" : rec.qsoDate
                dict[k, default: []].append(rec)
            }
            return dict.keys.sorted(by: >).map { key in
                let recs = dict[key] ?? []
                let title = recs.first?.formattedDateHeader ?? key
                return QsoGroup(key: "date:\(key)", title: title, records: recs)
            }

        case .contest:
            var dict: [String: [QsoRecordModel]] = [:]
            for rec in vm.recentQsos {
                let c = rec.contestId.trimmingCharacters(in: .whitespacesAndNewlines).uppercased()
                let k = c.isEmpty ? "GENERAL / NO CONTEST" : c
                dict[k, default: []].append(rec)
            }
            return dict.keys.sorted { a, b in
                if a == "GENERAL / NO CONTEST" { return false }
                if b == "GENERAL / NO CONTEST" { return true }
                return a < b
            }.map { key in
                QsoGroup(key: "contest:\(key)", title: key, records: dict[key] ?? [])
            }
        }
    }

    var body: some View {
        VStack(spacing: 0) {
            // Header: QSL Log Title + Live QSO Counter + Filtered Export ADIF Popover
            HStack(spacing: 6) {
                Text("QSL LOG")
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

                Button(action: { showExportPopover.toggle() }) {
                    HStack(spacing: 4) {
                        Image(systemName: "square.and.arrow.up")
                            .font(.system(size: 10, weight: .semibold))
                        Text("Export ADIF")
                            .font(.system(size: 10, weight: .semibold, design: .monospaced))
                    }
                    .foregroundColor(Color(red: 1.0, green: 0.72, blue: 0.14))
                    .padding(.horizontal, 7)
                    .padding(.vertical, 3)
                    .background(Color.white.opacity(0.08))
                    .cornerRadius(4)
                }
                .buttonStyle(.plain)
                .popover(isPresented: $showExportPopover, arrowEdge: .bottom) {
                    FilteredAdifExportPopover(vm: vm, isPresented: $showExportPopover)
                }
                .help("Export ADIF 3.1.4 (All QSOs, by Contest, or by Date Range)")
            }
            .padding(.horizontal, 10)
            .padding(.vertical, 7)
            .background(Color(red: 0.08, green: 0.105, blue: 0.15))

            Divider().background(Color.white.opacity(0.08))

            // Live UTC Date & Time ON / OFF Telemetry Strip
            VStack(spacing: 3) {
                HStack {
                    Text(formattedUtcDate)
                        .font(.system(size: 11, weight: .semibold, design: .monospaced))
                        .foregroundColor(Color(white: 0.7))
                    Spacer()
                    Text("\(formatUtcTime(vm.utcTime)) UTC")
                        .font(.system(size: 11.5, weight: .bold, design: .monospaced))
                        .foregroundColor(Color(red: 0.22, green: 0.90, blue: 0.55))
                }
                HStack {
                    Text("ON: \(vm.qsoTimeOn.isEmpty ? formatUtcTime(vm.utcTime) : formatUtcTime(vm.qsoTimeOn))Z")
                        .font(.system(size: 9.5, design: .monospaced))
                        .foregroundColor(Color(white: 0.55))
                    Spacer()
                    Text("OFF: \(formatUtcTime(vm.utcTime))Z")
                        .font(.system(size: 9.5, design: .monospaced))
                        .foregroundColor(Color(white: 0.55))
                }
            }
            .padding(.horizontal, 10)
            .padding(.vertical, 6)
            .background(Color(red: 0.055, green: 0.072, blue: 0.105))

            Divider().background(Color.white.opacity(0.08))

            // Rapid Entry Form
            VStack(alignment: .leading, spacing: 8) {
                // Sticky Frequency (MHz) -> Auto Band + CW Mode
                HStack(spacing: 6) {
                    VStack(alignment: .leading, spacing: 2) {
                        Text("FREQ (MHz)")
                            .font(.system(size: 9, weight: .semibold, design: .monospaced))
                            .foregroundColor(Color(white: 0.52))
                        TextField("7.030", text: $vm.stickyFreqMhz)
                            .textFieldStyle(.plain)
                            .font(.system(size: 13, weight: .bold, design: .monospaced))
                            .foregroundColor(Color.cyan)
                            .padding(.horizontal, 7)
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

                    VStack(alignment: .leading, spacing: 2) {
                        Text("BAND")
                            .font(.system(size: 9, weight: .semibold, design: .monospaced))
                            .foregroundColor(Color(white: 0.52))
                        Text(vm.derivedBand.isEmpty ? "—" : vm.derivedBand)
                            .font(.system(size: 12.5, weight: .bold, design: .monospaced))
                            .foregroundColor(Color(red: 1.0, green: 0.72, blue: 0.14))
                            .frame(width: 48, height: 26)
                            .background(Color.white.opacity(0.06))
                            .cornerRadius(4)
                    }

                    VStack(alignment: .leading, spacing: 2) {
                        Text("MODE")
                            .font(.system(size: 9, weight: .semibold, design: .monospaced))
                            .foregroundColor(Color(white: 0.52))
                        Text("CW")
                            .font(.system(size: 12.5, weight: .bold, design: .monospaced))
                            .foregroundColor(.green)
                            .frame(width: 38, height: 26)
                            .background(Color.white.opacity(0.06))
                            .cornerRadius(4)
                    }
                }

                // Sticky Optional Contest ID (e.g. POTA, SOTA, CWT, ARRL-DX, FIELD-DAY)
                HStack(spacing: 6) {
                    VStack(alignment: .leading, spacing: 2) {
                        Text("CONTEST ID (OPTIONAL • STICKY)")
                            .font(.system(size: 8.5, weight: .semibold, design: .monospaced))
                            .foregroundColor(Color(white: 0.50))
                        TextField("POTA / SOTA / CWT / FIELD-DAY", text: Binding(
                            get: { vm.stickyContestId },
                            set: { vm.stickyContestId = $0.uppercased() }
                        ))
                        .textFieldStyle(.plain)
                        .font(.system(size: 11.5, weight: .semibold, design: .monospaced))
                        .foregroundColor(Color(red: 0.65, green: 0.90, blue: 1.0))
                        .padding(.horizontal, 7)
                        .padding(.vertical, 4)
                        .background(Color.black.opacity(0.5))
                        .overlay(
                            RoundedRectangle(cornerRadius: 4)
                                .stroke(focusedField == .contest ? Color.cyan : Color.white.opacity(0.12), lineWidth: 1)
                        )
                        .cornerRadius(4)
                        .focused($focusedField, equals: .contest)
                        .onSubmit { focusedField = .callsign }
                    }
                }

                // Tab 1: Callsign
                VStack(alignment: .leading, spacing: 2) {
                    Text("CALLSIGN")
                        .font(.system(size: 9, weight: .semibold, design: .monospaced))
                        .foregroundColor(Color(white: 0.58))
                    TextField("KD8UFZ", text: Binding(
                        get: { vm.callsignInput },
                        set: { vm.onCallsignEdited($0) }
                    ))
                    .textFieldStyle(.plain)
                    .font(.system(size: 17, weight: .bold, design: .monospaced))
                    .foregroundColor(Color(red: 1.0, green: 0.80, blue: 0.25))
                    .padding(.horizontal, 8)
                    .padding(.vertical, 5)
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
                    VStack(alignment: .leading, spacing: 2) {
                        Text("RST RCVD")
                            .font(.system(size: 9, weight: .semibold, design: .monospaced))
                            .foregroundColor(Color(white: 0.55))
                        TextField("599", text: $vm.rstRcvdInput)
                            .textFieldStyle(.plain)
                            .font(.system(size: 13.5, weight: .bold, design: .monospaced))
                            .foregroundColor(.white)
                            .padding(.horizontal, 7)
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

                    VStack(alignment: .leading, spacing: 2) {
                        Text("RST SENT")
                            .font(.system(size: 9, weight: .semibold, design: .monospaced))
                            .foregroundColor(Color(white: 0.55))
                        TextField("599", text: $vm.rstSentInput)
                            .textFieldStyle(.plain)
                            .font(.system(size: 13.5, weight: .bold, design: .monospaced))
                            .foregroundColor(.white)
                            .padding(.horizontal, 7)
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
                VStack(alignment: .leading, spacing: 2) {
                    Text("NAME / QTH / NOTES")
                        .font(.system(size: 9, weight: .semibold, design: .monospaced))
                        .foregroundColor(Color(white: 0.55))
                    TextField("Name, QTH, rig… (Enter to log)", text: $vm.notesInput)
                        .textFieldStyle(.plain)
                        .font(.system(size: 12, weight: .medium, design: .monospaced))
                        .foregroundColor(.white)
                        .padding(.horizontal, 7)
                        .padding(.vertical, 5)
                        .background(Color.black.opacity(0.6))
                        .overlay(
                            RoundedRectangle(cornerRadius: 4)
                                .stroke(focusedField == .notes ? Color.green : Color.white.opacity(0.14), lineWidth: 1)
                        )
                        .cornerRadius(4)
                        .focused($focusedField, equals: .notes)
                        .onSubmit { vm.commitQso() }
                }

                Button(action: { vm.commitQso() }) {
                    HStack {
                        Image(systemName: "checkmark.circle.fill")
                            .font(.system(size: 11.5))
                        Text("Log QSO")
                            .font(.system(size: 12, weight: .bold, design: .monospaced))
                    }
                    .foregroundColor(.black)
                    .frame(maxWidth: .infinity)
                    .padding(.vertical, 6)
                    .background(vm.callsignInput.trimmingCharacters(in: .whitespaces).isEmpty
                                ? Color(white: 0.35)
                                : Color(red: 0.22, green: 0.85, blue: 0.45))
                    .cornerRadius(5)
                }
                .buttonStyle(.plain)
                .disabled(vm.callsignInput.trimmingCharacters(in: .whitespaces).isEmpty)

                if !vm.logToastMessage.isEmpty {
                    Text(vm.logToastMessage)
                        .font(.system(size: 9.5, weight: .semibold, design: .monospaced))
                        .foregroundColor(Color(red: 0.22, green: 0.90, blue: 0.55))
                        .lineLimit(1)
                }
            }
            .padding(9)
            .background(Color(red: 0.055, green: 0.072, blue: 0.105))

            Divider().background(Color.white.opacity(0.08))

            // Grouped QSO/QSL Log Header: Group by Date | Contest
            VStack(spacing: 0) {
                HStack(spacing: 6) {
                    Text("GROUP BY")
                        .font(.system(size: 9, weight: .bold, design: .monospaced))
                        .foregroundColor(Color(white: 0.55))

                    Picker("", selection: $vm.logGroupMode) {
                        ForEach(QsoGroupMode.allCases) { mode in
                            Text(mode.rawValue).tag(mode)
                        }
                    }
                    .pickerStyle(.segmented)
                    .labelsHidden()
                    .controlSize(.mini)

                    Spacer()
                }
                .padding(.horizontal, 10)
                .padding(.vertical, 5)
                .background(Color(red: 0.07, green: 0.09, blue: 0.13))

                ScrollView {
                    LazyVStack(alignment: .leading, spacing: 6) {
                        if vm.recentQsos.isEmpty {
                            Text("No QSOs logged yet.\nAuto-saves atomically to ~/Documents/KiloCW/kilocw_log.adi")
                                .font(.system(size: 10.5, design: .monospaced))
                                .foregroundColor(Color(white: 0.42))
                                .padding(10)
                        } else {
                            ForEach(groupedQsos) { group in
                                let isCollapsed = collapsedGroups.contains(group.key)
                                VStack(alignment: .leading, spacing: 4) {
                                    // Collapsible Date / Contest Group Header
                                    Button(action: {
                                        if isCollapsed {
                                            collapsedGroups.remove(group.key)
                                        } else {
                                            collapsedGroups.insert(group.key)
                                        }
                                    }) {
                                        HStack(spacing: 5) {
                                            Image(systemName: isCollapsed ? "chevron.right" : "chevron.down")
                                                .font(.system(size: 8.5, weight: .bold))
                                                .foregroundColor(Color.cyan)
                                            Text(group.title)
                                                .font(.system(size: 10, weight: .bold, design: .monospaced))
                                                .foregroundColor(vm.logGroupMode == .contest
                                                                 ? Color(red: 1.0, green: 0.78, blue: 0.25)
                                                                 : Color(white: 0.85))
                                            Spacer()
                                            Text("\(group.records.count)")
                                                .font(.system(size: 9, weight: .bold, design: .monospaced))
                                                .foregroundColor(Color(white: 0.65))
                                                .padding(.horizontal, 5)
                                                .padding(.vertical, 1)
                                                .background(Color.white.opacity(0.08))
                                                .cornerRadius(3)
                                        }
                                        .padding(.horizontal, 7)
                                        .padding(.vertical, 4)
                                        .background(Color(red: 0.08, green: 0.11, blue: 0.16))
                                        .cornerRadius(4)
                                    }
                                    .buttonStyle(.plain)

                                    if !isCollapsed {
                                        ForEach(group.records) { qso in
                                            QsoRowCard(qso: qso)
                                        }
                                    }
                                }
                            }
                        }
                    }
                    .padding(8)
                }
                .background(Color(red: 0.04, green: 0.052, blue: 0.078))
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

private struct QsoRowCard: View {
    let qso: QsoRecordModel

    var body: some View {
        VStack(alignment: .leading, spacing: 2) {
            HStack(spacing: 5) {
                Text(qso.callsign)
                    .font(.system(size: 11.5, weight: .bold, design: .monospaced))
                    .foregroundColor(Color(red: 1.0, green: 0.80, blue: 0.25))
                if !qso.contestId.isEmpty {
                    Text(qso.contestId)
                        .font(.system(size: 8.5, weight: .bold, design: .monospaced))
                        .foregroundColor(.black)
                        .padding(.horizontal, 4)
                        .padding(.vertical, 1)
                        .background(Color.cyan.opacity(0.85))
                        .cornerRadius(3)
                }
                Spacer()
                Text("\(qso.band.isEmpty ? qso.freqMhz : qso.band) \(qso.mode)")
                    .font(.system(size: 9.5, weight: .semibold, design: .monospaced))
                    .foregroundColor(.cyan)
                Text("\(qso.timeOn.prefix(4))Z")
                    .font(.system(size: 9.5, design: .monospaced))
                    .foregroundColor(Color(white: 0.5))
            }
            HStack(spacing: 6) {
                Text("S:\(qso.rstSent) R:\(qso.rstRcvd)")
                    .font(.system(size: 9, design: .monospaced))
                    .foregroundColor(Color(white: 0.6))
                if !qso.comment.isEmpty {
                    Text(qso.comment)
                        .font(.system(size: 9, design: .monospaced))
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

/// 3-Scope Filtered ADIF 3.1.4 Export Popover:
///   A) Export All QSOs
///   B) Export by Contest
///   C) Export by Date Range (UTC)
private struct FilteredAdifExportPopover: View {
    @ObservedObject var vm: EngineViewModel
    @Binding var isPresented: Bool

    private enum ExportScope: Int, CaseIterable, Identifiable {
        case all = 0
        case byContest = 1
        case byDateRange = 2

        var id: Int { rawValue }
        var label: String {
            switch self {
            case .all: return "All QSOs"
            case .byContest: return "By Contest"
            case .byDateRange: return "Date Range"
            }
        }
    }

    @State private var scope: ExportScope = .all
    @State private var selectedContest: String = ""
    @State private var startDate: Date = Calendar.current.date(byAdding: .day, value: -7, to: Date()) ?? Date()
    @State private var endDate: Date = Date()

    var body: some View {
        VStack(alignment: .leading, spacing: 10) {
            Text("EXPORT ADIF 3.1.4")
                .font(.system(size: 11, weight: .bold, design: .monospaced))
                .foregroundColor(Color(red: 1.0, green: 0.72, blue: 0.14))

            Picker("Scope", selection: $scope) {
                ForEach(ExportScope.allCases) { s in
                    Text(s.label).tag(s)
                }
            }
            .pickerStyle(.segmented)
            .labelsHidden()
            .controlSize(.small)

            switch scope {
            case .all:
                Text("Exports all \(vm.qsoCount) QSO(s) including <CONTEST_ID> and embedded chat <NOTES>.")
                    .font(.system(size: 10.5, design: .monospaced))
                    .foregroundColor(.secondary)

            case .byContest:
                if vm.loggedContestIDs.isEmpty {
                    Text("No Contest IDs logged yet. Enter a Contest ID (e.g. POTA, CWT) before logging QSOs.")
                        .font(.system(size: 10.5, design: .monospaced))
                        .foregroundColor(.orange)
                } else {
                    Picker("Contest", selection: $selectedContest) {
                        ForEach(vm.loggedContestIDs, id: \.self) { cid in
                            Text(cid).tag(cid)
                        }
                    }
                    .controlSize(.small)
                }

            case .byDateRange:
                VStack(alignment: .leading, spacing: 6) {
                    DatePicker("Start (UTC)", selection: $startDate, displayedComponents: .date)
                        .controlSize(.small)
                    DatePicker("End (UTC)", selection: $endDate, displayedComponents: .date)
                        .controlSize(.small)
                }
            }

            HStack {
                Spacer()
                Button("Cancel") {
                    isPresented = false
                }
                .controlSize(.small)

                Button("Export .adi…") {
                    isPresented = false
                    switch scope {
                    case .all:
                        vm.exportAdifPanel()
                    case .byContest:
                        vm.exportAdifByContestPanel(contestId: selectedContest)
                    case .byDateRange:
                        vm.exportAdifByDateRangePanel(startDate: startDate, endDate: endDate)
                    }
                }
                .controlSize(.small)
                .disabled(scope == .byContest && selectedContest.isEmpty)
                .keyboardShortcut(.return, modifiers: [])
            }
        }
        .padding(14)
        .frame(width: 310)
        .onAppear {
            if selectedContest.isEmpty {
                selectedContest = vm.loggedContestIDs.first ?? ""
            }
        }
    }
}
