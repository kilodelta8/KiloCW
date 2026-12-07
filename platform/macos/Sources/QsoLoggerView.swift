//---------------------------------------------
// @file: platform/macos/Sources/QsoLoggerView.swift
// @author: John Durham (KD8UFZ)
// @date: 2026-12-06
// @description: Collapsible rapid keyboard-first QSL/ADIF 3.1.4 logger pane featuring live UTC telemetry, Date/Contest grouping, and 3-scope filtered ADIF export popover.
// @license: SPDX-License-Identifier: GPL-3.0-or-later
//---------------------------------------------

import SwiftUI

/// @brief Collapsible right-hand pane (`Cmd+L`) providing rapid keyboard-only QSL / ADIF 3.1.4 logging
///        with sticky frequency & Contest ID (`<CONTEST_ID>`), UTC Date / Contest grouping,
///        and 3-scope filtered ADIF export (All QSOs, By Contest, or By Date Range).
struct QsoLoggerView: View {
    // MARK: - Observed ViewModel & Focus/UI State

    /// @brief Shared reactive ViewModel managing UTC clock, QSO draft fields, logbook records, and ADIF export.
    @ObservedObject var vm: EngineViewModel

    /// @brief Focusable rapid-entry fields supporting chained Enter/Tab navigation through the log form.
    private enum Field: Hashable {
        /// @brief Sticky operating frequency in MHz (derives amateur band automatically).
        case freq
        /// @brief Optional sticky ADIF `<CONTEST_ID>` tag (e.g., `POTA`, `SOTA`, `CWT`, `FIELD-DAY`).
        case contest
        /// @brief Worked station callsign (uppercase; auto-captures `qsoTimeOn`).
        case callsign
        /// @brief Received signal report (`RST_RCVD`, defaults to `599`).
        case rstRcvd
        /// @brief Sent signal report (`RST_SENT`, defaults to `599`).
        case rstSent
        /// @brief Freeform comment/QTH/name field (pressing Enter commits the QSO).
        case notes
    }

    /// @brief Active keyboard focus target inside the rapid QSO entry form.
    @FocusState private var focusedField: Field?
    /// @brief Controls presentation of the 3-scope filtered ADIF export popover.
    @State private var showExportPopover: Bool = false
    /// @brief Set of collapsed accordion group keys (`"date:YYYYMMDD"` or `"contest:NAME"`).
    @State private var collapsedGroups = Set<String>()
    /// @brief Programmatic focus triggers selecting digit 0 inside `SmartRstField` for RST Rcvd & RST Sent.
    @State private var rstRcvdFocusTrigger: Int = 0
    @State private var rstSentFocusTrigger: Int = 0

    // MARK: - UTC Formatting & QSO Grouping Helpers

    /// @brief Formats compact ADIF `YYYYMMDD` date strings as human-readable `YYYY-MM-DD`.
    private var formattedUtcDate: String {
        guard vm.utcDate.count == 8 else { return vm.utcDate }
        let y = vm.utcDate.prefix(4)
        let m = vm.utcDate.dropFirst(4).prefix(2)
        let d = vm.utcDate.dropFirst(6).prefix(2)
        return "\(y)-\(m)-\(d)"
    }

    /// @brief Formats compact ADIF `HHMMSS` UTC timestamps as `HH:MM:SS`.
    /// @param hhmmss Six-character UTC time string (`HHMMSS`).
    /// @return Colon-delimited `HH:MM:SS` string, or the raw input if length != 6.
    private func formatUtcTime(_ hhmmss: String) -> String {
        guard hhmmss.count == 6 else { return hhmmss }
        let h = hhmmss.prefix(2)
        let m = hhmmss.dropFirst(2).prefix(2)
        let s = hhmmss.dropFirst(4).prefix(2)
        return "\(h):\(m):\(s)"
    }

    /// @brief Accordion section model pairing a stable group key and display title with its QSO records.
    private struct QsoGroup: Identifiable {
        /// @brief Unique section identifier prefixed by grouping mode (`date:` or `contest:`).
        let key: String
        /// @brief Section header title (`YYYY-MM-DD` or uppercase Contest ID).
        let title: String
        /// @brief Logged QSO records belonging to this section.
        let records: [QsoRecordModel]
        /// @brief Stable `Identifiable` key backed by `key`.
        var id: String { key }
    }

    /// @brief Groups `vm.recentQsos` either by UTC Date (newest first) or alphabetically by `<CONTEST_ID>`
    ///        (with general non-contest QSOs pinned to the bottom).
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

    // MARK: - View Body

