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

enum WaterfallColorMapOption: Int, CaseIterable, Identifiable {
    case phosphorThermal = 0
    case nightCyan = 1
    case monochromeGreen = 2
    case amberClassic = 3

    var id: Int { rawValue }
    var label: String {
        switch self {
        case .phosphorThermal: return "Phosphor Thermal"
        case .nightCyan: return "Night Cyan"
        case .monochromeGreen: return "Monochrome Green"
        case .amberClassic: return "Amber Classic"
        }
    }
}

struct KeyerProfileModel: Identifiable, Hashable {
    let id: String
    let displayName: String
    let protocolCode: Int32
    let baudRate: Int32
    let usbVid: UInt16
    let usbPid: UInt16
    let hasIntegratedTrsAudio: Bool
    let pairedAudioHint: String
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

enum QsoGroupMode: String, CaseIterable, Identifiable {
    case date = "Date"
    case contest = "Contest"
    var id: String { rawValue }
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
    let contestId: String
    let comment: String
    let notes: String

    var formattedDateHeader: String {
        guard qsoDate.count == 8 else { return qsoDate.isEmpty ? "Unknown Date" : qsoDate }
        return "\(qsoDate.prefix(4))-\(qsoDate.dropFirst(4).prefix(2))-\(qsoDate.dropFirst(6).prefix(2))"
    }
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
    // CoreAudio, IOKit Hot-Plug & Engine
    private let handle: OpaquePointer
    private let audioManager = CoreAudioManager()
    private let serialMonitor = SerialHotPlugMonitor()
    let waterfallBuffer = WaterfallBuffer()
    private var outputAudioActive = false

    // Audio Bar & Smart Routing State
    @Published var inputDevices: [AudioInputDevice] = []
    @Published var selectedDeviceID: AudioDeviceID = 0
    @Published var activeAudioSourceClass: AudioSourceClass = .builtInTrrs
    @Published var activeAudioBadgeLabel: String = "TYPE A • BUILT-IN MIC"
    @Published var isAudioRunning: Bool = false
    @Published var isSpeakerMonitorOn: Bool = false
    @Published var speakerMonitorVolume: Float = 0.65
    @Published var isSpeakerMonitorTxMuted: Bool = false
    @Published var isTestSignalOn: Bool = false
    @Published var testSignalFreqHz: Float = 700.0
    @Published var rmsDb: Float = -96.0
    @Published var peakDb: Float = -96.0
    @Published var rmsLinear: Float = 0.0
    @Published var peakLinear: Float = 0.0
    @Published var isClipping: Bool = false
    @Published var audioStatusMessage: String = ""

    // Waterfall & Decoder State (200 - 1,200 Hz)
    @Published var lockFreqHz: Float = 700.0
    @Published var sidetonePresetHz: Float = 700.0
    @Published var waterfallColorMap: WaterfallColorMapOption = .phosphorThermal
    @Published var estimatedWpm: Float = 20.0
    @Published var snrDb: Float = 0.0
    @Published var squelchDb: Float = 14.5
    @Published var isRxKeyDown: Bool = false
    @Published var isSignalLocked: Bool = false
    @Published var autoScrollChat: Bool = true

    // Ephemeral RAM-Only Session Chat-Room Transcript
    @Published var chatMessages: [ChatMessageModel] = []
    @Published var chatExportToast: String = ""

    // Workspace Pane Visibility & Self-Healing Telemetry
    @Published var isQsoLoggerVisible: Bool = true
    @Published var watchdogStatusToast: String = ""
    @Published var watchdogRecoveries: Int = 0

    // TX Compose & Keyer Presence Gate State (Inline Bottom TX Bar + SAIT)
    @Published var isTxPaneOpen: Bool = false
    @Published var txFocusTrigger: Int = 0
    @Published var txMode: TxModeOption = .sendOnEnter
    @Published var saitEnabled: Bool = false
    @Published var txWpm: Float = 20.0
    @Published var farnsworthWpm: Float = 0.0  // 0 = disabled
    @Published var txSyncToRx: Bool = true
    @Published var sidetoneVolume: Float = 0.28
    @Published var isTxTransmitting: Bool = false
    @Published var isTxKeyDown: Bool = false
    @Published var txQueueItems: [TxQueueItemModel] = []

    // Keyer Registry & Hardware Presence Gate
    @Published var keyerProfiles: [KeyerProfileModel] = []
    @Published var selectedKeyerProfileID: String = "kilocw_native"
    @Published var serialPorts: [SerialPortInfo] = []
    @Published var selectedSerialPort: String = ""
    @Published var keyerPresenceGateEnabled: Bool = true
    @Published var isSimulatedKiloCwKeyer: Bool = false
    @Published var isKeyerConnected: Bool = false
    @Published var isTextTxUnlocked: Bool = false
    @Published var keyerProfileName: String = "Manual Key Mode (No USB Keyer)"
    @Published var keyerFirmwareBanner: String = ""
    @Published var keyerIsKiloCwNative: Bool = false
    @Published var serialStatusMessage: String = ""

