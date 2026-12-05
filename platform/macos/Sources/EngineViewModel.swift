// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 John Durham (KD8UFZ)

import AppKit
import Combine
import CoreAudio
import Foundation
import SwiftUI
import UniformTypeIdentifiers

enum TxModeOption: Int, CaseIterable, Identifiable {
    case sendOnEnter = 0
    case sendAsYouType = 1

    var id: Int { rawValue }
    var label: String {
        switch self {
        case .sendOnEnter: return "Send on Enter"
        case .sendAsYouType: return "Send As You Type"
        }
    }
}

enum SerialBackendOption: Int, CaseIterable, Identifiable {
    case combined = 4
    case protocolOnly = 3
    case dtr = 1
    case rts = 2

    var id: Int { rawValue }
    var label: String {
        switch self {
        case .combined: return "Protocol + DTR/RTS"
        case .protocolOnly: return "115200 Protocol (ESP32/RP2040)"
        case .dtr: return "DTR Keying"
        case .rts: return "RTS Keying"
        }
    }
}

struct TxQueueItemModel: Identifiable, Equatable {
    let id: UInt64
    let state: Int32  // 0=Queued, 1=Sending, 2=Sent, 3=Aborted
    let charsSent: Int
    let text: String

    var badgeText: String {
        switch state {
        case 1: return "[SENDING]"
        case 0: return "[QUEUED]"
        case 2: return "[SENT]"
        default: return "[STOPPED]"
        }
    }
}

struct QsoRecordModel: Identifiable, Equatable {
    let id = UUID()
    let callsign: String
    let qsoDate: String
    let timeOn: String
    let timeOff: String
    let freqMhz: String
    let band: String
    let mode: String
    let rstSent: String
    let rstRcvd: String
    let comment: String
}

/// Shared waterfall ring buffer updated by the 60 Hz display tick and consumed by MetalWaterfallView.
final class WaterfallBuffer {
    static let bins = Int(KILOCW_WATERFALL_BINS)
    static let rows = 240

    private let lock = NSLock()
    private var pendingRows: [Float] = []

    func push(flatRows: [Float], count: Int) {
        guard count > 0 else { return }
        lock.lock()
        pendingRows.append(contentsOf: flatRows.prefix(count * Self.bins))
        // Cap backlog so UI pause never stalls memory
        let maxFloats = Self.rows * Self.bins
        if pendingRows.count > maxFloats {
            pendingRows.removeFirst(pendingRows.count - maxFloats)
        }
        lock.unlock()
    }

    func drain() -> [Float] {
        lock.lock()
        let out = pendingRows
        pendingRows.removeAll(keepingCapacity: true)
        lock.unlock()
        return out
    }
}

@MainActor
final class EngineViewModel: ObservableObject {
    // CoreAudio & Engine
    private let handle: OpaquePointer
    private let audioManager = CoreAudioManager()
    let waterfallBuffer = WaterfallBuffer()
    private var outputAudioActive = false

    // Audio Bar State
    @Published var inputDevices: [AudioInputDevice] = []
    @Published var selectedDeviceID: AudioDeviceID = 0
    @Published var isAudioRunning: Bool = false
    @Published var isTestSignalOn: Bool = false
    @Published var rmsDb: Float = -96.0
    @Published var peakDb: Float = -96.0
    @Published var rmsLinear: Float = 0.0
    @Published var peakLinear: Float = 0.0
    @Published var isClipping: Bool = false
    @Published var audioStatusMessage: String = ""

    // Waterfall & Decoder State
    @Published var lockFreqHz: Float = 700.0
    @Published var sidetonePresetHz: Float = 700.0
    @Published var estimatedWpm: Float = 20.0
    @Published var snrDb: Float = 0.0
    @Published var squelchDb: Float = 14.5
    @Published var isRxKeyDown: Bool = false
    @Published var isSignalLocked: Bool = false
    @Published var autoScrollRx: Bool = true
    @Published var rxText: String = ""

    // TX Compose & Keyer State
    @Published var isTxPaneOpen: Bool = false
    @Published var txFocusTrigger: Int = 0
    @Published var txMode: TxModeOption = .sendOnEnter
    @Published var txWpm: Float = 20.0
    @Published var txSyncToRx: Bool = true
    @Published var sidetoneVolume: Float = 0.28
    @Published var isTxTransmitting: Bool = false
    @Published var isTxKeyDown: Bool = false
    @Published var txQueueItems: [TxQueueItemModel] = []

