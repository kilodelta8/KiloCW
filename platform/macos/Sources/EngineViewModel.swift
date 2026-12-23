//---------------------------------------------
// @file: platform/macos/Sources/EngineViewModel.swift
// @author: John Durham (KD8UFZ)
// @date: 2026-12-23
// @description: MainActor SwiftUI ViewModel bridging libkilocw_core, CoreAudio input/output routing, IOKit keyer hot-plug, isolated 15 Hz telemetry, and ADIF 3.1.4 logging.
// @andMore: Isolates 15 Hz meter/SNR/WPM telemetry into TelemetryViewModel so chat bubbles, logger, and settings never rebuild on timer ticks.
// @license: SPDX-License-Identifier: GPL-3.0-or-later
//---------------------------------------------

import AVFoundation
import AppKit
import Combine
import CoreAudio
import Foundation
import SwiftUI
import UniformTypeIdentifiers

/// @brief Transmit dispatch modes selectable in `InlineBottomTxBar` and bridged to `kilocw_set_tx_mode`.
enum TxModeOption: Int, CaseIterable, Identifiable {
    /// @brief Buffers typed text until Enter, stacking lines into a sequential FIFO transmit queue.
    case sendOnEnter = 0
    /// @brief SAIT ("Send As I Text"): streams each keystroke live to the CW keyer as it is typed.
    case sendAsYouType = 1

    /// @brief Stable `Identifiable` key backed by the C ABI raw integer value.
    var id: Int { rawValue }
    /// @brief Human-readable label for UI pickers.
    var label: String {
        switch self {
        case .sendOnEnter: return "Send on Enter"
        case .sendAsYouType: return "Send As You Type"
        }
    }
}

/// @brief Operator-selectable Metal spectrogram color palettes matching `cw_colormap()` in `Waterfall.metal`.
enum WaterfallColorMapOption: Int, CaseIterable, Identifiable {
    /// @brief Default 5-stop obsidian -> navy -> cyan -> amber -> white-gold ramp.
    case phosphorThermal = 0
    /// @brief 4-stop deep navy -> cyan -> ice-white night palette.
    case nightCyan = 1
    /// @brief 4-stop classic CRT monochrome green phosphor palette.
    case monochromeGreen = 2
    /// @brief 4-stop warm amber monochrome phosphor palette.
    case amberClassic = 3

    /// @brief Stable `Identifiable` key matching the float palette index uniform uploaded to Metal.
    var id: Int { rawValue }
    /// @brief Display name shown in the Settings Audio & Waterfall tab.
    var label: String {
        switch self {
        case .phosphorThermal: return "Phosphor Thermal"
        case .nightCyan: return "Night Cyan"
        case .monochromeGreen: return "Monochrome Green"
        case .amberClassic: return "Amber Classic"
        }
    }
}

/// @brief Swift model mirroring a registered USB keyer hardware profile from `libkilocw_core`.
struct KeyerProfileModel: Identifiable, Hashable {
    /// @brief Stable profile identifier string (e.g., `"kilocw_native"`).
    let id: String
    /// @brief Operator-facing hardware profile name.
    let displayName: String
    /// @brief C ABI protocol identifier (e.g., KiloCW native vs WinKeyer vs DTR/RTS).
    let protocolCode: Int32
    /// @brief Serial UART baud rate required by this keyer profile.
    let baudRate: Int32
    /// @brief Expected USB Vendor ID (`0` if wildcard).
    let usbVid: UInt16
    /// @brief Expected USB Product ID (`0` if wildcard).
    let usbPid: UInt16
    /// @brief `true` if the keyer integrates TRS-USB receiver audio alongside serial keying.
    let hasIntegratedTrsAudio: Bool
    /// @brief Case-insensitive substring hint used to auto-bind a companion CoreAudio input device.
    let pairedAudioHint: String
}

/// @brief Immutable UI snapshot of a single item in the C++ TX FIFO transmit queue.
struct TxQueueItemModel: Identifiable, Equatable {
    /// @brief Unique monotonic queue item identifier assigned by `libkilocw_core`.
    let id: UInt64
    /// @brief Queue lifecycle state: `0` = Queued, `1` = Sending, `2` = Sent, `3` = Aborted.
    let state: Int32
    /// @brief Number of characters already keyed out of `text`.
    let charsSent: Int
    /// @brief Uppercase CW payload text for this queue entry.
    let text: String

    /// @brief Bracketed status badge corresponding to `state`.
    var badgeText: String {
        switch state {
        case 1: return "[SENDING]"
        case 0: return "[QUEUED]"
        case 2: return "[SENT]"
        default: return "[STOPPED]"
        }
    }
}

/// @brief Configurable amateur radio CW ProSign entry persisted in UserDefaults and synced to `libkilocw_core`.
struct ProSignItem: Identifiable, Codable, Equatable {
    var id: UUID = UUID()
    var code: String
    var meaning: String
    var formattedToken: String
    var isEndOfTurn: Bool
    var enabled: Bool = true

    static let defaults: [ProSignItem] = [
        ProSignItem(code: "BT", meaning: "Break / New Paragraph", formattedToken: "=...=", isEndOfTurn: false),
        ProSignItem(code: "EE", meaning: "Signing Off / End of Contact", formattedToken: "EE", isEndOfTurn: true),
        ProSignItem(code: "AR", meaning: "End of Message", formattedToken: "+", isEndOfTurn: true),
        ProSignItem(code: "SK", meaning: "End of Work", formattedToken: "SK", isEndOfTurn: true),
        ProSignItem(code: "KN", meaning: "Go Ahead Specific Station", formattedToken: "KN", isEndOfTurn: true),
        ProSignItem(code: "K", meaning: "Invitation to Transmit (Over)", formattedToken: "K", isEndOfTurn: true),
        ProSignItem(code: "BK", meaning: "Break-In", formattedToken: "BK", isEndOfTurn: true),
        ProSignItem(code: "CQ", meaning: "General Call", formattedToken: "CQ", isEndOfTurn: false),
    ]
}

/// @brief Grouping dimensions supported in `QsoLoggerView`'s collapsible QSL log accordion.
enum QsoGroupMode: String, CaseIterable, Identifiable {
    /// @brief Group logged QSOs chronologically by UTC date (`YYYY-MM-DD`, newest first).
    case date = "Date"
    /// @brief Group logged QSOs by `<CONTEST_ID>` (with general QSOs last).
    case contest = "Contest"
    /// @brief Stable `Identifiable` key backed by the raw display title.
    var id: String { rawValue }
}

/// @brief Immutable Swift snapshot of a single ADIF 3.1.4 QSO record retrieved from `libkilocw_core`.
struct QsoRecordModel: Identifiable, Equatable {
    /// @brief Ephemeral SwiftUI list identity.
    let id = UUID()
    /// @brief Worked station callsign (`<CALL>`).
    let callsign: String
    /// @brief UTC date in `YYYYMMDD` format (`<QSO_DATE>`).
    let qsoDate: String
    /// @brief QSO start time in UTC `HHMMSS` format (`<TIME_ON>`).
    let timeOn: String
    /// @brief QSO end time in UTC `HHMMSS` format (`<TIME_OFF>`).
    let timeOff: String
    /// @brief Operating frequency in MHz (`<FREQ>`).
    let freqMhz: String
    /// @brief Derived amateur band label (e.g., `40m`, `<BAND>`).
    let band: String
    /// @brief Operating mode (always `"CW"`, `<MODE>`).
    let mode: String
    /// @brief Sent signal report (`<RST_SENT>`).
    let rstSent: String
    /// @brief Received signal report (`<RST_RCVD>`).
    let rstRcvd: String
    /// @brief Optional contest/program identifier (`<CONTEST_ID>`).
    let contestId: String
    /// @brief Contacted operator name (`<NAME>`).
    let name: String
    /// @brief Contacted station QTH / location (`<QTH>`).
    let qth: String
    /// @brief Operator freeform comment (`<COMMENT>`).
    let comment: String
    /// @brief Auto-embedded session RX/TX chat transcript (`<NOTES>`).
    let notes: String

    /// @brief Formats `qsoDate` (`YYYYMMDD`) into `YYYY-MM-DD` for date accordion headers.
    var formattedDateHeader: String {
        guard qsoDate.count == 8 else { return qsoDate.isEmpty ? "Unknown Date" : qsoDate }
        return "\(qsoDate.prefix(4))-\(qsoDate.dropFirst(4).prefix(2))-\(qsoDate.dropFirst(6).prefix(2))"
    }
}

/// @brief Thread-safe FIFO waterfall row queue populated by the 60 Hz UI poll and drained by `WaterfallRenderer` on the Metal draw thread.
final class WaterfallBuffer {
    /// @brief Frequency bin width per waterfall scanline (from `KILOCW_WATERFALL_BINS`).
    static let bins = Int(KILOCW_WATERFALL_BINS)
    /// @brief Maximum buffered history depth matching the GPU ring-buffer texture height (240 rows).
    static let rows = 240

    /// @brief Mutual-exclusion lock guarding `pendingRows` across MainActor producer and Metal consumer threads.
    private let lock = NSLock()
    /// @brief Contiguous flat buffer of pending dBFS rows awaiting upload to the GPU texture.
    private var pendingRows: [Float] = []
    /// @brief Demand-driven redraw hook invoked on the main thread when new FFT rows are queued.
    var onRowsPushed: (() -> Void)?

    /// @brief Appends `count` contiguous FFT rows into the pending upload buffer, capping backlog at `rows * bins`.
    /// @param flatRows Source array containing at least `count * bins` dBFS floats.
    /// @param count Number of complete rows to enqueue.
    func push(flatRows: [Float], count: Int) {
        guard count > 0 else { return }
        lock.lock()
        pendingRows.append(contentsOf: flatRows.prefix(count * Self.bins))
        // Drop oldest unconsumed scanlines if GPU rendering pauses (e.g., minimized window) to bound memory.
        let maxFloats = Self.rows * Self.bins
        if pendingRows.count > maxFloats {
            pendingRows.removeFirst(pendingRows.count - maxFloats)
        }
        lock.unlock()
        onRowsPushed?()
    }

    /// @brief Atomically swaps out and returns all pending FFT floats for immediate Metal texture upload.
    /// @return Flat array of floats whose length is a multiple of `bins`.
    func drain() -> [Float] {
        lock.lock()
        let out = pendingRows
        pendingRows.removeAll(keepingCapacity: true)
        lock.unlock()
        return out
    }
}

/// @brief Isolated 15 Hz high-frequency telemetry object observed ONLY by the vertical level meter strip
///        and compact WPM/SNR/LED readouts. Keeping these properties off `EngineViewModel` prevents main-thread
///        SwiftUI diffing of chat bubbles, token chips, settings, and QSO log rows on every telemetry tick.
@MainActor
final class TelemetryViewModel: ObservableObject {
    /// @brief Live input RMS level in dBFS.
    @Published var rmsDb: Float = -96.0
    /// @brief Live decaying peak-hold input level in dBFS.
    @Published var peakDb: Float = -96.0
    /// @brief Linear RMS amplitude in `[0.0, 1.0]`.
    @Published var rmsLinear: Float = 0.0
    /// @brief Linear peak amplitude in `[0.0, 1.0]`.
    @Published var peakLinear: Float = 0.0
    /// @brief `true` when input headroom hits full-scale clipping (`>= 0 dBFS`).
    @Published var isClipping: Bool = false
    /// @brief Real-time adaptive Morse decoder speed estimate in WPM.
    @Published var estimatedWpm: Float = 20.0
    /// @brief Instantaneous narrowband CW signal-to-noise ratio in dB.
    @Published var snrDb: Float = 0.0
    /// @brief `true` while the RX CW envelope detector indicates key-down tone presence.
    @Published var isRxKeyDown: Bool = false
    /// @brief `true` while the RX decoder holds a stable carrier lock above squelch.
    @Published var isSignalLocked: Bool = false
    /// @brief `true` during instantaneous key-down dit/dah assertion on TX.
    @Published var isTxKeyDown: Bool = false
    /// @brief `true` while the C++ core automatically mutes speaker monitor pass-through during active TX.
    @Published var isSpeakerMonitorTxMuted: Bool = false
}