    // QSO Logger State (ADIF 3.1.4 + <NOTES>)
    @Published var utcDate: String = ""
    @Published var utcTime: String = ""
    @Published var qsoTimeOn: String = ""
    @Published var stickyFreqMhz: String = "7.030" {
        didSet {
            updateDerivedBand()
            stickyFreqMhz.withCString { kilocw_set_operating_freq_mhz(handle, $0) }
        }
    }
    @Published var derivedBand: String = "40m"
    @Published var callsignInput: String = ""
    @Published var rstRcvdInput: String = "599"
    @Published var rstSentInput: String = "599"
    @Published var stickyContestId: String = ""
    @Published var logGroupMode: QsoGroupMode = .date
    @Published var notesInput: String = ""
    @Published var qsoCount: Int = 0
    @Published var recentQsos: [QsoRecordModel] = []
    @Published var qsoFocusCallsignTrigger: Int = 0
    @Published var logFilePath: String = ""
    @Published var logToastMessage: String = ""

    // Settings & OrdnanceOS Team Sync Scaffold
    @Published var showSettingsSheet: Bool = false
    @Published var myCallsign: String = ""
    @Published var myGridSquare: String = ""
    @Published var ordnanceSyncEnabled: Bool = false
    @Published var ordnanceEndpointUrl: String = "https://ordnance.local:8443/api/v1/cw"
    @Published var ordnanceNodeCallsign: String = ""
    @Published var ordnanceTeamChannel: String = "CW-OPS"
    @Published var ordnanceSyncStatus: String = "Sync disabled"

    // Scratch buffers reused on 60 Hz UI poll
    private var wfScratch = [Float](repeating: -100.0, count: 32 * Int(KILOCW_WATERFALL_BINS))
    private var txItemScratch = [KiloCWTxItem](repeating: KiloCWTxItem(), count: 64)
    private var chatScratch = [KiloCWChatMessage](repeating: KiloCWChatMessage(), count: 256)
    private var fallbackTestAudioBuf = [Float](repeating: 0.0, count: 800)
    private var previousExternalLineIn: Bool = false
    private var previousDeviceIDs = Set<AudioDeviceID>()

    private var uiTimer: Timer?
    private var utcTimer: Timer?
    private var watchdogTimer: Timer?
    private var userManuallyStoppedAudio: Bool = false
    private var userManuallySelectedDevice: Bool = false
    private var serialWatchdogTick: Int = 0

    init() {
        guard let ptr = kilocw_create(48000) else {
            fatalError("Failed to initialize libkilocw_core engine")
        }
        self.handle = ptr
        audioManager.attach(engineHandle: ptr)

        loadPersistedSettings()
        loadKeyerProfiles()

        // Default persistent ADIF 3.1.4 logbook path: ~/Documents/KiloCW/kilocw_log.adi
        if logFilePath.isEmpty {
            let docs = FileManager.default.urls(for: .documentDirectory, in: .userDomainMask).first
                ?? URL(fileURLWithPath: NSHomeDirectory()).appendingPathComponent("Documents")
            logFilePath = docs
                .appendingPathComponent("KiloCW", isDirectory: true)
                .appendingPathComponent("kilocw_log.adi")
                .path
        }
        _ = logFilePath.withCString { kilocw_set_log_path(handle, $0) }
        stickyFreqMhz.withCString { kilocw_set_operating_freq_mhz(handle, $0) }

        refreshAudioDevices()
        refreshSerialPortsAndAutoProbe()
        updateDerivedBand()
        refreshUtcClock()
        reloadQsoState()
        refreshKeyerStatus()
        applyOrdnanceConfig()

        // Live CoreAudio & IOKit USB hot-plug listeners
        audioManager.startDeviceChangeMonitoring { [weak self] in
            Task { @MainActor in
                self?.refreshAudioDevices(autoRouteKiloCw: true)
            }
        }
        serialMonitor.start { [weak self] in
            Task { @MainActor in
                self?.handleUsbSerialHotPlug()
            }
        }

        // Start sidetone audio output immediately (renders silence when idle)
        outputAudioActive = audioManager.startOutput()

        // Zero-Click Priority Audio Auto-Start on Launch:
        // Immediately start live CoreAudio capture on the highest-priority detected input
        // so the waterfall, vertical audio strip, and CW decoder run with zero button clicks!
        if selectedDeviceID != 0 {
            startAudioInput(autoStarted: true)
        }

        uiTimer = Timer.scheduledTimer(withTimeInterval: 1.0 / 60.0, repeats: true) { [weak self] _ in
            Task { @MainActor in
                self?.pollEngine()
            }
        }
        if let t = uiTimer {
            RunLoop.main.add(t, forMode: .common)
        }

        utcTimer = Timer.scheduledTimer(withTimeInterval: 1.0, repeats: true) { [weak self] _ in
            Task { @MainActor in
                self?.refreshUtcClock()
            }
        }
        if let t = utcTimer {
            RunLoop.main.add(t, forMode: .common)
        }

        // Self-Healing Watchdog Timer (250 ms):
        //   - Detects stalled CoreAudio input callbacks within 500 ms & seamlessly re-binds/restarts
        //   - Monitors USB serial keyer health & automatically reconnects on RF/cable drop
        watchdogTimer = Timer.scheduledTimer(withTimeInterval: 0.25, repeats: true) { [weak self] _ in
            Task { @MainActor in
                self?.runSelfHealingWatchdog()
            }
        }
        if let t = watchdogTimer {
            RunLoop.main.add(t, forMode: .common)
        }
    }