    // External Serial Keyer State
    @Published var serialPorts: [SerialPortInfo] = []
    @Published var selectedSerialPort: String = ""
    @Published var serialBackend: SerialBackendOption = .combined
    @Published var isSerialKeyerConnected: Bool = false
    @Published var serialStatusMessage: String = ""

    // QSO Logger State (ADIF 3.1.4)
    @Published var utcDate: String = ""
    @Published var utcTime: String = ""
    @Published var qsoTimeOn: String = ""
    @Published var stickyFreqMhz: String = "7.030" {
        didSet { updateDerivedBand() }
    }
    @Published var derivedBand: String = "40m"
    @Published var callsignInput: String = ""
    @Published var rstRcvdInput: String = "599"
    @Published var rstSentInput: String = "599"
    @Published var notesInput: String = ""
    @Published var qsoCount: Int = 0
    @Published var recentQsos: [QsoRecordModel] = []
    @Published var qsoFocusCallsignTrigger: Int = 0
    @Published var logFilePath: String = ""
    @Published var logToastMessage: String = ""

    // Scratch buffers reused on 60 Hz UI poll
    private var wfScratch = [Float](repeating: -100.0, count: 32 * Int(KILOCW_WATERFALL_BINS))
    private var textScratch = [CChar](repeating: 0, count: 2048)
    private var txItemScratch = [KiloCWTxItem](repeating: KiloCWTxItem(), count: 64)
    private var fallbackTestAudioBuf = [Float](repeating: 0.0, count: 800)

    private var uiTimer: Timer?
    private var utcTimer: Timer?

    init() {
        guard let ptr = kilocw_create(48000) else {
            fatalError("Failed to initialize libkilocw_core engine")
        }
        self.handle = ptr
        audioManager.attach(engineHandle: ptr)

        // Default persistent ADIF 3.1.4 logbook path: ~/Documents/KiloCW/kilocw_log.adi
        let docs = FileManager.default.urls(for: .documentDirectory, in: .userDomainMask).first
            ?? URL(fileURLWithPath: NSHomeDirectory()).appendingPathComponent("Documents")
        let defaultLog = docs
            .appendingPathComponent("KiloCW", isDirectory: true)
            .appendingPathComponent("kilocw_log.adi")
            .path
        self.logFilePath = defaultLog
        _ = defaultLog.withCString { kilocw_set_log_path(handle, $0) }

        refreshAudioDevices()
        refreshSerialPorts()
        updateDerivedBand()
        refreshUtcClock()
        reloadQsoState()

        // Start sidetone audio output immediately so TX queuing & Test Signal work out of the box
        outputAudioActive = audioManager.startOutput()

        // 60 Hz poll for waterfall rows, telemetry, RX text, and TX queue states
        uiTimer = Timer.scheduledTimer(withTimeInterval: 1.0 / 60.0, repeats: true) { [weak self] _ in
            Task { @MainActor in
                self?.pollEngine()
            }
        }
        if let t = uiTimer {
            RunLoop.main.add(t, forMode: .common)
        }

        // 1 Hz UTC clock update
        utcTimer = Timer.scheduledTimer(withTimeInterval: 1.0, repeats: true) { [weak self] _ in
            Task { @MainActor in
                self?.refreshUtcClock()
            }
        }
        if let t = utcTimer {
            RunLoop.main.add(t, forMode: .common)
        }
    }

    deinit {
        uiTimer?.invalidate()
        utcTimer?.invalidate()
        audioManager.stopInput()
        audioManager.stopOutput()
        kilocw_destroy(handle)
    }

    // MARK: - Audio & Test Signal

    func refreshAudioDevices() {
        let devs = CoreAudioManager.listInputDevices()
        inputDevices = devs
        if selectedDeviceID == 0 || !devs.contains(where: { $0.deviceID == selectedDeviceID }) {
            let defID = CoreAudioManager.defaultInputDeviceID()
            if devs.contains(where: { $0.deviceID == defID }) {
                selectedDeviceID = defID
            } else {
                selectedDeviceID = devs.first?.deviceID ?? 0
            }
        }
    }

    func toggleAudioInput() {
        if isAudioRunning {
            audioManager.stopInput()
            isAudioRunning = false
            audioStatusMessage = ""
        } else {
            if isTestSignalOn {
                setTestSignal(false)
            }
            switch audioManager.startInput(deviceID: selectedDeviceID) {
            case .success:
                isAudioRunning = true
                audioStatusMessage = ""
            case .failure(let err):
                isAudioRunning = false
                audioStatusMessage = "Audio error: \(err.localizedDescription)"
            }
        }
    }