/// @brief Standard amateur radio bands paired with their default CW calling/starting frequency in MHz.
struct BandPreset: Identifiable, Hashable {
    let band: String
    let defaultCwFreqMhz: String
    var id: String { band }

    static let all: [BandPreset] = [
        BandPreset(band: "160m", defaultCwFreqMhz: "1.810"),
        BandPreset(band: "80m", defaultCwFreqMhz: "3.530"),
        BandPreset(band: "60m", defaultCwFreqMhz: "5.332"),
        BandPreset(band: "40m", defaultCwFreqMhz: "7.030"),
        BandPreset(band: "30m", defaultCwFreqMhz: "10.106"),
        BandPreset(band: "20m", defaultCwFreqMhz: "14.030"),
        BandPreset(band: "17m", defaultCwFreqMhz: "18.080"),
        BandPreset(band: "15m", defaultCwFreqMhz: "21.030"),
        BandPreset(band: "12m", defaultCwFreqMhz: "24.900"),
        BandPreset(band: "10m", defaultCwFreqMhz: "28.030"),
        BandPreset(band: "6m", defaultCwFreqMhz: "50.090"),
        BandPreset(band: "2m", defaultCwFreqMhz: "144.050"),
        BandPreset(band: "70cm", defaultCwFreqMhz: "432.050"),
    ]
}

/// @brief Central `@MainActor` ObservableObject coordinating the C++20 `libkilocw_core` engine,
///        CoreAudio I/O & 5-tier smart source routing, IOKit USB keyer hot-plug probing,
///        250 ms self-healing watchdogs, isolated telemetry, and ADIF 3.1.4 logging.
@MainActor
final class EngineViewModel: ObservableObject {
    // MARK: - Core Engine, Audio, Serial & Waterfall Handles

    /// @brief Owned opaque pointer to the C++20 `libkilocw_core` engine instance (destroyed in `deinit`).
    private let handle: OpaquePointer
    /// @brief Isolated 15 Hz telemetry store observed only by leaf meter/LED/WPM/SNR views.
    let telemetry = TelemetryViewModel()
    /// @brief Native macOS CoreAudio enumeration, hot-plug listener, and `AVAudioEngine` I/O manager.
    private let audioManager = CoreAudioManager()
    /// @brief Live IOKit BSD serial arrival/removal watcher for USB keyers.
    private let serialMonitor = SerialHotPlugMonitor()
    /// @brief Shared thread-safe FFT scanline queue consumed by `MetalWaterfallView`.
    let waterfallBuffer = WaterfallBuffer()
    /// @brief Tracks whether `audioManager`'s `AVAudioEngine` output pipeline is currently running.
    private var outputAudioActive = false

    // MARK: - Audio Bar & Smart Routing Published State

    /// @brief Currently enumerated macOS CoreAudio input devices.
    @Published var inputDevices: [AudioInputDevice] = []
    /// @brief Active CoreAudio `AudioDeviceID` selected for RX capture (`0` when none available).
    @Published var selectedDeviceID: AudioDeviceID = 0
    /// @brief Currently enumerated macOS CoreAudio output devices for Monitor Output selection.
    @Published var outputDevices: [AudioOutputDevice] = []
    /// @brief Active CoreAudio `AudioDeviceID` selected for Monitor Output (defaults to Built-in Speakers).
    @Published var selectedOutputDeviceID: AudioDeviceID = 0
    /// @brief Prevents hot-plug refresh from overriding an explicit manual Monitor Output selection while that device remains present.
    private var userManuallySelectedOutput: Bool = false
    /// @brief Timestamp of the last 15 Hz `@MainActor` telemetry/meter publish (`ProcessInfo.systemUptime`).
    private var lastTelemetryPublishTime: TimeInterval = 0
    /// @brief 5-tier smart classification of the active input source (or simulated KiloCW Hub).
    @Published var activeAudioSourceClass: AudioSourceClass = .builtInTrrs
    /// @brief Concise priority badge text rendered beside the CoreAudio picker in `AudioBarView`.
    @Published var activeAudioBadgeLabel: String = "TYPE A • BUILT-IN MIC"
    /// @brief `true` while live CoreAudio RX input capture is streaming to the DSP engine.
    @Published var isAudioRunning: Bool = false
    /// @brief `true` when incoming RX audio pass-through to Mac speakers is enabled.
    @Published var isSpeakerMonitorOn: Bool = false
    /// @brief Speaker monitor pass-through gain in `[0.0, 1.0]`.
    @Published var speakerMonitorVolume: Float = 0.65
    /// @brief `true` while the built-in offline synthetic CW test signal generator is enabled.
    @Published var isTestSignalOn: Bool = false
    /// @brief Audio pitch (Hz) of the offline synthetic CW test signal (`200`–`1200` Hz).
    @Published var testSignalFreqHz: Float = 700.0
    /// @brief Non-empty orange banner message surfaced when CoreAudio fails to open or start a device.
    @Published var audioStatusMessage: String = ""

    // MARK: - Waterfall & CW Decoder Published State (200 - 1,200 Hz)

    /// @brief Active CW narrowband decoder & sidetone lock frequency in Hz (`200`–`1200` Hz).
    @Published var lockFreqHz: Float = 700.0
    /// @brief Active CW filter passband width in Hz (`200`–`750` Hz), synced to DSP bandpass and waterfall cursor width.
    @Published var filterBandwidthHz: Float = 200.0
    /// @brief Operator's preferred sidetone pitch preset in Hz (`200`–`750` Hz, configured in Settings).
    @Published var sidetonePresetHz: Float = 700.0
    /// @brief Selected Metal waterfall color map palette.
    @Published var waterfallColorMap: WaterfallColorMapOption = .phosphorThermal
    /// @brief Adaptive noise-floor squelch threshold in dB (`6.0`–`24.0`).
    @Published var squelchDb: Float = 14.5
    /// @brief Controls automatic bottom-pinning of `RxPaneView`'s chat transcript.
    @Published var autoScrollChat: Bool = true
    /// @brief When `true`, committing a QSO automatically clears the visible chat display.
    @Published var autoClearChatOnQsoLogged: Bool = false
    /// @brief When `true`, snapping/locking onto a new CW signal clears the visible chat display.
    @Published var autoClearChatOnSignalLock: Bool = false

    // MARK: - Ephemeral RAM-Only Session Chat-Room Transcript

    /// @brief Chronological visible RX/TX session chat bubbles held strictly in RAM and wiped on exit.
    @Published var chatMessages: [ChatMessageModel] = []
    /// @brief Transient status message displayed in `RxPaneView` after exporting PDF or SNAP feedback.
    @Published var chatExportToast: String = ""
    /// @brief Revision counter incremented whenever ProSigns change in Settings to invalidate resolved token caches.
    private var proSignRevision: Int = 1
    /// @brief O(1) lookup map of enabled ProSigns keyed by uppercase code (rebuilt only on Settings edit).
    private var enabledProSignMap: [String: ProSignItem] = [:]
    /// @brief Per-bubble cache of pre-resolved RX tokens preventing re-tokenization of finalized bubbles.
    private var resolvedTokenCache: [UInt64: (textCount: Int, revision: Int, tokens: [ResolvedRxToken])] = [:]

    // MARK: - Workspace Pane Visibility & Self-Healing Telemetry

    /// @brief Controls visibility of the collapsible right-hand `QsoLoggerView` pane (`Cmd+L`).
    @Published var isQsoLoggerVisible: Bool = true
    /// @brief Transient orange telemetry toast displayed when the audio/serial watchdog recovers a fault.
    @Published var watchdogStatusToast: String = ""
    /// @brief Cumulative count of automatic CoreAudio stream stall recoveries during this session.
    @Published var watchdogRecoveries: Int = 0

    // MARK: - Centralized Diagnostic Error Reporting (GitHub Issues & Maintainer Email)

    /// @brief Active diagnostic error banner text surfaced below the audio bar (`""` when clear).
    @Published var activeErrorSummary: String = ""
    /// @brief Subsystem name for the active error banner (e.g., `"CoreAudio"`, `"SerialKeyer"`, `"ADIF"`).
    @Published var activeErrorComponent: String = ""
    /// @brief `true` when an active diagnostic error report is available to send to GitHub or email.
    @Published var hasActiveErrorReport: Bool = false

    // MARK: - TX Compose & Inline SAIT Bar Published State

    /// @brief Controls visibility of the docked `InlineBottomTxBar` inside `RxPaneView` (`Cmd+I` / `Ctrl+I`).
    @Published var isTxPaneOpen: Bool = false
    /// @brief Monotonic counter incremented to refocus the TX text field from keyboard shortcuts.
    @Published var txFocusTrigger: Int = 0
    /// @brief Active transmit dispatch mode (Enter-buffered FIFO queue vs SAIT live character keying).
    @Published var txMode: TxModeOption = .sendOnEnter
    /// @brief Convenience boolean mirrored with `txMode == .sendAsYouType`.
    @Published var saitEnabled: Bool = false
    /// @brief Active TX character speed in WPM (`5`–`45` WPM).
    @Published var txWpm: Float = 20.0
    /// @brief Optional Farnsworth inter-character spacing speed (`0` = disabled).
    @Published var farnsworthWpm: Float = 0.0
    /// @brief When `true`, TX WPM automatically tracks the decoded RX station's `estimatedWpm`.
    @Published var txSyncToRx: Bool = true
    /// @brief Built-in TX audio sidetone monitor gain (`0.0`–`1.0`).
    @Published var sidetoneVolume: Float = 0.28
    /// @brief `true` while the C++ TX keyer has active or queued characters draining.
    @Published var isTxTransmitting: Bool = false
    /// @brief Snapshot of active, queued, and recent TX FIFO entries displayed in `InlineBottomTxBar`.
    @Published var txQueueItems: [TxQueueItemModel] = []

    // MARK: - Keyer Device Registry & Hardware Presence Gate State

    /// @brief Hardware keyer profiles loaded from `libkilocw_core`'s registry.
    @Published var keyerProfiles: [KeyerProfileModel] = []
    /// @brief Selected profile ID in the keyer registry popover.
    @Published var selectedKeyerProfileID: String = "kilocw_native"
    /// @brief Discovered macOS `/dev/cu.*` serial callout ports from `SerialPortEnumerator`.
    @Published var serialPorts: [SerialPortInfo] = []
    /// @brief Currently selected `/dev/cu.*` serial port path.
    @Published var selectedSerialPort: String = ""
    /// @brief Safety interlock locking out text TX when no verified USB keyer is attached.
    @Published var keyerPresenceGateEnabled: Bool = true
    /// @brief Offline hardware simulator toggle unlocking Text TX and Type C TRS-USB badge for testing.
    @Published var isSimulatedKiloCwKeyer: Bool = false
    /// @brief `true` when either a verified physical USB keyer or simulated KiloCW keyer is connected.
    @Published var isKeyerConnected: Bool = false
    /// @brief `true` when text-to-CW transmission is permitted (connected keyer or gate disabled).
    @Published var isTextTxUnlocked: Bool = false
    /// @brief Active keyer profile display name reported by `libkilocw_core`.
    @Published var keyerProfileName: String = "Manual Key Mode (No USB Keyer)"
    /// @brief Firmware identification string returned during USB keyer handshake, if any.
    @Published var keyerFirmwareBanner: String = ""
    /// @brief `true` when connected to a proprietary KiloCW hardware keyer protocol (`1` or `4`).
    @Published var keyerIsKiloCwNative: Bool = false
    /// @brief Concise connection/error status string displayed inside `KeyerSettingsPopover`.
    @Published var serialStatusMessage: String = ""