    deinit {
        uiTimer?.invalidate()
        utcTimer?.invalidate()
        watchdogTimer?.invalidate()
        serialMonitor.stop()
        audioManager.stopDeviceChangeMonitoring()
        audioManager.stopInput()
        audioManager.stopOutput()
        // Ephemeral chat buffer is wiped strictly in RAM on destroy
        kilocw_clear_chat(handle)
        kilocw_destroy(handle)
    }

    // MARK: - Settings Persistence (Station / Audio / Keyer / OrdnanceOS — NEVER Chat Logs)

    private func loadPersistedSettings() {
        let d = UserDefaults.standard
        if d.object(forKey: "kilocw.defaultSidetoneHz") != nil {
            let hz = d.float(forKey: "kilocw.defaultSidetoneHz")
            sidetonePresetHz = min(max(hz, KILOCW_WATERFALL_MIN_HZ), KILOCW_WATERFALL_MAX_HZ)
            lockFreqHz = sidetonePresetHz
            kilocw_set_lock_frequency(handle, lockFreqHz)
            kilocw_set_sidetone_frequency(handle, lockFreqHz)
        }
        if d.object(forKey: "kilocw.squelchDb") != nil {
            squelchDb = d.float(forKey: "kilocw.squelchDb")
            kilocw_set_squelch_db(handle, squelchDb)
        }
        if let cm = WaterfallColorMapOption(rawValue: d.integer(forKey: "kilocw.colorMap")) {
            waterfallColorMap = cm
        }
        if d.object(forKey: "kilocw.presenceGate") != nil {
            keyerPresenceGateEnabled = d.bool(forKey: "kilocw.presenceGate")
            kilocw_set_keyer_presence_gate(handle, keyerPresenceGateEnabled)
        }
        if d.object(forKey: "kilocw.farnsworthWpm") != nil {
            farnsworthWpm = d.float(forKey: "kilocw.farnsworthWpm")
            kilocw_set_farnsworth_wpm(handle, farnsworthWpm)
        }
        if let call = d.string(forKey: "kilocw.myCallsign") { myCallsign = call }
        if let grid = d.string(forKey: "kilocw.myGridSquare") { myGridSquare = grid }
        if let path = d.string(forKey: "kilocw.logPath"), !path.isEmpty { logFilePath = path }
        ordnanceSyncEnabled = d.bool(forKey: "kilocw.ordnance.enabled")
        if let ep = d.string(forKey: "kilocw.ordnance.endpoint"), !ep.isEmpty { ordnanceEndpointUrl = ep }
        if let node = d.string(forKey: "kilocw.ordnance.nodeCall") { ordnanceNodeCallsign = node }
        if let ch = d.string(forKey: "kilocw.ordnance.channel"), !ch.isEmpty { ordnanceTeamChannel = ch }
    }

    func saveSettings() {
        let d = UserDefaults.standard
        d.set(sidetonePresetHz, forKey: "kilocw.defaultSidetoneHz")
        d.set(squelchDb, forKey: "kilocw.squelchDb")
        d.set(waterfallColorMap.rawValue, forKey: "kilocw.colorMap")
        d.set(keyerPresenceGateEnabled, forKey: "kilocw.presenceGate")
        d.set(farnsworthWpm, forKey: "kilocw.farnsworthWpm")
        d.set(myCallsign.uppercased(), forKey: "kilocw.myCallsign")
        d.set(myGridSquare.uppercased(), forKey: "kilocw.myGridSquare")
        d.set(logFilePath, forKey: "kilocw.logPath")
        d.set(ordnanceSyncEnabled, forKey: "kilocw.ordnance.enabled")
        d.set(ordnanceEndpointUrl, forKey: "kilocw.ordnance.endpoint")
        d.set(ordnanceNodeCallsign.uppercased(), forKey: "kilocw.ordnance.nodeCall")
        d.set(ordnanceTeamChannel, forKey: "kilocw.ordnance.channel")

        kilocw_set_keyer_presence_gate(handle, keyerPresenceGateEnabled)
        kilocw_set_farnsworth_wpm(handle, farnsworthWpm)
        if !logFilePath.isEmpty {
            _ = logFilePath.withCString { kilocw_set_log_path(handle, $0) }
            reloadQsoState()
        }
        applyOrdnanceConfig()
        refreshKeyerStatus()
    }