    func selectAudioDevice(_ devID: AudioDeviceID) {
        selectedDeviceID = devID
        if isAudioRunning {
            audioManager.stopInput()
            switch audioManager.startInput(deviceID: devID) {
            case .success:
                isAudioRunning = true
                audioStatusMessage = ""
            case .failure(let err):
                isAudioRunning = false
                audioStatusMessage = "Audio error: \(err.localizedDescription)"
            }
        }
    }

    func setTestSignal(_ enabled: Bool) {
        isTestSignalOn = enabled
        kilocw_set_test_signal_enabled(handle, enabled)
        if enabled && !outputAudioActive {
            outputAudioActive = audioManager.startOutput()
        }
    }

    func toggleTestSignal() {
        setTestSignal(!isTestSignalOn)
    }

    // MARK: - Waterfall & Decoder Control

    func setLockFrequency(_ hz: Float) {
        let clamped = min(max(hz, KILOCW_WATERFALL_MIN_HZ), KILOCW_WATERFALL_MAX_HZ)
        lockFreqHz = clamped
        kilocw_set_lock_frequency(handle, clamped)
        kilocw_set_sidetone_frequency(handle, clamped)
    }

    func nudgeLockFrequency(_ deltaHz: Float) {
        setLockFrequency(lockFreqHz + deltaHz)
    }

    func snapToSidetonePreset(_ hz: Float? = nil) {
        if let preset = hz {
            sidetonePresetHz = preset
        }
        setLockFrequency(sidetonePresetHz)
    }

    func setSquelchDb(_ db: Float) {
        squelchDb = db
        kilocw_set_squelch_db(handle, db)
    }

    func clearRxText() {
        kilocw_clear_rx(handle)
        rxText = ""
    }

    // MARK: - TX Compose & Hardware Keyer

    func toggleTxPane() {
        isTxPaneOpen.toggle()
        if isTxPaneOpen {
            txFocusTrigger += 1
        }
    }

    func openTxPane() {
        isTxPaneOpen = true
        txFocusTrigger += 1
    }

    func handleEscapeKey() -> Bool {
        if isTxTransmitting {
            abortTx()
            return true
        }
        if isTxPaneOpen {
            isTxPaneOpen = false
            return true
        }
        return false
    }

    func setTxMode(_ mode: TxModeOption) {
        txMode = mode
        kilocw_set_tx_mode(handle, Int32(mode.rawValue))
    }

    func setTxWpm(_ wpm: Float) {
        let clamped = min(max(wpm, 5.0), 45.0)
        txWpm = clamped
        txSyncToRx = false
        kilocw_set_tx_sync_to_rx(handle, false)
        kilocw_set_tx_wpm(handle, clamped)
    }

    func setTxSyncToRx(_ sync: Bool) {
        txSyncToRx = sync
        kilocw_set_tx_sync_to_rx(handle, sync)
        if sync {
            txWpm = kilocw_get_tx_wpm(handle)
        }
    }

    func setSidetoneVolume(_ vol: Float) {
        sidetoneVolume = min(max(vol, 0.0), 1.0)
        kilocw_set_sidetone_volume(handle, sidetoneVolume)
    }

    func enqueueTxLine(_ text: String) {
        let trimmed = text.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !trimmed.isEmpty else { return }
        if !outputAudioActive {
            outputAudioActive = audioManager.startOutput()
        }
        _ = trimmed.withCString { kilocw_tx_enqueue_line(handle, $0) }
        refreshTxQueueSnapshot()
    }

    func sendLiveTxChar(_ ch: Character) {
        guard let ascii = ch.asciiValue else { return }
        if !outputAudioActive {
            outputAudioActive = audioManager.startOutput()
        }
        _ = kilocw_tx_append_live_char(handle, CChar(bitPattern: ascii))
        refreshTxQueueSnapshot()
    }

    func abortTx() {
        kilocw_tx_abort(handle)
        refreshTxQueueSnapshot()
    }

    func clearTxHistory() {
        kilocw_tx_clear_history(handle)
        refreshTxQueueSnapshot()
    }

    // MARK: - External USB Serial Keyer

    func refreshSerialPorts() {
        serialPorts = SerialPortEnumerator.listPorts()
        if selectedSerialPort.isEmpty || !serialPorts.contains(where: { $0.path == selectedSerialPort }) {
            selectedSerialPort = serialPorts.first?.path ?? ""
        }
    }