    // MARK: - KiloCW Keyer Hub (ESP32-S3 NVS) Hardware Settings

    /// @brief Active ESP32-S3 USB/HID preset (`"KILOCW"`, `"HID_VBAND_CTRL"`, `"HID_VBAND_BRACKET"`, `"HID_VAIL_RAW"`, `"HID_VAIL_IAMBIC"`, `"HID_SINGLE_SPACE"`, `"HID_SINGLE_PERIOD"`, `"WINKEY"`).
    @Published var keyerHubPreset: String = "KILOCW"
    /// @brief Onboard ESP32-S3 paddle keyer algorithm (`"STRAIGHT"`, `"IAMBIC_A"`, `"IAMBIC_B"`, `"ULTIMATIC"`).
    @Published var keyerHubPaddleMode: String = "IAMBIC_B"
    /// @brief `true` swaps Dit/Dah paddle contacts (Tip=Dah, Ring=Dit); `false` is standard Tip=Dit.
    @Published var keyerHubPaddleSwap: Bool = false
    /// @brief Enables optional local piezo sidetone buzzer (`GPIO9`) on the ESP32-S3 Keyer Hub.
    @Published var keyerHubBuzzerEnabled: Bool = false
    /// @brief Status banner confirming last ESP32-S3 NVS configuration push.
    @Published var keyerHubConfigStatus: String = ""

    // MARK: - QSO Logger Published State (ADIF 3.1.4 + <NOTES>)

    /// @brief Live UTC date string (`YYYYMMDD`) refreshed every second.
    @Published var utcDate: String = ""
    /// @brief Live UTC time string (`HHMMSS`) refreshed every second.
    @Published var utcTime: String = ""
    /// @brief Captured QSO start time (`HHMMSS`) stamped automatically when callsign entry begins.
    @Published var qsoTimeOn: String = ""
    /// @brief Sticky operating frequency in MHz; updates derived band and C++ core metadata on edit.
    @Published var stickyFreqMhz: String = "7.030" {
        didSet {
            updateDerivedBand()
            stickyFreqMhz.withCString { kilocw_set_operating_freq_mhz(handle, $0) }
        }
    }
    /// @brief Amateur radio band automatically derived from `stickyFreqMhz` (e.g., `"40m"`).
    @Published var derivedBand: String = "40m"
    /// @brief Active operating mode persisted across QSOs (`CW` default).
    @Published var selectedMode: String = "CW"
    /// @brief Supported operating modes selectable from the QSO Logger MODE square.
    static let availableModes: [String] = ["CW", "SSB", "USB", "LSB", "AM", "FM", "FT8", "JS8", "RTTY", "PSK31", "DATA"]
    /// @brief Supported contest presets selectable when Contest Mode is toggled ON.
    static let contestPresets: [String] = [
        "POTA", "SOTA", "CWT", "SST", "SKCC WES", "SKCC SKS",
        "NAQCC Sprint", "FISTS Sprint", "ARRL Field Day", "Winter Field Day",
        "ARRL Sweepstakes CW", "CQ WW CW", "CQ WPX CW", "IARU HF",
        "Ohio QSO Party", "Manual..."
    ]
    /// @brief Master Contest Mode toggle in the top bar; persists across consecutive QSOs until turned off.
    @Published var isContestModeOn: Bool = false {
        didSet { UserDefaults.standard.set(isContestModeOn, forKey: "kilocw.contest.enabled") }
    }
    /// @brief Selected preset from `contestPresets` when `isContestModeOn` is enabled.
    @Published var selectedContestPreset: String = "POTA" {
        didSet { UserDefaults.standard.set(selectedContestPreset, forKey: "kilocw.contest.preset") }
    }
    /// @brief Custom user-entered contest name when `selectedContestPreset == "Manual..."`.
    @Published var customContestName: String = "" {
        didSet { UserDefaults.standard.set(customContestName, forKey: "kilocw.contest.customName") }
    }
    /// @brief Active filter applied to the QSO log list (`""` = All QSOs, or specific contest ID).
    @Published var qsoContestFilter: String = ""
    /// @brief Active callsign text field input in `QsoLoggerView`.
    @Published var callsignInput: String = ""
    /// @brief Received RST signal report input (resets to `"599"` after commit).
    @Published var rstRcvdInput: String = "599"
    /// @brief Sent RST signal report input (resets to `"599"` after commit).
    @Published var rstSentInput: String = "599"
    /// @brief Active QSO log grouping dimension (`.date` or `.contest`).
    @Published var logGroupMode: QsoGroupMode = .date
    /// @brief Contacted operator Name input (`<NAME>`).
    @Published var nameInput: String = ""
    /// @brief Contacted station QTH / location input (`<QTH>`).
    @Published var qthInput: String = ""
    /// @brief Freeform QSO notes / comment draft input (`<COMMENT>`).
    @Published var notesInput: String = ""
    /// @brief Resolved `<CONTEST_ID>` string when Contest Mode is active, else empty.
    var activeContestId: String {
        guard isContestModeOn else { return "" }
        let raw = (selectedContestPreset == "Manual...") ? customContestName : selectedContestPreset
        return raw.trimmingCharacters(in: .whitespacesAndNewlines).uppercased()
    }
    /// @brief Total QSO record count persisted in the active ADIF 3.1.4 logbook.
    @Published var qsoCount: Int = 0
    /// @brief Up to 250 most recent QSOs loaded from the persistent ADIF logbook.
    @Published var recentQsos: [QsoRecordModel] = []
    /// @brief Monotonic trigger returning keyboard focus to the Callsign field after logging a QSO.
    @Published var qsoFocusCallsignTrigger: Int = 0
    /// @brief Filesystem path to the persistent atomic ADIF 3.1.4 logbook (`~/Documents/KiloCW/kilocw_log.adi`).
    @Published var logFilePath: String = ""
    /// @brief Transient green confirmation toast rendered below the Log QSO button.
    @Published var logToastMessage: String = ""

    // MARK: - Settings & OrdnanceOS Team Sync Published State

    /// @brief Controls presentation of the modal `SettingsView` sheet (`Cmd+,`).
    @Published var showSettingsSheet: Bool = false
    /// @brief Operator's own station callsign persisted in `UserDefaults` (`<STATION_CALLSIGN>`).
    @Published var myCallsign: String = ""
    /// @brief Operator full name persisted in `UserDefaults` (`<OPERATOR>`).
    @Published var myOperatorName: String = ""
    /// @brief Operator's Maidenhead grid square persisted in `UserDefaults` (`<MY_GRIDSQUARE>`).
    @Published var myGridSquare: String = ""
    /// @brief Operator city & state / QTH persisted in `UserDefaults`.
    @Published var myQth: String = ""
    /// @brief Primary transceiver / rig persisted in `UserDefaults` (`<MY_RIG>`).
    @Published var myRig: String = ""
    /// @brief Primary antenna description persisted in `UserDefaults`.
    @Published var myAntenna: String = ""
    /// @brief Transmit power in Watts persisted in `UserDefaults` (`<TX_PWR>`).
    @Published var myTxPower: String = "5"
    /// @brief Operator CQ Zone (`<MY_CQ_ZONE>`).
    @Published var myCqZone: String = ""
    /// @brief Operator ITU Zone (`<MY_ITU_ZONE>`).
    @Published var myItuZone: String = ""
    /// @brief Display timezone preference (`"UTC"` default, or `"LOCAL"`).
    @Published var timezoneMode: String = "UTC"
    /// @brief Configurable CW ProSigns list persisted in `UserDefaults` and synced to `ChatTranscript`.
    @Published var proSigns: [ProSignItem] = ProSignItem.defaults
    /// @brief Enables the OrdnanceOS team/mesh sync client scaffold.
    @Published var ordnanceSyncEnabled: Bool = false
    /// @brief Target OrdnanceOS team node endpoint URL.
    @Published var ordnanceEndpointUrl: String = "https://ordnance.local:8443/api/v1/cw"
    /// @brief Node/operator callsign identifier sent to OrdnanceOS (falls back to `myCallsign`).
    @Published var ordnanceNodeCallsign: String = ""
    /// @brief Mesh/team channel name for OrdnanceOS logbook sync.
    @Published var ordnanceTeamChannel: String = "CW-OPS"
    /// @brief Status summary reported by `kilocw_get_ordnance_sync_status`.
    @Published var ordnanceSyncStatus: String = "Sync disabled"

    // MARK: - Pre-Allocated 60 Hz Polling Scratch Buffers & Timers

    /// @brief Reusable flat buffer draining up to 32 waterfall FFT rows per 60 Hz frame without heap churn.
    private var wfScratch = [Float](repeating: -100.0, count: 32 * Int(KILOCW_WATERFALL_BINS))
    /// @brief Reusable C ABI array receiving up to 64 TX queue snapshots per tick.
    private var txItemScratch = [KiloCWTxItem](repeating: KiloCWTxItem(), count: 64)
    /// @brief Reusable C ABI array receiving up to 256 ephemeral chat turns per tick.
    private var chatScratch = [KiloCWChatMessage](repeating: KiloCWChatMessage(), count: 256)
    /// @brief Fallback audio buffer used to clock TX/test synthesis on the 60 Hz timer if hardware output audio fails.
    private var fallbackTestAudioBuf = [Float](repeating: 0.0, count: 800)
    /// @brief Tracks prior 3.5mm jack state to detect TRRS plug/unplug transitions on the same built-in device ID.
    private var previousExternalLineIn: Bool = false
    /// @brief Previously observed CoreAudio device IDs used to recognize newly hot-plugged interfaces.
    private var previousDeviceIDs = Set<AudioDeviceID>()

    /// @brief 60 Hz display/telemetry timer driving `pollEngine()`.
    private var uiTimer: Timer?
    /// @brief 1 Hz timer refreshing the live UTC date/time clock.
    private var utcTimer: Timer?
    /// @brief 250 ms self-healing watchdog checking CoreAudio stall and USB serial keyer health.
    private var watchdogTimer: Timer?
    /// @brief Prevents auto-start/watchdog from restarting audio after an explicit user click on Stop.
    private var userManuallyStoppedAudio: Bool = false
    /// @brief Prevents automatic priority routing from overriding an explicit manual device pick unless a higher-priority device hot-plugs in.
    private var userManuallySelectedDevice: Bool = false
    /// @brief `true` once deferred startup audio auto-start has been triggered on window mount.
    private var didScheduleDeferredAudioStart: Bool = false
    /// @brief `true` when startup audio auto-start should retry automatically via the self-healing watchdog.
    private var pendingAudioAutoRetry: Bool = false
    /// @brief Counter throttling startup/recovery audio retry attempts (~2 s interval).
    private var audioRetryTick: Int = 0
    /// @brief Divider counter throttling serial health probes to every 6th watchdog tick (~1.5 s).
    private var serialWatchdogTick: Int = 0

    // MARK: - Lifecycle (Initialization & Cleanup)

    /// @brief Initializes the C++20 `libkilocw_core` engine, restores persisted settings, binds the ADIF logbook,
    ///        starts CoreAudio & IOKit hot-plug listeners, performs zero-click audio auto-start, and launches
    ///        the 60 Hz UI poll, 1 Hz UTC clock, and 250 ms self-healing watchdog timers.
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

        // Initial hardware enumeration, auto-probing, clock sync, and logbook hydration.
        refreshAudioDevices()
        refreshOutputDevices()
        refreshSerialPortsAndAutoProbe()
        updateDerivedBand()
        refreshUtcClock()
        reloadQsoState()
        refreshKeyerStatus()
        applyOrdnanceConfig()