    func applyOrdnanceConfig() {
        var cfg = KiloCWOrdnanceConfig()
        cfg.enabled = ordnanceSyncEnabled
        writeCString(ordnanceEndpointUrl, to: &cfg.endpoint_url)
        writeCString(ordnanceNodeCallsign.isEmpty ? myCallsign : ordnanceNodeCallsign, to: &cfg.node_callsign)
        writeCString(ordnanceTeamChannel, to: &cfg.team_channel)
        kilocw_configure_ordnance_sync(handle, &cfg)
        refreshOrdnanceStatus()
    }

    func testOrdnanceSync() {
        applyOrdnanceConfig()
        _ = kilocw_test_ordnance_sync(handle)
        refreshOrdnanceStatus()
    }

    private func refreshOrdnanceStatus() {
        var buf = [CChar](repeating: 0, count: 256)
        _ = kilocw_get_ordnance_sync_status(handle, &buf, buf.count)
        ordnanceSyncStatus = String(cString: buf)
    }

    // MARK: - Smart Audio Detection, Built-In Fallback & Speaker Monitor (Type A / B / C)

    func refreshAudioDevices(autoRouteKiloCw: Bool = true) {
        let devs = CoreAudioManager.listInputDevices()
        let newIDs = Set(devs.map(\.deviceID))
        let newlyArrivedIDs = newIDs.subtracting(previousDeviceIDs)
        let hadDevicesBefore = !previousDeviceIDs.isEmpty
        previousDeviceIDs = newIDs
        inputDevices = devs

        guard !devs.isEmpty else {
            selectedDeviceID = 0
            activeAudioSourceClass = .unknown
            activeAudioBadgeLabel = "NO INPUT"
            return
        }

        // 1. Always re-evaluate strict 5-tier priority chain on hot-plug arrival or startup:
        //    P1 KiloCW Hub -> P2 Supported 3rd-Party Rig Interface -> P3 Generic USB -> P4 3.5mm Line-In -> P5 Built-In Mic
        if autoRouteKiloCw, let topPriority = CoreAudioManager.preferredFallbackDevice(from: devs) {
            let currentDev = devs.first(where: { $0.deviceID == selectedDeviceID })
            let shouldPromote = (selectedDeviceID == 0) ||
                (currentDev == nil) ||
                (!userManuallySelectedDevice && topPriority.deviceID != selectedDeviceID) ||
                (hadDevicesBefore && newlyArrivedIDs.contains(topPriority.deviceID) &&
                    topPriority.priorityRank < (currentDev?.priorityRank ?? 99))

            if shouldPromote {
                selectAudioDevice(topPriority.deviceID, applyMonitorDefault: true, userInitiated: false)
                if !isAudioRunning && !userManuallyStoppedAudio && !isTestSignalOn {
                    startAudioInput(autoStarted: true)
                }
                return
            }
        }

        // 2. Current device still present: detect 3.5mm TRRS jack insertion/removal on same built-in device
        if let cur = devs.first(where: { $0.deviceID == selectedDeviceID }) {
            let jackChanged = (cur.isExternalLineIn != previousExternalLineIn)
            updateActiveAudioMetadata(for: cur)
            if jackChanged {
                applyDefaultMonitorPolicy(for: cur)
            }
        }
    }

    private func runSelfHealingWatchdog() {
        // 1. Audio Stream Watchdog: detect stalled CoreAudio callbacks within 500 ms and seamlessly recover
        if isAudioRunning && !isTestSignalOn && kilocw_check_audio_stall(handle, 500) {
            kilocw_record_audio_recovery(handle)
            watchdogRecoveries = Int(kilocw_get_watchdog_recoveries(handle))
            audioManager.stopInput()
            isAudioRunning = false
            refreshAudioDevices(autoRouteKiloCw: true)
            if selectedDeviceID != 0 {
                startAudioInput(autoStarted: true)
            }
            showWatchdogToast("Self-healed stalled audio stream (#\(watchdogRecoveries))")
        }

        // 2. Serial Keyer Watchdog (every ~1.5 s): auto-reconnect dropped USB keyer without crashing
        serialWatchdogTick += 1
        if serialWatchdogTick >= 6 {
            serialWatchdogTick = 0
            if !isSimulatedKiloCwKeyer && (isKeyerConnected || !selectedSerialPort.isEmpty) {
                let wasConnected = isKeyerConnected
                let ok = kilocw_serial_health_check(handle)
                refreshKeyerStatus()
                if wasConnected && !ok {
                    showWatchdogToast("USB Keyer dropped — polling for reconnect…")
                } else if !wasConnected && ok {
                    showWatchdogToast("USB Keyer reconnected & verified")
                }
            }
        }
    }

    private func showWatchdogToast(_ msg: String) {
        watchdogStatusToast = msg
        DispatchQueue.main.asyncAfter(deadline: .now() + 3.5) { [weak self] in
            if self?.watchdogStatusToast == msg {
                self?.watchdogStatusToast = ""
            }
        }
    }