    func toggleSerialKeyer() {
        if isSerialKeyerConnected {
            kilocw_close_serial_keyer(handle)
            isSerialKeyerConnected = false
            serialStatusMessage = "Disconnected"
        } else {
            guard !selectedSerialPort.isEmpty else {
                serialStatusMessage = "No serial port selected"
                return
            }
            let ok = selectedSerialPort.withCString {
                kilocw_open_serial_keyer(handle, $0, Int32(serialBackend.rawValue))
            }
            isSerialKeyerConnected = ok
            if ok {
                serialStatusMessage = "Connected (\(URL(fileURLWithPath: selectedSerialPort).lastPathComponent))"
            } else {
                var errBuf = [CChar](repeating: 0, count: 256)
                _ = kilocw_get_serial_keyer_error(handle, &errBuf, errBuf.count)
                serialStatusMessage = String(cString: errBuf)
            }
        }
    }

    // MARK: - Token Capture -> QSO Logger

    func captureTokenAsCallsign(_ token: String) {
        let clean = token.uppercased().trimmingCharacters(in: CharacterSet.alphanumerics.union(CharacterSet(charactersIn: "/")).inverted)
        guard !clean.isEmpty else { return }
        callsignInput = clean
        if qsoTimeOn.isEmpty {
            qsoTimeOn = utcTime
        }
    }

    func captureTokenAsRstRcvd(_ token: String) {
        let clean = token.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !clean.isEmpty else { return }
        rstRcvdInput = clean
    }

    func appendTokenToNotes(_ token: String) {
        let clean = token.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !clean.isEmpty else { return }
        if notesInput.isEmpty {
            notesInput = clean
        } else {
            notesInput += " " + clean
        }
    }

    // MARK: - ADIF 3.1.4 QSO Logging & Export

    func onCallsignEdited(_ newValue: String) {
        let upper = newValue.uppercased()
        if upper != callsignInput {
            callsignInput = upper
        }
        if !upper.trimmingCharacters(in: .whitespaces).isEmpty && qsoTimeOn.isEmpty {
            qsoTimeOn = utcTime
        } else if upper.trimmingCharacters(in: .whitespaces).isEmpty {
            qsoTimeOn = ""
        }
    }

    func commitQso() {
        let call = callsignInput.trimmingCharacters(in: .whitespacesAndNewlines).uppercased()
        guard !call.isEmpty else { return }

        refreshUtcClock()
        var rec = KiloCWQsoRecord()
        writeCString(call, to: &rec.callsign)
        writeCString(utcDate, to: &rec.qso_date)
        writeCString(qsoTimeOn.isEmpty ? utcTime : qsoTimeOn, to: &rec.time_on)
        writeCString(utcTime, to: &rec.time_off)
        writeCString(stickyFreqMhz.trimmingCharacters(in: .whitespaces), to: &rec.freq_mhz)
        writeCString(derivedBand, to: &rec.band)
        writeCString("CW", to: &rec.mode)
        writeCString(rstSentInput.isEmpty ? "599" : rstSentInput, to: &rec.rst_sent)
        writeCString(rstRcvdInput.isEmpty ? "599" : rstRcvdInput, to: &rec.rst_rcvd)
        writeCString(notesInput.trimmingCharacters(in: .whitespacesAndNewlines), to: &rec.comment)

        if kilocw_log_qso(handle, &rec) {
            callsignInput = ""
            notesInput = ""
            rstRcvdInput = "599"
            rstSentInput = "599"
            qsoTimeOn = ""
            reloadQsoState()
            qsoFocusCallsignTrigger += 1
            showLogToast("Logged \(call) (\(derivedBand.isEmpty ? stickyFreqMhz : derivedBand) CW)")
        } else {
            showLogToast("Failed writing ADIF log")
        }
    }

    func exportAdifPanel() {
        let panel = NSSavePanel()
        panel.title = "Export ADIF 3.1.4 Logbook"
        panel.nameFieldStringValue = "kilocw_\(utcDate.isEmpty ? "log" : utcDate).adi"
        panel.canCreateDirectories = true
        if let adiType = UTType(filenameExtension: "adi") {
            panel.allowedContentTypes = [adiType]
        }

        if panel.runModal() == .OK, let url = panel.url {
            let ok = url.path.withCString { kilocw_export_adif(handle, $0) }
            showLogToast(ok ? "Exported \(qsoCount) QSO(s) to \(url.lastPathComponent)" : "ADIF export failed")
        }
    }

    private func showLogToast(_ msg: String) {
        logToastMessage = msg
        DispatchQueue.main.asyncAfter(deadline: .now() + 3.0) { [weak self] in
            if self?.logToastMessage == msg {
                self?.logToastMessage = ""
            }
        }
    }