    /// @brief Renders the QSL header + export popover, live UTC clock strip, rapid keyboard entry form, and grouped log list.
    var body: some View {
        VStack(spacing: 0) {
            // Section 1: Header bar with QSO counter pill and 3-scope Export ADIF popover button.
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

            // Section 2: Live UTC Date & QSO Time ON / OFF Telemetry Strip.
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

            // Section 3: Rapid Keyboard-Only QSO Entry Form (Enter advances field-by-field and commits on Notes).
            VStack(alignment: .leading, spacing: 8) {
                // Row 3a: Sticky Frequency (MHz) -> Auto-Derived Band + Fixed CW Mode pill.
                HStack(spacing: 6) {
                    VStack(alignment: .leading, spacing: 2) {
                        Text("FREQ (MHz)")
                            .font(.system(size: 9, weight: .semibold, design: .monospaced))
                            .foregroundColor(Color(white: 0.52))
                        TextField("7.030", text: Binding(
                            get: { vm.stickyFreqMhz },
                            set: { vm.stickyFreqMhz = CutNumberConverter.sanitizeNumeric($0, allowDecimal: true, maxLength: 10) }
                        ))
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

                // Row 3b: Sticky Optional Contest ID (auto-uppercased; persists across consecutive contest QSOs).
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

                // Row 3c: Tab 1 — Worked Callsign (auto-stamps TIME_ON on first character; Enter -> RST Rcvd).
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
                    .onSubmit {
                        focusedField = .rstRcvd
                        rstRcvdFocusTrigger += 1
                    }
                }

                // Row 3d: Tab 2 & 3 — Smart Digit-by-Digit RST Rcvd -> RST Sent -> Notes (N/n -> 9 cut numbers).
                HStack(spacing: 8) {
                    VStack(alignment: .leading, spacing: 2) {
                        Text("RST RCVD")
                            .font(.system(size: 9, weight: .semibold, design: .monospaced))
                            .foregroundColor(Color(white: 0.55))
                        SmartRstField(
                            text: $vm.rstRcvdInput,
                            focusTrigger: rstRcvdFocusTrigger,
                            onAdvanceNext: {
                                focusedField = .rstSent
                                rstSentFocusTrigger += 1
                            }
                        )
                        .frame(height: 18)
                        .padding(.horizontal, 7)
                        .padding(.vertical, 5)
                        .background(Color.black.opacity(0.6))
                        .overlay(
                            RoundedRectangle(cornerRadius: 4)
                                .stroke(focusedField == .rstRcvd ? Color.cyan : Color.white.opacity(0.14), lineWidth: 1)
                        )
                        .cornerRadius(4)
                    }

                    VStack(alignment: .leading, spacing: 2) {
                        Text("RST SENT")
                            .font(.system(size: 9, weight: .semibold, design: .monospaced))
                            .foregroundColor(Color(white: 0.55))
                        SmartRstField(
                            text: $vm.rstSentInput,
                            focusTrigger: rstSentFocusTrigger,
                            onAdvanceNext: {
                                focusedField = .notes
                            }
                        )
                        .frame(height: 18)
                        .padding(.horizontal, 7)
                        .padding(.vertical, 5)
                        .background(Color.black.opacity(0.6))
                        .overlay(
                            RoundedRectangle(cornerRadius: 4)
                                .stroke(focusedField == .rstSent ? Color.cyan : Color.white.opacity(0.14), lineWidth: 1)
                        )
                        .cornerRadius(4)
                    }
                }

                // Row 3e: Tab 4 — Name / QTH / Notes (Enter commits QSO atomically to ADIF 3.1.4 logbook).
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

                // Commit Button + transient confirmation toast.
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

            // Section 4: Grouped QSO/QSL Log List (segmented Date | Contest switch + collapsible sections).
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
                                    // Collapsible Date / Contest Group Header Accordion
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
        // After committing a QSO, return keyboard focus directly to the Callsign field for rapid consecutive logging.
        .onChange(of: vm.qsoFocusCallsignTrigger) { _ in
            DispatchQueue.main.asyncAfter(deadline: .now() + 0.03) {
                focusedField = .callsign
            }
        }
    }
}

/// @brief Compact two-line summary card displaying a single logged QSO (callsign, contest badge, band/mode, UTC time, RST, comment).
private struct QsoRowCard: View {
    /// @brief Immutable QSO record rendered inside a Date or Contest accordion section.
    let qso: QsoRecordModel

    /// @brief Renders primary identity row (callsign, contest pill, band, UTC) above secondary RST and comment details.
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

/// @brief 3-Scope Filtered ADIF 3.1.4 Export Popover supporting:
///        - All QSOs
///        - By Contest (`<CONTEST_ID>`)
///        - By Date Range (UTC)
private struct FilteredAdifExportPopover: View {
    // MARK: - Bindings & Scope State

    /// @brief Shared ViewModel dispatching the chosen native `NSSavePanel` ADIF export routine.
    @ObservedObject var vm: EngineViewModel
    /// @brief Popover visibility binding dismissed prior to opening the modal save panel.
    @Binding var isPresented: Bool

    /// @brief Available ADIF export filtering scopes.
    private enum ExportScope: Int, CaseIterable, Identifiable {
        /// @brief Export every QSO stored in the persistent logbook.
        case all = 0
        /// @brief Export only QSOs matching a chosen `<CONTEST_ID>`.
        case byContest = 1
        /// @brief Export only QSOs falling within an inclusive UTC date interval.
        case byDateRange = 2

        /// @brief Stable `Identifiable` integer raw value.
        var id: Int { rawValue }
        /// @brief Segmented control display label for each export scope.
        var label: String {
            switch self {
            case .all: return "All QSOs"
            case .byContest: return "By Contest"
            case .byDateRange: return "Date Range"
            }
        }
    }

    /// @brief Active export scope selected in the segmented picker.
    @State private var scope: ExportScope = .all
    /// @brief Selected `<CONTEST_ID>` value when `scope == .byContest`.
    @State private var selectedContest: String = ""
    /// @brief Inclusive start date for UTC date-range export (defaults to 7 days prior).
    @State private var startDate: Date = Calendar.current.date(byAdding: .day, value: -7, to: Date()) ?? Date()
    /// @brief Inclusive end date for UTC date-range export (defaults to today).
    @State private var endDate: Date = Date()

    // MARK: - View Body

    /// @brief Renders the segmented scope selector, scope-specific filter controls, and Cancel/Export action buttons.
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

            // Scope-specific configuration controls.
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

            // Action row: Cancel or dispatch the selected ADIF export panel (Return shortcut).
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
        // Pre-select the first available logged Contest ID when opening the popover.
        .onAppear {
            if selectedContest.isEmpty {
                selectedContest = vm.loggedContestIDs.first ?? ""
            }
        }
    }
}