    private func updateActiveAudioMetadata(for dev: AudioInputDevice) {
        previousExternalLineIn = dev.isExternalLineIn
        if isSimulatedKiloCwKeyer {
            activeAudioSourceClass = .kiloCwHardware
            activeAudioBadgeLabel = AudioSourceClass.kiloCwHardware.shortBadge
        } else {
            activeAudioSourceClass = dev.sourceClass
            activeAudioBadgeLabel = dev.activeBadgeLabel
        }
    }

    /// Smart Speaker Monitor default policy:
    /// - Internal laptop microphone -> defaults OFF (prevents acoustic room feedback; user can still override)
    /// - 3.5mm external line-in / external mic, USB rig audio, or KiloCW TRS-USB -> defaults ON
    private func applyDefaultMonitorPolicy(for dev: AudioInputDevice) {
        let shouldMonitor = !dev.isInternalLaptopMic
        setSpeakerMonitorEnabled(shouldMonitor)
    }

    func setSpeakerMonitorEnabled(_ enabled: Bool) {
        isSpeakerMonitorOn = enabled
        kilocw_set_speaker_monitor_enabled(handle, enabled)
        if enabled && !outputAudioActive {
            outputAudioActive = audioManager.startOutput()
        }
    }

    func toggleSpeakerMonitor() {
        setSpeakerMonitorEnabled(!isSpeakerMonitorOn)
    }

    func setSpeakerMonitorVolume(_ vol: Float) {
        let clamped = min(max(vol, 0.0), 1.0)
        speakerMonitorVolume = clamped
        kilocw_set_speaker_monitor_volume(handle, clamped)
    }

    func bindPairedAudioInput(hint: String) {
        guard !hint.isEmpty else { return }
        refreshAudioDevices(autoRouteKiloCw: false)
        if let matched = inputDevices.first(where: {
            $0.name.localizedCaseInsensitiveContains(hint) || $0.uid.localizedCaseInsensitiveContains(hint)
        }) {
            selectAudioDevice(matched.deviceID, applyMonitorDefault: true)
        }
    }

    func startAudioInput(autoStarted: Bool = false) {
        if isTestSignalOn {
            setTestSignal(false)
        }
        if selectedDeviceID == 0 {
            refreshAudioDevices(autoRouteKiloCw: true)
        }
        if isSpeakerMonitorOn && !outputAudioActive {
            outputAudioActive = audioManager.startOutput()
        }
        switch audioManager.startInput(deviceID: selectedDeviceID) {
        case .success:
            isAudioRunning = true
            userManuallyStoppedAudio = false
            audioStatusMessage = ""
            kilocw_mark_audio_stream_started(handle)
        case .failure(let err):
            isAudioRunning = false
            if !autoStarted {
                audioStatusMessage = "Audio error: \(err.localizedDescription)"
            }
        }
    }

    func toggleAudioInput() {
        if isAudioRunning {
            audioManager.stopInput()
            isAudioRunning = false
            userManuallyStoppedAudio = true
            audioStatusMessage = ""
        } else {
            userManuallyStoppedAudio = false
            startAudioInput(autoStarted: false)
        }
    }

    func selectAudioDevice(_ devID: AudioDeviceID, applyMonitorDefault: Bool = true, userInitiated: Bool = true) {
        if userInitiated {
            userManuallySelectedDevice = true
        }
        selectedDeviceID = devID
        if let dev = inputDevices.first(where: { $0.deviceID == devID }) {
            updateActiveAudioMetadata(for: dev)
            if applyMonitorDefault {
                applyDefaultMonitorPolicy(for: dev)
            }
        }
        if isAudioRunning {
            audioManager.stopInput()
            switch audioManager.startInput(deviceID: devID) {
            case .success:
                isAudioRunning = true
                audioStatusMessage = ""
                kilocw_mark_audio_stream_started(handle)
            case .failure(let err):
                isAudioRunning = false
                audioStatusMessage = "Audio error: \(err.localizedDescription)"
            }
        }
    }

    // MARK: - Built-in Test Signal (700 Hz or 200 Hz offline verification)

    func setTestSignal(_ enabled: Bool) {
        isTestSignalOn = enabled
        if enabled {
            configureTestSignalPitch(testSignalFreqHz)
        }
        kilocw_set_test_signal_enabled(handle, enabled)
        if enabled && !outputAudioActive {
            outputAudioActive = audioManager.startOutput()
        }
    }

    func toggleTestSignal() {
        setTestSignal(!isTestSignalOn)
    }

    func configureTestSignalPitch(_ hz: Float) {
        testSignalFreqHz = min(max(hz, KILOCW_WATERFALL_MIN_HZ), KILOCW_WATERFALL_MAX_HZ)
        "CQ CQ DE KD8UFZ KD8UFZ K   ".withCString { msg in
            kilocw_configure_test_signal(handle, testSignalFreqHz, 20.0, msg)
        }
    }