        // Live CoreAudio & IOKit USB hot-plug listeners routed onto MainActor.
        audioManager.startDeviceChangeMonitoring { [weak self] in
            Task { @MainActor in
                self?.refreshAudioDevices(autoRouteKiloCw: true)
                self?.refreshOutputDevices()
            }
        }
        serialMonitor.start { [weak self] in
            Task { @MainActor in
                self?.handleUsbSerialHotPlug()
            }
        }

        // Start output engine on demand only when Mon ON, Test ON, or TX is active (keeps idle CPU/heat low).
        syncOutputEngineLifecycle()

        // Defer live CoreAudio input start out of init() into performDeferredStartupAudioAutoStart()
        // (called from ContentView.task) so macOS 15 renders the window before prompting for mic access.

        // 20 Hz poll drains FFT rows for demand-driven Metal waterfall; UI meter/SNR/WPM publishes are capped to 15 Hz.
        uiTimer = Timer.scheduledTimer(withTimeInterval: 1.0 / 20.0, repeats: true) { [weak self] _ in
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

        // 250 ms watchdog: restarts stalled CoreAudio input (>500 ms) and polls dropped USB keyers.
        watchdogTimer = Timer.scheduledTimer(withTimeInterval: 0.25, repeats: true) { [weak self] _ in
            Task { @MainActor in
                self?.runSelfHealingWatchdog()
            }
        }
        if let t = watchdogTimer {
            RunLoop.main.add(t, forMode: .common)
        }
    }

    /// @brief Invalidates timers, stops hot-plug monitors and CoreAudio, clears RAM chat, and destroys the C++ engine.
    deinit {
        uiTimer?.invalidate()
        utcTimer?.invalidate()
        watchdogTimer?.invalidate()
        serialMonitor.stop()
        audioManager.stopDeviceChangeMonitoring()
        audioManager.stopInput()
        audioManager.stopOutput()
        kilocw_clear_chat(handle)
        kilocw_destroy(handle)
    }

    // MARK: - Settings Persistence (Station / Audio / Keyer / OrdnanceOS — NEVER Chat Logs)

    /// @brief Loads persisted station, audio, keyer, and OrdnanceOS preferences from `UserDefaults` and pushes them to `libkilocw_core`.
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
        if d.object(forKey: "kilocw.filterBandwidthHz") != nil {
            let bw = min(max(d.float(forKey: "kilocw.filterBandwidthHz"), 200.0), 750.0)
            filterBandwidthHz = bw
            kilocw_set_filter_bandwidth_hz(handle, bw)
        } else {
            kilocw_set_filter_bandwidth_hz(handle, filterBandwidthHz)
        }
        autoClearChatOnQsoLogged = d.bool(forKey: "kilocw.autoClearOnQso")
        autoClearChatOnSignalLock = d.bool(forKey: "kilocw.autoClearOnSignalLock")
        isContestModeOn = d.bool(forKey: "kilocw.contest.enabled")
        if let preset = d.string(forKey: "kilocw.contest.preset"), !preset.isEmpty {
            selectedContestPreset = preset
        }
        if let custom = d.string(forKey: "kilocw.contest.customName") {
            customContestName = custom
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
        if let hp = d.string(forKey: "kilocw.hub.preset"), !hp.isEmpty { keyerHubPreset = hp }
        if let pm = d.string(forKey: "kilocw.hub.paddleMode"), !pm.isEmpty { keyerHubPaddleMode = pm }
        keyerHubPaddleSwap = d.bool(forKey: "kilocw.hub.paddleSwap")
        keyerHubBuzzerEnabled = d.bool(forKey: "kilocw.hub.buzzer")
        if let call = d.string(forKey: "kilocw.myCallsign") { myCallsign = call }
        if let name = d.string(forKey: "kilocw.myOperatorName") { myOperatorName = name }
        if let grid = d.string(forKey: "kilocw.myGridSquare") { myGridSquare = grid }
        if let qth = d.string(forKey: "kilocw.myQth") { myQth = qth }
        if let rig = d.string(forKey: "kilocw.myRig") { myRig = rig }
        if let ant = d.string(forKey: "kilocw.myAntenna") { myAntenna = ant }
        if let pwr = d.string(forKey: "kilocw.myTxPower") { myTxPower = pwr }
        if let cq = d.string(forKey: "kilocw.myCqZone") { myCqZone = cq }
        if let itu = d.string(forKey: "kilocw.myItuZone") { myItuZone = itu }
        if let tz = d.string(forKey: "kilocw.timezoneMode"), !tz.isEmpty { timezoneMode = tz }
        if let psData = d.data(forKey: "kilocw.proSigns"),
           let decoded = try? JSONDecoder().decode([ProSignItem].self, from: psData),
           !decoded.isEmpty {
            proSigns = decoded
        }
        if let path = d.string(forKey: "kilocw.logPath"), !path.isEmpty { logFilePath = path }
        ordnanceSyncEnabled = d.bool(forKey: "kilocw.ordnance.enabled")
        if let ep = d.string(forKey: "kilocw.ordnance.endpoint"), !ep.isEmpty { ordnanceEndpointUrl = ep }
        if let node = d.string(forKey: "kilocw.ordnance.nodeCall") { ordnanceNodeCallsign = node }
        if let ch = d.string(forKey: "kilocw.ordnance.channel"), !ch.isEmpty { ordnanceTeamChannel = ch }

        applyStationProfileAndProSigns()
    }

    /// @brief Persists all operator configuration to `UserDefaults` and synchronizes live engine state (station profile, ProSigns, log path, gate, Farnsworth, OrdnanceOS).
    func saveSettings() {
        let d = UserDefaults.standard
        d.set(sidetonePresetHz, forKey: "kilocw.defaultSidetoneHz")
        d.set(filterBandwidthHz, forKey: "kilocw.filterBandwidthHz")
        d.set(squelchDb, forKey: "kilocw.squelchDb")
        d.set(autoClearChatOnQsoLogged, forKey: "kilocw.autoClearOnQso")
        d.set(autoClearChatOnSignalLock, forKey: "kilocw.autoClearOnSignalLock")
        d.set(waterfallColorMap.rawValue, forKey: "kilocw.colorMap")
        d.set(keyerPresenceGateEnabled, forKey: "kilocw.presenceGate")
        d.set(farnsworthWpm, forKey: "kilocw.farnsworthWpm")
        d.set(keyerHubPreset, forKey: "kilocw.hub.preset")
        d.set(keyerHubPaddleMode, forKey: "kilocw.hub.paddleMode")
        d.set(keyerHubPaddleSwap, forKey: "kilocw.hub.paddleSwap")
        d.set(keyerHubBuzzerEnabled, forKey: "kilocw.hub.buzzer")
        d.set(myCallsign.uppercased(), forKey: "kilocw.myCallsign")
        d.set(myOperatorName, forKey: "kilocw.myOperatorName")
        d.set(myGridSquare.uppercased(), forKey: "kilocw.myGridSquare")
        d.set(myQth, forKey: "kilocw.myQth")
        d.set(myRig, forKey: "kilocw.myRig")
        d.set(myAntenna, forKey: "kilocw.myAntenna")
        d.set(myTxPower, forKey: "kilocw.myTxPower")
        d.set(myCqZone, forKey: "kilocw.myCqZone")
        d.set(myItuZone, forKey: "kilocw.myItuZone")
        d.set(timezoneMode, forKey: "kilocw.timezoneMode")
        if let psData = try? JSONEncoder().encode(proSigns) {
            d.set(psData, forKey: "kilocw.proSigns")
        }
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
        applyStationProfileAndProSigns()
        applyOrdnanceConfig()
        refreshKeyerStatus()
    }

    /// @brief Pushes operator StationProfile (ADIF auto-populate) and End-of-Turn ProSigns down to `libkilocw_core`.
    func applyStationProfileAndProSigns() {
        var sp = KiloCWStationProfile()
        writeCString(myCallsign.uppercased(), to: &sp.station_callsign)
        writeCString(myOperatorName, to: &sp.operator_name)
        writeCString(myGridSquare.uppercased(), to: &sp.my_gridsquare)
        writeCString(myQth, to: &sp.my_qth)
        let fullRig = myAntenna.isEmpty ? myRig : (myRig.isEmpty ? myAntenna : "\(myRig) • \(myAntenna)")
        writeCString(fullRig, to: &sp.my_rig)
        writeCString(myAntenna, to: &sp.my_antenna)
        writeCString(myTxPower, to: &sp.tx_pwr)
        writeCString(myCqZone, to: &sp.my_cq_zone)
        writeCString(myItuZone, to: &sp.my_itu_zone)
        writeCString(timezoneMode, to: &sp.timezone_mode)
        kilocw_set_station_profile(handle, &sp)

        let turnMarkers = proSigns
            .filter { $0.enabled && $0.isEndOfTurn }
            .map { $0.code.trimmingCharacters(in: .whitespacesAndNewlines).uppercased() }
            .filter { !$0.isEmpty }
            .joined(separator: ",")
        turnMarkers.withCString { kilocw_set_end_of_turn_prosigns(handle, $0) }

        rebuildProSignLookupAndRefreshTokens()
    }

    /// @brief Rebuilds the O(1) enabled ProSign lookup dictionary and re-resolves cached RX tokens only when Settings change.
    private func rebuildProSignLookupAndRefreshTokens() {
        var map: [String: ProSignItem] = [:]
        for ps in proSigns where ps.enabled {
            let key = ps.code.trimmingCharacters(in: .whitespacesAndNewlines).uppercased()
            if !key.isEmpty {
                map[key] = ps
            }
        }
        enabledProSignMap = map
        proSignRevision += 1
        resolvedTokenCache.removeAll(keepingCapacity: true)
        if !chatMessages.isEmpty {
            chatMessages = chatMessages.map { msg in
                if msg.isTx { return msg }
                let resolved = resolveTokens(for: msg.id, text: msg.text)
                return ChatMessageModel(
                    id: msg.id,
                    isTx: false,
                    utcTime: msg.utcTime,
                    freqMhz: msg.freqMhz,
                    band: msg.band,
                    text: msg.text,
                    resolvedTokens: resolved
                )
            }
        }
    }

    /// @brief Resolves RX word tokens once per `(id, text.count, proSignRevision)` so SwiftUI `RxTokenChip.body` does zero scanning.
    private func resolveTokens(for msgId: UInt64, text: String) -> [ResolvedRxToken] {
        let len = text.utf8.count
        if let cached = resolvedTokenCache[msgId],
           cached.textCount == len,
           cached.revision == proSignRevision {
            return cached.tokens
        }
        let words = text.split(whereSeparator: { $0.isWhitespace })
        var out: [ResolvedRxToken] = []
        out.reserveCapacity(words.count)
        let trimSet = CharacterSet(charactersIn: "<>[]().,!?:;")
        for (idx, sub) in words.enumerated() {
            let raw = String(sub)
            let upperClean = raw.trimmingCharacters(in: trimSet).uppercased()
            if let ps = enabledProSignMap[upperClean] {
                out.append(ResolvedRxToken(
                    id: idx,
                    raw: raw,
                    displayText: "<\(raw.uppercased())>",
                    isCallsign: false,
                    isProSign: true,
                    proSignTooltip: "\(ps.code): \(ps.meaning)"
                ))
            } else {
                let isCall = raw.withCString { kilocw_is_valid_callsign($0) }
                out.append(ResolvedRxToken(
                    id: idx,
                    raw: raw,
                    displayText: raw,
                    isCallsign: isCall,
                    isProSign: false,
                    proSignTooltip: ""
                ))
            }
        }
        resolvedTokenCache[msgId] = (textCount: len, revision: proSignRevision, tokens: out)
        return out
    }