    private func updateDerivedBand() {
        var buf = [CChar](repeating: 0, count: 16)
        stickyFreqMhz.withCString { kilocw_derive_band($0, &buf, buf.count) }
        derivedBand = String(cString: buf)
    }

    private func refreshUtcClock() {
        var dateBuf = [CChar](repeating: 0, count: 16)
        var timeBuf = [CChar](repeating: 0, count: 16)
        kilocw_current_utc(&dateBuf, dateBuf.count, &timeBuf, timeBuf.count)
        utcDate = String(cString: dateBuf)
        utcTime = String(cString: timeBuf)
    }

    private func reloadQsoState() {
        qsoCount = Int(kilocw_get_qso_count(handle))
        var raw = [KiloCWQsoRecord](repeating: KiloCWQsoRecord(), count: 50)
        let n = Int(kilocw_get_recent_qsos(handle, &raw, raw.count))
        var list: [QsoRecordModel] = []
        list.reserveCapacity(n)
        for i in 0..<n {
            let r = raw[i]
            list.append(QsoRecordModel(
                callsign: readCString(r.callsign),
                qsoDate: readCString(r.qso_date),
                timeOn: readCString(r.time_on),
                timeOff: readCString(r.time_off),
                freqMhz: readCString(r.freq_mhz),
                band: readCString(r.band),
                mode: readCString(r.mode),
                rstSent: readCString(r.rst_sent),
                rstRcvd: readCString(r.rst_rcvd),
                comment: readCString(r.comment)
            ))
        }
        recentQsos = list
    }

    // MARK: - 60 Hz Engine Poll

    private func pollEngine() {
        // Fallback driver if host has no audio output device (e.g., headless CI Mac)
        if !outputAudioActive && (isTestSignalOn || isTxTransmitting) {
            kilocw_render_tx_audio(handle, &fallbackTestAudioBuf, fallbackTestAudioBuf.count, 48000)
        }

        // Drain waterfall rows for Metal GPU texture upload
        let wfCount = Int(kilocw_drain_waterfall_rows(handle, &wfScratch, 32))
        if wfCount > 0 {
            waterfallBuffer.push(flatRows: wfScratch, count: wfCount)
        }

        // Drain decoded RX text
        let textLen = Int(kilocw_drain_rx_text(handle, &textScratch, textScratch.count))
        if textLen > 0 {
            let chunk = String(cString: textScratch)
            rxText.append(chunk)
            if rxText.count > 16000 {
                rxText.removeFirst(rxText.count - 12000)
            }
        }

        // Update audio metering
        let m = kilocw_get_audio_metrics(handle)
        rmsDb = m.rms_db
        peakDb = m.peak_db
        rmsLinear = m.rms
        peakLinear = m.peak
        isClipping = m.clipping

        // Update decoder telemetry
        let t = kilocw_get_telemetry(handle)
        estimatedWpm = t.estimated_wpm
        snrDb = t.snr_db
        isRxKeyDown = t.key_down
        isSignalLocked = t.signal_locked

        // Update TX state
        isTxTransmitting = kilocw_tx_is_transmitting(handle)
        isTxKeyDown = kilocw_tx_is_key_down(handle)
        if txSyncToRx {
            txWpm = kilocw_get_tx_wpm(handle)
        }
        refreshTxQueueSnapshot()
    }

    private func refreshTxQueueSnapshot() {
        let n = Int(kilocw_tx_get_queue(handle, &txItemScratch, txItemScratch.count))
        var next: [TxQueueItemModel] = []
        next.reserveCapacity(n)
        for i in 0..<n {
            let item = txItemScratch[i]
            next.append(TxQueueItemModel(
                id: item.id,
                state: item.state,
                charsSent: Int(item.chars_sent),
                text: readCString(item.text)
            ))
        }
        if next != txQueueItems {
            txQueueItems = next
        }
    }

    // MARK: - C Fixed-Char-Array Helpers

    private func writeCString<T>(_ str: String, to tuple: inout T) {
        withUnsafeMutableBytes(of: &tuple) { rawBuf in
            rawBuf.initializeMemory(as: UInt8.self, repeating: 0)
            let bytes = Array(str.utf8)
            let count = min(bytes.count, max(0, rawBuf.count - 1))
            for i in 0..<count {
                rawBuf[i] = bytes[i]
            }
        }
    }

    private func readCString<T>(_ tuple: T) -> String {
        var copy = tuple
        return withUnsafeBytes(of: &copy) { rawBuf in
            let ptr = rawBuf.bindMemory(to: CChar.self)
            return String(cString: ptr.baseAddress!)
        }
    }
}