    // MARK: - Waterfall & Decoder Control (200 - 1,200 Hz)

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

    func clearChat() {
        kilocw_clear_chat(handle)
        chatMessages = []
    }

    func exportChatPdf() {
        if let msg = PdfTranscriptExporter.export(
            messages: chatMessages,
            recentQsos: recentQsos,
            utcDate: utcDate,
            stationCallsign: myCallsign,
            gridSquare: myGridSquare,
            freqMhz: stickyFreqMhz,
            band: derivedBand,
            lockHz: lockFreqHz
        ) {
            chatExportToast = msg
            DispatchQueue.main.asyncAfter(deadline: .now() + 3.5) { [weak self] in
                if self?.chatExportToast == msg {
                    self?.chatExportToast = ""
                }
            }
        }
    }

    // MARK: - TX Compose, Keyer Presence Gate & Dual-Stage Esc

    func toggleTxPane() {
        isTxPaneOpen.toggle()
        if isTxPaneOpen && isTextTxUnlocked {
            txFocusTrigger += 1
        }
    }

    /// Dual-stage Esc behavior:
    ///   - Stage 1 (when TX compose pane is open): immediately closes/hides the TX pane
    ///     and returns focus to the main window while allowing any active FIFO TX to continue draining.
    ///   - Stage 2 (when TX compose pane is already closed and TX is active): immediately halts/aborts
    ///     all active transmission, flushes remaining FIFO queue, and sends key-up / buffer-clear to keyer.
    func handleEscapeKey() -> Bool {
        if isTxPaneOpen {
            isTxPaneOpen = false
            NSApp.keyWindow?.makeFirstResponder(nil)
            return true
        }
        if isTxTransmitting {
            abortTx()
            return true
        }
        return false
    }

    func setTxMode(_ mode: TxModeOption) {
        txMode = mode
        saitEnabled = (mode == .sendAsYouType)
        kilocw_set_tx_mode(handle, Int32(mode.rawValue))
    }

    func setSaitEnabled(_ enabled: Bool) {
        saitEnabled = enabled
        let mode: TxModeOption = enabled ? .sendAsYouType : .sendOnEnter
        txMode = mode
        kilocw_set_tx_mode(handle, Int32(mode.rawValue))
    }

    func toggleQsoLogger() {
        isQsoLoggerVisible.toggle()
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
        guard isTextTxUnlocked else { return }
        let trimmed = text.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !trimmed.isEmpty else { return }
        if !outputAudioActive {
            outputAudioActive = audioManager.startOutput()
        }
        _ = trimmed.withCString { kilocw_tx_enqueue_line(handle, $0) }
        refreshTxQueueSnapshot()
    }