    /// @brief Appends a new custom ProSign entry, persists settings, and updates chat turn markers.
    func addProSign(code: String, meaning: String, formattedToken: String, isEndOfTurn: Bool) {
        let cleanCode = code.trimmingCharacters(in: .whitespacesAndNewlines).uppercased()
        guard !cleanCode.isEmpty else { return }
        let fmt = formattedToken.trimmingCharacters(in: .whitespacesAndNewlines)
        proSigns.append(ProSignItem(
            code: cleanCode,
            meaning: meaning.trimmingCharacters(in: .whitespacesAndNewlines),
            formattedToken: fmt.isEmpty ? cleanCode : fmt,
            isEndOfTurn: isEndOfTurn,
            enabled: true
        ))
        saveSettings()
    }

    /// @brief Deletes a ProSign entry by ID, persists settings, and updates chat turn markers.
    func deleteProSign(id: UUID) {
        proSigns.removeAll(where: { $0.id == id })
        saveSettings()
    }

    /// @brief Pushes the active USB mode, HID profile, paddle mode, polarity swap, and buzzer toggle to a connected ESP32-S3 Keyer Hub (saved in NVS).
    func applyKeyerHubHardwareConfig() {
        saveSettings()
        let usbMode: String
        let hidProfile: String
        switch keyerHubPreset {
        case "KILOCW":
            usbMode = "KILOCW"; hidProfile = "VBAND_CTRL"
        case "HID_VBAND_CTRL":
            usbMode = "HID"; hidProfile = "VBAND_CTRL"
        case "HID_VBAND_BRACKET":
            usbMode = "HID"; hidProfile = "VBAND_BRACKET"
        case "HID_VAIL_RAW":
            usbMode = "HID"; hidProfile = "VAIL_RAW"
        case "HID_VAIL_IAMBIC":
            usbMode = "HID"; hidProfile = "VAIL_IAMBIC"
        case "HID_SINGLE_SPACE":
            usbMode = "HID"; hidProfile = "SINGLE_SPACE"
        case "HID_SINGLE_PERIOD":
            usbMode = "HID"; hidProfile = "SINGLE_PERIOD"
        case "HID_SINGLE_ENTER":
            usbMode = "HID"; hidProfile = "SINGLE_ENTER"
        case "WINKEY":
            usbMode = "WINKEY"; hidProfile = "VBAND_CTRL"
        default:
            usbMode = "KILOCW"; hidProfile = "VBAND_CTRL"
        }

        let applied = usbMode.withCString { mPtr in
            hidProfile.withCString { hPtr in
                keyerHubPaddleMode.withCString { pPtr in
                    kilocw_configure_keyer_hub(handle, mPtr, hPtr, pPtr, keyerHubPaddleSwap, keyerHubBuzzerEnabled)
                }
            }
        }
        if applied {
            keyerHubConfigStatus = "Pushed \(keyerHubPreset) / \(keyerHubPaddleMode) to ESP32-S3 NVS"
        } else {
            keyerHubConfigStatus = "Saved locally — connect KiloCW Keyer Hub over USB to push"
        }
    }

    /// @brief Marshals OrdnanceOS sync configuration into a `KiloCWOrdnanceConfig` struct and applies it to `libkilocw_core`.
    func applyOrdnanceConfig() {
        var cfg = KiloCWOrdnanceConfig()
        cfg.enabled = ordnanceSyncEnabled
        writeCString(ordnanceEndpointUrl, to: &cfg.endpoint_url)
        writeCString(ordnanceNodeCallsign.isEmpty ? myCallsign : ordnanceNodeCallsign, to: &cfg.node_callsign)
        writeCString(ordnanceTeamChannel, to: &cfg.team_channel)
        kilocw_configure_ordnance_sync(handle, &cfg)
        refreshOrdnanceStatus()
    }

    /// @brief Applies current OrdnanceOS settings and invokes the C++ connectivity stub check, updating `ordnanceSyncStatus`.
    func testOrdnanceSync() {
        applyOrdnanceConfig()
        _ = kilocw_test_ordnance_sync(handle)
        refreshOrdnanceStatus()
    }

    /// @brief Pulls the latest OrdnanceOS sync status text from `libkilocw_core` into `ordnanceSyncStatus`.
    private func refreshOrdnanceStatus() {
        var buf = [CChar](repeating: 0, count: 256)
        _ = kilocw_get_ordnance_sync_status(handle, &buf, buf.count)
        ordnanceSyncStatus = String(cString: buf)
    }

    // MARK: - Smart Audio Detection, Built-In Fallback & Speaker Monitor (Type A / B / C)

    /// @brief Re-enumerates CoreAudio input devices, evaluates the 5-tier priority chain on hot-plug arrival/removal,
    ///        and updates 3.5mm TRRS jack detection and default speaker-monitor policy.
    /// @param autoRouteKiloCw When `true`, automatically promotes newly arrived higher-priority interfaces or replaces vanished devices.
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