    func sendLiveTxChar(_ ch: Character) {
        guard isTextTxUnlocked else { return }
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

    // MARK: - Keyer Device Registry, USB Hot-Plug & Simulated Keyer

    private func loadKeyerProfiles() {
        var raw = [KiloCWKeyerProfile](repeating: KiloCWKeyerProfile(), count: 16)
        let n = Int(kilocw_get_keyer_profiles(handle, &raw, raw.count))
        var list: [KeyerProfileModel] = []
        for i in 0..<n {
            let p = raw[i]
            list.append(KeyerProfileModel(
                id: readCString(p.id),
                displayName: readCString(p.display_name),
                protocolCode: p.protocol,
                baudRate: p.baud_rate,
                usbVid: p.usb_vid,
                usbPid: p.usb_pid,
                hasIntegratedTrsAudio: p.has_integrated_trs_audio,
                pairedAudioHint: readCString(p.paired_audio_hint)
            ))
        }
        keyerProfiles = list
    }

    func setSimulatedKiloCwKeyer(_ enabled: Bool) {
        isSimulatedKiloCwKeyer = enabled
        kilocw_set_simulated_kilocw_keyer(handle, enabled)
        refreshKeyerStatus()
        if enabled {
            activeAudioSourceClass = .kiloCwHardware
            activeAudioBadgeLabel = AudioSourceClass.kiloCwHardware.shortBadge
            serialStatusMessage = "KiloCW Keyer: Connected (Simulated)"
        } else {
            refreshAudioDevices(autoRouteKiloCw: true)
            serialStatusMessage = isKeyerConnected ? serialStatusMessage : "Manual Key Mode"
        }
    }

    func toggleSimulatedKiloCwKeyer() {
        setSimulatedKiloCwKeyer(!isSimulatedKiloCwKeyer)
    }

    func setKeyerPresenceGate(_ enabled: Bool) {
        keyerPresenceGateEnabled = enabled
        kilocw_set_keyer_presence_gate(handle, enabled)
        saveSettings()
    }

    func refreshSerialPortsAndAutoProbe() {
        serialPorts = SerialPortEnumerator.listPorts()
        if selectedSerialPort.isEmpty || !serialPorts.contains(where: { $0.path == selectedSerialPort }) {
            selectedSerialPort = serialPorts.first?.path ?? ""
        }

        // Auto-probe connected USB devices against Keyer Registry (prioritizes KiloCW Hardware Keyer)
        if !kilocw_is_serial_keyer_open(handle) {
            for port in serialPorts where port.usbVendorID != 0 || port.productName.localizedCaseInsensitiveContains("kilocw") {
                let ok = port.path.withCString { pathPtr in
                    port.productName.withCString { prodPtr in
                        kilocw_auto_connect_usb_keyer(handle, pathPtr, port.usbVendorID, port.usbProductID, prodPtr)
                    }
                }
                if ok {
                    selectedSerialPort = port.path
                    refreshKeyerStatus()
                    if keyerIsKiloCwNative {
                        refreshAudioDevices(autoRouteKiloCw: true)
                    } else if let hint = keyerProfiles.first(where: { $0.id == selectedKeyerProfileID })?.pairedAudioHint {
                        bindPairedAudioInput(hint: hint)
                    }
                    break
                }
            }
        }
        refreshKeyerStatus()
    }

    private func handleUsbSerialHotPlug() {
        let currentPorts = SerialPortEnumerator.listPorts()
        serialPorts = currentPorts

        // If active serial port was unplugged, cleanly disconnect & engage presence gate
        if kilocw_is_serial_keyer_open(handle) {
            let status = kilocw_get_keyer_status(handle)
            let activePath = readCString(status.device_path)
            if !activePath.isEmpty && !currentPorts.contains(where: { $0.path == activePath }) {
                kilocw_close_serial_keyer(handle)
                serialStatusMessage = "USB Keyer unplugged — Manual Key Mode"
                refreshKeyerStatus()
                refreshAudioDevices(autoRouteKiloCw: true)
                return
            }
        }

        refreshSerialPortsAndAutoProbe()
    }

    func toggleConnectSelectedKeyer() {
        if kilocw_is_serial_keyer_open(handle) {
            kilocw_close_serial_keyer(handle)
            serialStatusMessage = "Disconnected"
            refreshKeyerStatus()
            refreshAudioDevices(autoRouteKiloCw: true)
            return
        }

        guard !selectedSerialPort.isEmpty else {
            serialStatusMessage = "No /dev/cu.* port selected"
            return
        }

        let ok = selectedSerialPort.withCString { pathPtr in
            selectedKeyerProfileID.withCString { profPtr in
                kilocw_connect_keyer_profile(handle, pathPtr, profPtr)
            }
        }
        refreshKeyerStatus()
        if ok {
            serialStatusMessage = "Connected: \(keyerProfileName)"
            if keyerIsKiloCwNative {
                refreshAudioDevices(autoRouteKiloCw: true)
            } else if let prof = keyerProfiles.first(where: { $0.id == selectedKeyerProfileID }) {
                bindPairedAudioInput(hint: prof.pairedAudioHint)
            }
        } else {
            var errBuf = [CChar](repeating: 0, count: 256)
            _ = kilocw_get_serial_keyer_error(handle, &errBuf, errBuf.count)
            serialStatusMessage = String(cString: errBuf)
        }
    }

    private func refreshKeyerStatus() {
        let st = kilocw_get_keyer_status(handle)
        isKeyerConnected = st.connected
        isSimulatedKiloCwKeyer = st.simulated
        keyerPresenceGateEnabled = st.presence_gate_enabled
        isTextTxUnlocked = st.text_tx_unlocked
        keyerProfileName = readCString(st.profile_name)
        keyerFirmwareBanner = readCString(st.firmware_banner)
        keyerIsKiloCwNative = (st.protocol == 1 || st.protocol == 4)
        let pid = readCString(st.profile_id)
        if !pid.isEmpty {
            selectedKeyerProfileID = pid
        }
        if keyerIsKiloCwNative && st.connected {
            activeAudioSourceClass = .kiloCwHardware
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

    // MARK: - ADIF 3.1.4 QSO Logging & Export (auto-attaches chat transcript to <NOTES>)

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
        writeCString(stickyContestId.trimmingCharacters(in: .whitespacesAndNewlines).uppercased(), to: &rec.contest_id)
        writeCString(notesInput.trimmingCharacters(in: .whitespacesAndNewlines), to: &rec.comment)
        // Leave rec.notes empty so core engine automatically embeds the active RX/TX chat transcript into ADIF <NOTES>

        if kilocw_log_qso(handle, &rec) {
            callsignInput = ""
            notesInput = ""
            rstRcvdInput = "599"
            rstSentInput = "599"
            qsoTimeOn = ""
            reloadQsoState()
            refreshOrdnanceStatus()
            qsoFocusCallsignTrigger += 1
            showLogToast("Logged \(call) + transcript (<NOTES>)")
        } else {
            showLogToast("Failed writing ADIF log")
        }
    }

    var loggedContestIDs: [String] {
        let ids = Set(recentQsos.map { $0.contestId.trimmingCharacters(in: .whitespaces) }.filter { !$0.isEmpty })
        return ids.sorted()
    }

    func exportAdifPanel() {
        let panel = NSSavePanel()
        panel.title = "Export All QSOs (ADIF 3.1.4)"
        panel.nameFieldStringValue = "kilocw_all_\(utcDate.isEmpty ? "log" : utcDate).adi"
        panel.canCreateDirectories = true
        if let adiType = UTType(filenameExtension: "adi") {
            panel.allowedContentTypes = [adiType]
        }

        if panel.runModal() == .OK, let url = panel.url {
            let ok = url.path.withCString { kilocw_export_adif(handle, $0) }
            showLogToast(ok ? "Exported \(qsoCount) QSO(s) to \(url.lastPathComponent)" : "ADIF export failed")
        }
    }

    func exportAdifByContestPanel(contestId: String) {
        let clean = contestId.trimmingCharacters(in: .whitespacesAndNewlines).uppercased()
        guard !clean.isEmpty else { return }
        let panel = NSSavePanel()
        panel.title = "Export Contest \(clean) (ADIF 3.1.4)"
        panel.nameFieldStringValue = "kilocw_\(clean)_\(utcDate.isEmpty ? "log" : utcDate).adi"
        panel.canCreateDirectories = true
        if let adiType = UTType(filenameExtension: "adi") {
            panel.allowedContentTypes = [adiType]
        }

        if panel.runModal() == .OK, let url = panel.url {
            let ok = url.path.withCString { pathPtr in
                clean.withCString { cPtr in
                    kilocw_export_adif_by_contest(handle, pathPtr, cPtr)
                }
            }
            showLogToast(ok ? "Exported \(clean) QSOs to \(url.lastPathComponent)" : "Contest export failed")
        }
    }

    func exportAdifByDateRangePanel(startDate: Date, endDate: Date) {
        let fmt = DateFormatter()
        fmt.timeZone = TimeZone(secondsFromGMT: 0)
        fmt.dateFormat = "yyyyMMdd"
        let sStr = fmt.string(from: min(startDate, endDate))
        let eStr = fmt.string(from: max(startDate, endDate))

        let panel = NSSavePanel()
        panel.title = "Export QSOs \(sStr)–\(eStr) UTC (ADIF 3.1.4)"
        panel.nameFieldStringValue = "kilocw_\(sStr)_\(eStr).adi"
        panel.canCreateDirectories = true
        if let adiType = UTType(filenameExtension: "adi") {
            panel.allowedContentTypes = [adiType]
        }

        if panel.runModal() == .OK, let url = panel.url {
            let ok = url.path.withCString { pathPtr in
                sStr.withCString { sPtr in
                    eStr.withCString { ePtr in
                        kilocw_export_adif_by_date_range(handle, pathPtr, sPtr, ePtr)
                    }
                }
            }
            showLogToast(ok ? "Exported \(sStr)–\(eStr) to \(url.lastPathComponent)" : "Date range export failed")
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
        var raw = [KiloCWQsoRecord](repeating: KiloCWQsoRecord(), count: 250)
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
                contestId: readCString(r.contest_id),
                comment: readCString(r.comment),
                notes: readCString(r.notes)
            ))
        }
        recentQsos = list
    }

    // MARK: - 60 Hz Engine Poll

    private func pollEngine() {
        if !outputAudioActive && (isTestSignalOn || isTxTransmitting) {
            kilocw_render_tx_audio(handle, &fallbackTestAudioBuf, fallbackTestAudioBuf.count, 48000)
        }

        let wfCount = Int(kilocw_drain_waterfall_rows(handle, &wfScratch, 32))
        if wfCount > 0 {
            waterfallBuffer.push(flatRows: wfScratch, count: wfCount)
        }

        // Update ephemeral chat-room messages
        let chatCount = Int(kilocw_get_chat_messages(handle, &chatScratch, chatScratch.count))
        var nextChat: [ChatMessageModel] = []
        nextChat.reserveCapacity(chatCount)
        for i in 0..<chatCount {
            let m = chatScratch[i]
            nextChat.append(ChatMessageModel(
                id: m.id,
                isTx: m.direction == 1,
                utcTime: readCString(m.utc_time),
                freqMhz: readCString(m.freq_mhz),
                band: readCString(m.band),
                text: readCString(m.text)
            ))
        }
        if nextChat != chatMessages {
            chatMessages = nextChat
        }

        let m = kilocw_get_audio_metrics(handle)
        rmsDb = m.rms_db
        peakDb = m.peak_db
        rmsLinear = m.rms
        peakLinear = m.peak
        isClipping = m.clipping

        let t = kilocw_get_telemetry(handle)
        estimatedWpm = t.estimated_wpm
        snrDb = t.snr_db
        isRxKeyDown = t.key_down
        isSignalLocked = t.signal_locked

        isTxTransmitting = kilocw_tx_is_transmitting(handle)
        isTxKeyDown = kilocw_tx_is_key_down(handle)
        isSpeakerMonitorTxMuted = kilocw_is_speaker_monitor_muted_by_tx(handle)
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