        // 2. Current device still present: detect 3.5mm TRRS jack insertion/removal on same built-in device.
        if let cur = devs.first(where: { $0.deviceID == selectedDeviceID }) {
            let jackChanged = (cur.isExternalLineIn != previousExternalLineIn)
            updateActiveAudioMetadata(for: cur)
            if jackChanged {
                applyDefaultMonitorPolicy(for: cur)
            }
        }
    }

    /// @brief Deferred post-window-mount audio auto-start called from `ContentView.task`.
    ///        Requests microphone permission if `.notDetermined`, refreshes the 5-tier priority chain, and starts capture.
    func performDeferredStartupAudioAutoStart() async {
        guard !didScheduleDeferredAudioStart else { return }
        didScheduleDeferredAudioStart = true

        // Let SwiftUI finish its first layout pass before opening AUHAL.
        try? await Task.sleep(nanoseconds: 120_000_000)

        let authStatus = AVCaptureDevice.authorizationStatus(for: .audio)
        if authStatus == .notDetermined {
            let granted = await AVCaptureDevice.requestAccess(for: .audio)
            if !granted {
                reportSystemError(
                    component: "CoreAudio",
                    summary: "Microphone permission denied",
                    details: "Grant KiloCW microphone access in System Settings → Privacy & Security → Microphone to capture live CW audio."
                )
                return
            }
        } else if authStatus == .denied || authStatus == .restricted {
            reportSystemError(
                component: "CoreAudio",
                summary: "Microphone permission denied or restricted",
                details: "Enable KiloCW in System Settings → Privacy & Security → Microphone, or use Test Signal offline."
            )
            return
        }

        // Re-scan after permission grant so CoreAudio reports actual channel counts.
        refreshAudioDevices(autoRouteKiloCw: true)
        if !userManuallyStoppedAudio && !isTestSignalOn && selectedDeviceID != 0 {
            startAudioInput(autoStarted: true)
        }
    }

    /// @brief 250 ms watchdog recovering transient startup failures, stalled CoreAudio input (>500 ms), and dropped USB keyers.
    private func runSelfHealingWatchdog() {
        // Retry startup audio after transient macOS 15 init failures (~2 s cadence).
        if pendingAudioAutoRetry && !isAudioRunning && !userManuallyStoppedAudio && !isTestSignalOn {
            audioRetryTick += 1
            if audioRetryTick >= 8 {  // ~2.0 s
                audioRetryTick = 0
                refreshAudioDevices(autoRouteKiloCw: true)
                if selectedDeviceID != 0 {
                    startAudioInput(autoStarted: true)
                }
            }
        } else {
            audioRetryTick = 0
        }

        // Restart input if CoreAudio callbacks stall for >500 ms.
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

        // Poll serial keyer health every ~1.5 s to recover from RF or cable drops.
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

    /// @brief Displays a transient 3.5-second watchdog recovery alert in `RxPaneView`'s header bar.
    /// @param msg Human-readable recovery status string.
    private func showWatchdogToast(_ msg: String) {
        watchdogStatusToast = msg
        DispatchQueue.main.asyncAfter(deadline: .now() + 3.5) { [weak self] in
            if self?.watchdogStatusToast == msg {
                self?.watchdogStatusToast = ""
            }
        }
    }

    /// @brief Synchronizes `activeAudioSourceClass` and `activeAudioBadgeLabel` for the given device (honoring simulated KiloCW override).
    /// @param dev Currently selected `AudioInputDevice`.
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

    /// @brief Applies the smart Speaker Monitor default policy for `dev`:
    ///        - Internal laptop microphone -> defaults OFF (prevents acoustic room feedback; user can still override).
    ///        - 3.5mm external line-in / external mic, USB rig audio, or KiloCW TRS-USB -> defaults ON.
    /// @param dev Newly selected or jack-switched `AudioInputDevice`.
    private func applyDefaultMonitorPolicy(for dev: AudioInputDevice) {
        let shouldMonitor = !dev.isInternalLaptopMic
        setSpeakerMonitorEnabled(shouldMonitor)
    }

    /// @brief Enumerates CoreAudio output devices and defaults Monitor Output to built-in speakers rather than External Headphones.
    func refreshOutputDevices() {
        let devs = CoreAudioManager.listOutputDevices()
        outputDevices = devs
        guard !devs.isEmpty else {
            selectedOutputDeviceID = 0
            return
        }
        let stillPresent = devs.contains(where: { $0.deviceID == selectedOutputDeviceID })
        if !userManuallySelectedOutput || !stillPresent || selectedOutputDeviceID == 0 {
            if let preferred = CoreAudioManager.preferredMonitorOutputDevice(from: devs) {
                let changed = (selectedOutputDeviceID != preferred.deviceID)
                selectedOutputDeviceID = preferred.deviceID
                if changed && outputAudioActive {
                    outputAudioActive = audioManager.startOutput(deviceID: selectedOutputDeviceID)
                }
            }
        }
    }

    /// @brief Selects a Monitor Output device and rebinds playback immediately if output audio is running.
    func selectOutputDevice(_ deviceID: AudioDeviceID) {
        userManuallySelectedOutput = true
        selectedOutputDeviceID = deviceID
        if outputAudioActive {
            outputAudioActive = audioManager.startOutput(deviceID: deviceID)
        }
    }

    /// @brief Starts or completely tears down the output AVAudioEngine graph based on whether Mon, Test, or TX needs audio output.
    private func syncOutputEngineLifecycle() {
        let needOutput = isSpeakerMonitorOn || isTestSignalOn || isTxTransmitting || kilocw_tx_is_transmitting(handle)
        if needOutput {
            if !outputAudioActive {
                outputAudioActive = audioManager.startOutput(deviceID: selectedOutputDeviceID)
            }
        } else if outputAudioActive {
            audioManager.stopOutput()
            outputAudioActive = false
        }
    }

    /// @brief Enables or disables RX speaker pass-through, tearing down the output audio graph completely when OFF (and TX/Test idle).
    /// @param enabled `true` to route incoming RX audio to speakers; `false` to disable pass-through and tear down the monitor graph.
    func setSpeakerMonitorEnabled(_ enabled: Bool) {
        isSpeakerMonitorOn = enabled
        kilocw_set_speaker_monitor_enabled(handle, enabled)
        syncOutputEngineLifecycle()
    }

    /// @brief Toggles live incoming RX speaker pass-through ON/OFF.
    func toggleSpeakerMonitor() {
        setSpeakerMonitorEnabled(!isSpeakerMonitorOn)
    }

    /// @brief Sets the live speaker monitor pass-through volume clamped to `[0.0, 1.0]`.
    /// @param vol Target scalar gain in `[0.0, 1.0]`.
    func setSpeakerMonitorVolume(_ vol: Float) {
        let clamped = min(max(vol, 0.0), 1.0)
        speakerMonitorVolume = clamped
        kilocw_set_speaker_monitor_volume(handle, clamped)
    }

    /// @brief Attempts to locate and bind a companion CoreAudio input device matching a connected keyer's `pairedAudioHint`.
    /// @param hint Case-insensitive substring matched against CoreAudio device name or UID.
    func bindPairedAudioInput(hint: String) {
        guard !hint.isEmpty else { return }
        refreshAudioDevices(autoRouteKiloCw: false)
        if let matched = inputDevices.first(where: {
            $0.name.localizedCaseInsensitiveContains(hint) || $0.uid.localizedCaseInsensitiveContains(hint)
        }) {
            selectAudioDevice(matched.deviceID, applyMonitorDefault: true)
        }
    }

    /// @brief Starts live CoreAudio RX input capture on `selectedDeviceID`, disabling offline test signal first.
    ///        Errors (including trapped Objective-C `NSException`s) are surfaced via the GitHub/email error reporter
    ///        and arm the self-healing retry timer instead of crashing.
    /// @param autoStarted When `true`, enables automatic self-healing watchdog retry on transient failure.
    func startAudioInput(autoStarted: Bool = false) {
        if isTestSignalOn {
            setTestSignal(false)
        }
        if selectedDeviceID == 0 {
            refreshAudioDevices(autoRouteKiloCw: true)
        }
        if isSpeakerMonitorOn && !outputAudioActive {
            syncOutputEngineLifecycle()
        }
        switch audioManager.startInput(deviceID: selectedDeviceID) {
        case .success:
            isAudioRunning = true
            userManuallyStoppedAudio = false
            pendingAudioAutoRetry = false
            audioStatusMessage = ""
            if activeErrorComponent == "CoreAudio" {
                dismissErrorReport()
            }
            kilocw_mark_audio_stream_started(handle)
        case .failure(let err):
            isAudioRunning = false
            pendingAudioAutoRetry = autoStarted
            let nsErr = err as NSError
            let stack = (nsErr.userInfo["NSExceptionCallStack"] as? String) ?? ""
            let devName = inputDevices.first(where: { $0.deviceID == selectedDeviceID })?.name ?? "Device \(selectedDeviceID)"
            let detail = "Device: \(devName) (ID=\(selectedDeviceID), Class=\(activeAudioBadgeLabel))\nDomain: \(nsErr.domain) Code: \(nsErr.code)\nMessage: \(err.localizedDescription)\(stack.isEmpty ? "" : "\n\nCall Stack:\n\(stack)")"
            audioStatusMessage = "Audio error: \(err.localizedDescription)"
            reportSystemError(
                component: "CoreAudio",
                summary: err.localizedDescription,
                details: detail
            )
        }
    }

    // MARK: - Diagnostic Error Reporting (GitHub Issues & Maintainer Email)

    /// @brief Builds a concise macOS version & architecture string for diagnostic error reports.
    private var hostPlatformInfo: String {
        let ver = ProcessInfo.processInfo.operatingSystemVersion
        #if arch(arm64)
        let arch = "arm64"
        #else
        let arch = "x86_64"
        #endif
        return "macOS \(ver.majorVersion).\(ver.minorVersion).\(ver.patchVersion) (\(arch))"
    }

    /// @brief Records a diagnostic error in `libkilocw_core` and exposes the inline GitHub/email report banner.
    /// @param component Subsystem identifier (e.g., `"CoreAudio"`, `"SerialKeyer"`, `"ADIF"`, `"PDF"`).
    /// @param summary Concise error summary shown in the banner and GitHub Issue title.
    /// @param details Extended diagnostic details appended to the report body.
    func reportSystemError(component: String, summary: String, details: String = "") {
        let devName = inputDevices.first(where: { $0.deviceID == selectedDeviceID })?.name ?? "None"
        let fullDetails = """
        \(details.isEmpty ? summary : details)

        Active Audio Input: \(devName) (\(activeAudioBadgeLabel))
        Keyer Status: \(keyerProfileName) (\(isKeyerConnected ? "Connected" : "Disconnected"))
        Lock Pitch: \(Int(lockFreqHz.rounded())) Hz | Test Signal: \(isTestSignalOn ? "ON" : "OFF")
        """
        component.withCString { cPtr in
            summary.withCString { sPtr in
                fullDetails.withCString { dPtr in
                    hostPlatformInfo.withCString { pPtr in
                        kilocw_report_error(handle, cPtr, sPtr, dPtr, pPtr)
                    }
                }
            }
        }
        activeErrorComponent = component
        activeErrorSummary = summary
        hasActiveErrorReport = true
    }

    /// @brief Opens a pre-filled GitHub New Issue page (`github.com/kilodelta8/KiloCW/issues/new`) for the latest error
    ///        (or a general diagnostic snapshot if triggered manually from the Help menu).
    func openErrorReportOnGitHub() {
        if !kilocw_has_error_report(handle) {
            reportSystemError(
                component: "Diagnostic",
                summary: "User diagnostic report",
                details: "Submitted manually from KiloCW menu."
            )
        }
        var buf = [CChar](repeating: 0, count: 4096)
        _ = kilocw_get_error_github_url(handle, &buf, buf.count)
        let urlStr = String(cString: buf)
        if let url = URL(string: urlStr) {
            NSWorkspace.shared.open(url)
        }
    }

    /// @brief Opens the user's mail client with a pre-filled diagnostic draft addressed to `kilo.kilo.delta8@gmail.com`.
    func openErrorReportByEmail() {
        if !kilocw_has_error_report(handle) {
            reportSystemError(
                component: "Diagnostic",
                summary: "User diagnostic report",
                details: "Submitted manually from KiloCW menu."
            )
        }
        var buf = [CChar](repeating: 0, count: 4096)
        _ = kilocw_get_error_mailto_url(handle, &buf, buf.count)
        let urlStr = String(cString: buf)
        if let url = URL(string: urlStr) {
            NSWorkspace.shared.open(url)
        }
    }

    /// @brief Copies the full plain-text diagnostic error report to the macOS pasteboard.
    func copyErrorReportToClipboard() {
        var buf = [CChar](repeating: 0, count: 4096)
        _ = kilocw_get_error_plain_text(handle, &buf, buf.count)
        let text = String(cString: buf)
        NSPasteboard.general.clearContents()
        NSPasteboard.general.setString(text, forType: .string)
        showWatchdogToast("Diagnostic report copied to clipboard")
    }

    /// @brief Dismisses the active error banner and clears `ErrorReporter` state.
    func dismissErrorReport() {
        kilocw_clear_error_report(handle)
        activeErrorComponent = ""
        activeErrorSummary = ""
        audioStatusMessage = ""
        hasActiveErrorReport = false
    }

    /// @brief Toggles live CoreAudio RX capture ON/OFF from the top audio bar Start/Stop button.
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

    /// @brief Selects a CoreAudio `AudioDeviceID`, updates routing/monitor policy, and restarts live capture if running.
    /// @param devID Target CoreAudio `AudioDeviceID`.
    /// @param applyMonitorDefault When `true`, applies the feedback-safe speaker monitor default for this device.
    /// @param userInitiated When `true`, marks an explicit user pick so lower-priority auto-routing won't override it.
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
                if activeErrorComponent == "CoreAudio" {
                    dismissErrorReport()
                }
                kilocw_mark_audio_stream_started(handle)
            case .failure(let err):
                isAudioRunning = false
                let nsErr = err as NSError
                let stack = (nsErr.userInfo["NSExceptionCallStack"] as? String) ?? ""
                let devName = inputDevices.first(where: { $0.deviceID == devID })?.name ?? "Device \(devID)"
                audioStatusMessage = "Audio error: \(err.localizedDescription)"
                reportSystemError(
                    component: "CoreAudio",
                    summary: err.localizedDescription,
                    details: "Switch device failed: \(devName) (ID=\(devID))\nDomain: \(nsErr.domain) Code: \(nsErr.code)\(stack.isEmpty ? "" : "\n\nCall Stack:\n\(stack)")"
                )
            }
        }
    }

    // MARK: - Built-in Test Signal (700 Hz or 200 Hz offline verification)

    /// @brief Enables or disables the synthetic offline CW test signal generator (`CQ CQ DE KD8UFZ K`).
    /// @param enabled `true` to inject synthetic CW into the DSP decoder and speaker output; `false` to stop.
    func setTestSignal(_ enabled: Bool) {
        isTestSignalOn = enabled
        if enabled {
            configureTestSignalPitch(testSignalFreqHz)
        }
        kilocw_set_test_signal_enabled(handle, enabled)
        syncOutputEngineLifecycle()
    }

    /// @brief Toggles the synthetic offline CW test signal ON/OFF.
    func toggleTestSignal() {
        setTestSignal(!isTestSignalOn)
    }

    /// @brief Configures the synthetic CW test signal tone pitch (clamped to `[200, 1200]` Hz) at 20 WPM.
    /// @param hz Desired test tone frequency in Hz.
    func configureTestSignalPitch(_ hz: Float) {
        testSignalFreqHz = min(max(hz, KILOCW_WATERFALL_MIN_HZ), KILOCW_WATERFALL_MAX_HZ)
        "CQ CQ DE KD8UFZ KD8UFZ K   ".withCString { msg in
            kilocw_configure_test_signal(handle, testSignalFreqHz, 20.0, msg)
        }
    }

    // MARK: - Waterfall & Decoder Control (200 - 1,200 Hz)

    /// @brief Locks the narrowband CW decoder bandpass filter and TX sidetone oscillator to `hz` (clamped to `[200, 1200]` Hz).
    /// @param hz Target CW carrier frequency in Hz.
    func setLockFrequency(_ hz: Float) {
        let prev = lockFreqHz
        let clamped = min(max(hz, KILOCW_WATERFALL_MIN_HZ), KILOCW_WATERFALL_MAX_HZ)
        lockFreqHz = clamped
        kilocw_set_lock_frequency(handle, clamped)
        kilocw_set_sidetone_frequency(handle, clamped)
        if autoClearChatOnSignalLock && abs(clamped - prev) >= max(40.0, filterBandwidthHz * 0.35) {
            clearVisibleChat()
        }
    }

    /// @brief Updates the DSP bandpass filter bandwidth and waterfall cursor passband width (`200`–`750` Hz).
    /// @param bwHz Desired filter bandwidth in Hz.
    func setFilterBandwidthHz(_ bwHz: Float) {
        let clamped = min(max(bwHz, 200.0), 750.0)
        filterBandwidthHz = clamped
        kilocw_set_filter_bandwidth_hz(handle, clamped)
        UserDefaults.standard.set(clamped, forKey: "kilocw.filterBandwidthHz")
    }

    /// @brief Nudges the locked CW frequency by a signed offset (typically +/- 5 Hz from arrows or scroll wheel).
    /// @param deltaHz Signed frequency delta in Hz.
    func nudgeLockFrequency(_ deltaHz: Float) {
        let clamped = min(max(lockFreqHz + deltaHz, KILOCW_WATERFALL_MIN_HZ), KILOCW_WATERFALL_MAX_HZ)
        lockFreqHz = clamped
        kilocw_set_lock_frequency(handle, clamped)
        kilocw_set_sidetone_frequency(handle, clamped)
    }

    /// @brief Snaps the waterfall reticle and bandpass filter to `hz` (or the currently selected `sidetonePresetHz`).
    /// @param hz Optional override preset frequency in Hz; when `nil`, snaps to existing `sidetonePresetHz`.
    func snapToSidetonePreset(_ hz: Float? = nil) {
        if let preset = hz {
            sidetonePresetHz = preset
        }
        setLockFrequency(sidetonePresetHz)
    }

    /// @brief Locates the nearest identifiable CW signal peak above noise relative to the current cursor
    ///        and moves the waterfall center line dead-on to that signal frequency.
    func snapToNearestSignal() {
        var snapped: Float = lockFreqHz
        if kilocw_snap_to_nearest_signal(handle, &snapped) {
            let movedSignificantly = abs(snapped - lockFreqHz) >= max(25.0, filterBandwidthHz * 0.25)
            lockFreqHz = snapped
            kilocw_set_sidetone_frequency(handle, snapped)
            if autoClearChatOnSignalLock && movedSignificantly {
                clearVisibleChat()
            }
            let msg = "Snapped to signal at \(Int(snapped.rounded())) Hz"
            chatExportToast = msg
            DispatchQueue.main.asyncAfter(deadline: .now() + 2.2) { [weak self] in
                if self?.chatExportToast == msg { self?.chatExportToast = "" }
            }
        } else {
            let msg = "No signal peak above squelch"
            chatExportToast = msg
            DispatchQueue.main.asyncAfter(deadline: .now() + 2.2) { [weak self] in
                if self?.chatExportToast == msg { self?.chatExportToast = "" }
            }
        }
    }

    /// @brief Updates the adaptive noise-floor squelch threshold in dB on both UI state and `libkilocw_core`.
    /// @param db Threshold in dB (`6.0`–`24.0`).
    func setSquelchDb(_ db: Float) {
        squelchDb = db
        kilocw_set_squelch_db(handle, db)
    }

    /// @brief Left-Click Clear: clears ONLY the visible chat viewport while keeping session history intact in RAM.
    func clearVisibleChat() {
        kilocw_clear_visible_chat(handle)
        chatMessages = []
    }

    /// @brief Right-Click Delete All: permanently wipes both visible chat and underlying in-memory session history.
    func deleteAllChatMessages() {
        kilocw_clear_chat(handle)
        resolvedTokenCache.removeAll(keepingCapacity: true)
        chatMessages = []
    }

    /// @brief Legacy alias forwarding to viewport-only clear.
    func clearChat() {
        clearVisibleChat()
    }

    /// @brief Selects an amateur radio band from the interactive Band square dropdown and sets its standard CW frequency.
    func selectBandPreset(_ preset: BandPreset) {
        stickyFreqMhz = preset.defaultCwFreqMhz
        derivedBand = preset.band
    }

    /// @brief Prints the QSO logbook via native macOS `NSPrintOperation` for either ALL QSOs or a specific Contest.
    func printQsoLog(contestId: String? = nil) {
        let trimmedContest = contestId?.trimmingCharacters(in: .whitespacesAndNewlines).uppercased() ?? ""
        let targetRecords: [QsoRecordModel]
        let scopeTitle: String
        if trimmedContest.isEmpty {
            targetRecords = recentQsos
            scopeTitle = "ALL QSOs"
        } else {
            targetRecords = recentQsos.filter {
                $0.contestId.trimmingCharacters(in: .whitespacesAndNewlines).uppercased() == trimmedContest
            }
            scopeTitle = "CONTEST: \(trimmedContest)"
        }
        let opSummary = [myOperatorName, myGridSquare, myQth].filter { !$0.isEmpty }.joined(separator: " • ")
        QsoLogPrinter.printLog(
            records: targetRecords,
            scopeTitle: scopeTitle,
            stationCallsign: myCallsign,
            operatorSummary: opSummary
        )
    }

    /// @brief Exports the current ephemeral session chat transcript to a color-coded multi-page PDF via `PdfTranscriptExporter`.
    func exportChatPdf() {
        let stationMeta = [myOperatorName, myQth, myRig].filter { !$0.isEmpty }.joined(separator: " • ")
        if let msg = PdfTranscriptExporter.export(
            messages: chatMessages,
            recentQsos: recentQsos,
            utcDate: utcDate,
            stationCallsign: myCallsign,
            gridSquare: myGridSquare,
            operatorSummary: stationMeta,
            freqMhz: stickyFreqMhz,
            band: derivedBand,
            lockHz: lockFreqHz
        ) {
            chatExportToast = msg
            if msg.hasPrefix("Failed") {
                reportSystemError(
                    component: "PDFExport",
                    summary: msg,
                    details: "Failed rendering session chat transcript PDF (\(chatMessages.count) message(s))."
                )
            }
            DispatchQueue.main.asyncAfter(deadline: .now() + 3.5) { [weak self] in
                if self?.chatExportToast == msg {
                    self?.chatExportToast = ""
                }
            }
        }
    }

    // MARK: - Permanent TX Compose Bar, Keyer Presence Gate & Dual-Stage Esc

    /// @brief Focuses the cursor inside the permanent bottom TX entry bar (`Cmd+I` / `Ctrl+I`).
    func focusTxCompose() {
        isTxPaneOpen = true
        if isTextTxUnlocked {
            txFocusTrigger += 1
        }
    }

    /// @brief Legacy menu alias forwarding `Cmd+I` to focus the permanent bottom TX bar.
    func toggleTxPane() {
        focusTxCompose()
    }

    /// @brief Implements the dual-stage `Esc` safety workflow for the permanent bottom TX bar:
    ///        - Stage 1 (when a text field holds keyboard focus): releases focus while letting active FIFO TX finish.
    ///        - Stage 2 (when no text field holds focus and TX is active): immediately aborts keying + sends `0x18`.
    /// @return `true` if `Esc` performed an action and should be consumed by the key monitor; `false` otherwise.
    func handleEscapeKey() -> Bool {
        let firstResp = NSApp.keyWindow?.firstResponder
        let isEditing = (firstResp is NSTextView) || (firstResp is NSTextField)
        if isEditing {
            NSApp.keyWindow?.makeFirstResponder(nil)
            return true
        }
        if isTxTransmitting {
            abortTx()
            return true
        }
        return false
    }

    /// @brief Switches TX dispatch mode between `.sendOnEnter` and `.sendAsYouType` (SAIT) in `libkilocw_core`.
    /// @param mode Desired `TxModeOption`.
    func setTxMode(_ mode: TxModeOption) {
        txMode = mode
        saitEnabled = (mode == .sendAsYouType)
        kilocw_set_tx_mode(handle, Int32(mode.rawValue))
    }

    /// @brief Convenience setter toggling SAIT ("Send As I Text") live keying mode.
    /// @param enabled `true` for live per-character keying; `false` for Enter-buffered FIFO queue.
    func setSaitEnabled(_ enabled: Bool) {
        saitEnabled = enabled
        let mode: TxModeOption = enabled ? .sendAsYouType : .sendOnEnter
        txMode = mode
        kilocw_set_tx_mode(handle, Int32(mode.rawValue))
    }

    /// @brief Shows or hides the collapsible right-hand QSL / ADIF 3.1.4 logger pane (`Cmd+L`).
    func toggleQsoLogger() {
        isQsoLoggerVisible.toggle()
    }

    /// @brief Sets manual TX character speed (`5`–`45` WPM) and automatically disengages RX-to-TX speed sync.
    /// @param wpm Desired transmit speed in words per minute.
    func setTxWpm(_ wpm: Float) {
        let clamped = min(max(wpm, 5.0), 45.0)
        txWpm = clamped
        txSyncToRx = false
        kilocw_set_tx_sync_to_rx(handle, false)
        kilocw_set_tx_wpm(handle, clamped)
    }

    /// @brief Enables or disables automatic TX speed synchronization with the decoded RX station's WPM.
    /// @param sync `true` to lock TX speed to RX `estimatedWpm`; `false` for manual TX WPM control.
    func setTxSyncToRx(_ sync: Bool) {
        txSyncToRx = sync
        kilocw_set_tx_sync_to_rx(handle, sync)
        if sync {
            txWpm = kilocw_get_tx_wpm(handle)
        }
    }

    /// @brief Sets the built-in TX audio sidetone monitor gain clamped to `[0.0, 1.0]`.
    /// @param vol Target sidetone volume scalar.
    func setSidetoneVolume(_ vol: Float) {
        sidetoneVolume = min(max(vol, 0.0), 1.0)
        kilocw_set_sidetone_volume(handle, sidetoneVolume)
    }

    /// @brief Enqueues a trimmed uppercase CW text line into the C++ FIFO transmit queue (blocked if Presence Gate is locked).
    /// @param text Line of text to transmit in Enter-buffered mode.
    func enqueueTxLine(_ text: String) {
        guard isTextTxUnlocked else { return }
        let trimmed = text.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !trimmed.isEmpty else { return }
        if !outputAudioActive {
            outputAudioActive = audioManager.startOutput(deviceID: selectedOutputDeviceID)
        }
        _ = trimmed.withCString { kilocw_tx_enqueue_line(handle, $0) }
        isTxTransmitting = true
        refreshTxQueueSnapshot()
    }

    /// @brief Streams a single ASCII character immediately to the live CW keyer in SAIT mode (blocked if Presence Gate is locked).
    /// @param ch Single typed character to key out.
    func sendLiveTxChar(_ ch: Character) {
        guard isTextTxUnlocked else { return }
        guard let ascii = ch.asciiValue else { return }
        if !outputAudioActive {
            outputAudioActive = audioManager.startOutput(deviceID: selectedOutputDeviceID)
        }
        _ = kilocw_tx_append_live_char(handle, CChar(bitPattern: ascii))
        isTxTransmitting = true
        refreshTxQueueSnapshot()
    }

    /// @brief Immediately aborts active CW keying, flushes the FIFO queue, and sends hardware key-up / `0x18` buffer clear.
    func abortTx() {
        kilocw_tx_abort(handle)
        isTxTransmitting = false
        syncOutputEngineLifecycle()
        refreshTxQueueSnapshot()
    }

    /// @brief Clears completed/aborted entries from the C++ TX queue history list.
    func clearTxHistory() {
        kilocw_tx_clear_history(handle)
        refreshTxQueueSnapshot()
    }

    // MARK: - Keyer Device Registry, USB Hot-Plug & Simulated Keyer

    /// @brief Queries `libkilocw_core` for all built-in hardware keyer profiles and populates `keyerProfiles`.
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

    /// @brief Enables or disables the offline simulated KiloCW USB keyer (unlocks Text TX & activates Priority 1 Hub badge).
    /// @param enabled `true` to simulate a connected KiloCW USB Keyer Hub; `false` to restore real hardware status.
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

    /// @brief Toggles the offline simulated KiloCW USB keyer ON/OFF (`Cmd+Shift+K`).
    func toggleSimulatedKiloCwKeyer() {
        setSimulatedKiloCwKeyer(!isSimulatedKiloCwKeyer)
    }

    /// @brief Updates and persists the Keyer Presence Gate interlock setting.
    /// @param enabled `true` to lock out text TX when no USB keyer is connected; `false` to allow software sidetone TX.
    func setKeyerPresenceGate(_ enabled: Bool) {
        keyerPresenceGateEnabled = enabled
        kilocw_set_keyer_presence_gate(handle, enabled)
        saveSettings()
    }

    /// @brief Rescans IOKit `/dev/cu.*` serial ports and auto-probes USB devices against the C++ Keyer Registry.
    ///        When a keyer verifies, automatically routes its paired CoreAudio input device.
    func refreshSerialPortsAndAutoProbe() {
        serialPorts = SerialPortEnumerator.listPorts()
        if selectedSerialPort.isEmpty || !serialPorts.contains(where: { $0.path == selectedSerialPort }) {
            selectedSerialPort = serialPorts.first?.path ?? ""
        }

        // Auto-probe connected USB devices against Keyer Registry (prioritizes KiloCW Hardware Keyer).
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

    /// @brief IOKit hot-plug handler: closes an unplugged keyer (re-engaging Presence Gate) or auto-probes new ones.
    private func handleUsbSerialHotPlug() {
        let currentPorts = SerialPortEnumerator.listPorts()
        serialPorts = currentPorts

        // Close the open handle if its serial node disappeared, re-engaging the presence gate.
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

    /// @brief Connects or disconnects the user-selected serial port and keyer profile from `KeyerSettingsPopover`.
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
            let errText = String(cString: errBuf)
            serialStatusMessage = errText
            reportSystemError(
                component: "SerialKeyer",
                summary: errText.isEmpty ? "Failed to connect USB keyer" : errText,
                details: "Port: \(selectedSerialPort)\nProfile: \(selectedKeyerProfileID)"
            )
        }
    }

    /// @brief Synchronizes all published keyer connection, handshake banner, and Presence Gate flags from `libkilocw_core`.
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

    /// @brief Sanitizes a clicked RX CW token into an uppercase callsign (keeping `/P`, `/MM`, etc.) and stamps `qsoTimeOn`.
    /// @param token Raw decoded CW word tapped or context-clicked in `RxPaneView`.
    func captureTokenAsCallsign(_ token: String) {
        let clean = token.uppercased().trimmingCharacters(in: CharacterSet.alphanumerics.union(CharacterSet(charactersIn: "/")).inverted)
        guard !clean.isEmpty else { return }
        callsignInput = clean
        if qsoTimeOn.isEmpty {
            qsoTimeOn = utcTime
        }
    }

    /// @brief Populates the QSO Logger's `rstRcvdInput` field from a context-clicked RX token.
    /// @param token Decoded CW signal report token (e.g., `"599"`, `"5NN"`).
    func captureTokenAsRstRcvd(_ token: String) {
        let clean = token.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !clean.isEmpty else { return }
        rstRcvdInput = clean
    }

    /// @brief Appends a context-clicked RX token (such as operator name or QTH) onto `notesInput`.
    /// @param token Decoded CW token to append.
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

    /// @brief Auto-uppercases typed callsign input and automatically timestamps/clears `qsoTimeOn`.
    /// @param newValue Updated callsign text from `QsoLoggerView`.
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

    /// @brief Marshals active QSO form fields into `KiloCWQsoRecord`, atomically commits to the ADIF 3.1.4 logbook
    ///        (allowing `libkilocw_core` to auto-embed the active chat transcript into `<NOTES>`), clears transient inputs,
    ///        and returns focus to the Callsign field.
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
        writeCString(selectedMode.isEmpty ? "CW" : selectedMode, to: &rec.mode)
        writeCString(rstSentInput.isEmpty ? "599" : rstSentInput, to: &rec.rst_sent)
        writeCString(rstRcvdInput.isEmpty ? "599" : rstRcvdInput, to: &rec.rst_rcvd)
        writeCString(activeContestId, to: &rec.contest_id)
        writeCString(nameInput.trimmingCharacters(in: .whitespacesAndNewlines), to: &rec.name)
        writeCString(qthInput.trimmingCharacters(in: .whitespacesAndNewlines), to: &rec.qth)
        writeCString(notesInput.trimmingCharacters(in: .whitespacesAndNewlines), to: &rec.comment)
        // Leave rec.notes empty so core engine automatically embeds the active RX/TX chat transcript into ADIF <NOTES>.

        if kilocw_log_qso(handle, &rec) {
            callsignInput = ""
            nameInput = ""
            qthInput = ""
            notesInput = ""
            rstRcvdInput = "599"
            rstSentInput = "599"
            qsoTimeOn = ""
            if autoClearChatOnQsoLogged {
                clearVisibleChat()
            }
            reloadQsoState()
            refreshOrdnanceStatus()
            qsoFocusCallsignTrigger += 1
            showLogToast("Logged \(call) + transcript (<NOTES>)")
        } else {
            showLogToast("Failed writing ADIF log")
            reportSystemError(
                component: "ADIF",
                summary: "Failed writing QSO to ADIF 3.1.4 logbook",
                details: "Callsign: \(call)\nLog Path: \(logFilePath)"
            )
        }
    }

    /// @brief Sorted list of distinct non-empty `<CONTEST_ID>` values present in `recentQsos`.
    var loggedContestIDs: [String] {
        let ids = Set(recentQsos.map { $0.contestId.trimmingCharacters(in: .whitespaces) }.filter { !$0.isEmpty })
        return ids.sorted()
    }

    /// @brief Presents an `NSSavePanel` and exports the entire persistent logbook to ADIF 3.1.4 (`.adi`).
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
            if !ok {
                reportSystemError(component: "ADIF", summary: "ADIF export failed", details: "Destination: \(url.path)")
            }
        }
    }

    /// @brief Presents an `NSSavePanel` and exports only QSOs matching `contestId` to ADIF 3.1.4.
    /// @param contestId Target `<CONTEST_ID>` filter string (normalized to uppercase).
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
            if !ok {
                reportSystemError(component: "ADIF", summary: "Contest ADIF export failed (\(clean))", details: "Destination: \(url.path)")
            }
        }
    }

    /// @brief Presents an `NSSavePanel` and exports QSOs falling within `[startDate, endDate]` (UTC) to ADIF 3.1.4.
    /// @param startDate One endpoint of the inclusive UTC date interval.
    /// @param endDate Other endpoint of the inclusive UTC date interval (auto-ordered with `startDate`).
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
            if !ok {
                reportSystemError(component: "ADIF", summary: "Date range ADIF export failed (\(sStr)-\(eStr))", details: "Destination: \(url.path)")
            }
        }
    }

    /// @brief Displays a 3-second status toast inside `QsoLoggerView` (auto-clears only if still showing the same message).
    /// @param msg Confirmation or error text to show.
    private func showLogToast(_ msg: String) {
        logToastMessage = msg
        DispatchQueue.main.asyncAfter(deadline: .now() + 3.0) { [weak self] in
            if self?.logToastMessage == msg {
                self?.logToastMessage = ""
            }
        }
    }

    /// @brief Derives the ADIF amateur band string (e.g., `"40m"`, `"20m"`) from `stickyFreqMhz` via `kilocw_derive_band`.
    private func updateDerivedBand() {
        var buf = [CChar](repeating: 0, count: 16)
        stickyFreqMhz.withCString { kilocw_derive_band($0, &buf, buf.count) }
        derivedBand = String(cString: buf)
    }

    /// @brief Queries current UTC `YYYYMMDD` date and `HHMMSS` time from `libkilocw_core`.
    private func refreshUtcClock() {
        var dateBuf = [CChar](repeating: 0, count: 16)
        var timeBuf = [CChar](repeating: 0, count: 16)
        kilocw_current_utc(&dateBuf, dateBuf.count, &timeBuf, timeBuf.count)
        utcDate = String(cString: dateBuf)
        utcTime = String(cString: timeBuf)
    }

    /// @brief Reloads `qsoCount` and up to 250 recent `QsoRecordModel` entries from the persistent ADIF logbook.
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
                name: readCString(r.name),
                qth: readCString(r.qth),
                comment: readCString(r.comment),
                notes: readCString(r.notes)
            ))
        }
        recentQsos = list
    }

    // MARK: - Throttled Engine Poll (20 Hz Waterfall / 15 Hz UI Telemetry)

    /// @brief Drains FFT rows for demand-driven Metal waterfall redraws and rate-limits `@MainActor` UI meter/SNR/WPM updates to 15 Hz.
    private func pollEngine() {
        // Clock fallback synthesis when output audio is unavailable during offline test or TX.
        if !outputAudioActive && (isTestSignalOn || isTxTransmitting) {
            kilocw_render_tx_audio(handle, &fallbackTestAudioBuf, fallbackTestAudioBuf.count, 48000)
        }

        let wfCount = Int(kilocw_drain_waterfall_rows(handle, &wfScratch, 32))
        if wfCount > 0 {
            waterfallBuffer.push(flatRows: wfScratch, count: wfCount)
        }

        // Pull \x03<char> physical paddle echoes into the TX chat bubble.
        _ = kilocw_poll_keyer_paddle_echo(handle, nil, 0)

        // Publish visible chat changes ONLY on diff, pre-resolving RX tokens once per changed bubble.
        let chatCount = Int(kilocw_get_visible_chat_messages(handle, &chatScratch, chatScratch.count))
        var chatChanged = (chatCount != chatMessages.count)
        if !chatChanged {
            for i in 0..<chatCount {
                let m = chatScratch[i]
                if m.id != chatMessages[i].id || readCString(m.text) != chatMessages[i].text {
                    chatChanged = true
                    break
                }
            }
        }
        if chatChanged {
            var nextChat: [ChatMessageModel] = []
            nextChat.reserveCapacity(chatCount)
            for i in 0..<chatCount {
                let m = chatScratch[i]
                let isTx = (m.direction == 1)
                let txt = readCString(m.text)
                let tokens = isTx ? [] : resolveTokens(for: m.id, text: txt)
                nextChat.append(ChatMessageModel(
                    id: m.id,
                    isTx: isTx,
                    utcTime: readCString(m.utc_time),
                    freqMhz: readCString(m.freq_mhz),
                    band: readCString(m.band),
                    text: txt,
                    resolvedTokens: tokens
                ))
            }
            chatMessages = nextChat
        }

        // Rate-limit isolated TelemetryViewModel publishes to 15 Hz (zero EngineViewModel churn!).
        let now = ProcessInfo.processInfo.systemUptime
        guard (now - lastTelemetryPublishTime) >= (1.0 / 15.0) else {
            return
        }
        lastTelemetryPublishTime = now

        let m = kilocw_get_audio_metrics(handle)
        if abs(telemetry.rmsDb - m.rms_db) >= 0.25 { telemetry.rmsDb = m.rms_db }
        if abs(telemetry.peakDb - m.peak_db) >= 0.25 { telemetry.peakDb = m.peak_db }
        if abs(telemetry.rmsLinear - m.rms) >= 0.005 { telemetry.rmsLinear = m.rms }
        if abs(telemetry.peakLinear - m.peak) >= 0.005 { telemetry.peakLinear = m.peak }
        if telemetry.isClipping != m.clipping { telemetry.isClipping = m.clipping }

        let t = kilocw_get_telemetry(handle)
        if abs(telemetry.estimatedWpm - t.estimated_wpm) >= 0.2 { telemetry.estimatedWpm = t.estimated_wpm }
        if abs(telemetry.snrDb - t.snr_db) >= 0.2 { telemetry.snrDb = t.snr_db }
        if telemetry.isRxKeyDown != t.key_down { telemetry.isRxKeyDown = t.key_down }
        if telemetry.isSignalLocked != t.signal_locked { telemetry.isSignalLocked = t.signal_locked }

        let txNow = kilocw_tx_is_transmitting(handle)
        let txKeyNow = kilocw_tx_is_key_down(handle)
        let monMuteNow = kilocw_is_speaker_monitor_muted_by_tx(handle)
        if isTxTransmitting != txNow {
            isTxTransmitting = txNow
            if !txNow {
                syncOutputEngineLifecycle()
            }
        }
        if telemetry.isTxKeyDown != txKeyNow { telemetry.isTxKeyDown = txKeyNow }
        if telemetry.isSpeakerMonitorTxMuted != monMuteNow { telemetry.isSpeakerMonitorTxMuted = monMuteNow }
        if txSyncToRx {
            let nextWpm = kilocw_get_tx_wpm(handle)
            if abs(txWpm - nextWpm) >= 0.5 { txWpm = nextWpm }
        }
        if txNow || !txQueueItems.isEmpty {
            refreshTxQueueSnapshot()
        }
    }

    /// @brief Copies the latest TX FIFO queue snapshot from `libkilocw_core` into `txQueueItems` if changed.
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

    /// @brief Copies a UTF-8 Swift `String` into a fixed-size C `char[N]` tuple, zero-filling and null-terminating.
    /// @param str Source Swift string.
    /// @param tuple Inout C struct fixed-length char array tuple.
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

    /// @brief Decodes a null-terminated C `char[N]` tuple field imported from `kilocw_bridge.h` into a Swift `String`.
    /// @param tuple Fixed-length C char array tuple field.
    /// @return Decoded Swift `String`.
    private func readCString<T>(_ tuple: T) -> String {
        var copy = tuple
        return withUnsafeBytes(of: &copy) { rawBuf in
            let ptr = rawBuf.bindMemory(to: CChar.self)
            return String(cString: ptr.baseAddress!)
        }
    }
}
