//---------------------------------------------
// @file: core/include/kilocw/types.hpp
// @author: John Durham (KD8UFZ)
// @date: 2026-12-06
// @description: Core constants, enumerations, and plain data structures shared across the KiloCW DSP, keyer, chat, and ADIF logging subsystems.
// @license: SPDX-License-Identifier: GPL-3.0-or-later
//---------------------------------------------

#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace kilocw {

/// @brief Semantic version string for the KiloCW core library.
inline constexpr const char* kVersionString = "0.1.7-alpha";

/// @brief Default audio sample rate in Hertz used by the RX and TX pipelines.
inline constexpr int kDefaultSampleRate = 48000;

/// @brief Lower frequency bound in Hertz displayed on the RX CW waterfall.
inline constexpr float kWaterfallMinHz = 200.0f;

/// @brief Upper frequency bound in Hertz displayed on the RX CW waterfall.
inline constexpr float kWaterfallMaxHz = 1200.0f;

/// @brief Number of discrete frequency bins per rendered waterfall row.
inline constexpr size_t kWaterfallBins = 256;

/// @brief Minimum supported Morse code speed in words per minute (WPM).
inline constexpr float kMinWpm = 5.0f;

/// @brief Maximum supported Morse code speed in words per minute (WPM).
inline constexpr float kMaxWpm = 45.0f;

/// @brief Default CW sidetone and initial RX decoder lock pitch in Hertz.
inline constexpr float kDefaultSidetoneHz = 700.0f;

/// @brief Default transmit keying speed in words per minute (WPM).
inline constexpr float kDefaultTxWpm = 20.0f;

/// @brief Transmit text entry behavior for the TX FIFO queue.
enum class TxSendMode : int {
    /// @brief Buffer a complete operator line and enqueue it only when Enter/Send is triggered.
    SendOnEnter = 0,
    /// @brief Key each typed character immediately into the active live transmission stream.
    SendAsYouType = 1,
};

/// @brief Lifecycle state of an entry in the transmit FIFO queue.
enum class TxItemState : int {
    /// @brief Waiting in the FIFO behind earlier items.
    Queued = 0,
    /// @brief Currently being keyed on air / sidetone.
    Sending = 1,
    /// @brief Fully transmitted without interruption.
    Sent = 2,
    /// @brief Cancelled mid-transmission or flushed by an operator abort.
    Aborted = 3,
};

/// @brief Classification of physical audio capture hardware for priority routing.
/// @details Used by platform audio HALs to distinguish integrated TRRS jacks,
/// generic USB codecs, the proprietary KiloCW hub, and third-party radio interfaces.
enum class AudioSourceType : int {
    /// @brief Unclassified or unrecognized audio input source.
    Unknown = 0,
    /// @brief Type A: Built-in 3.5 mm TRRS headset/mic jack or internal microphone.
    BuiltInTrrs = 1,       // Type A: Built-in 3.5mm TRRS Headset/Mic Jack or Internal Mic
    /// @brief Type B: Generic class-compliant USB audio capture device.
    UsbAudio = 2,          // Type B: Generic USB Audio Device
    /// @brief Type C: Proprietary KiloCW USB Keyer Hub with integrated TRS audio.
    KiloCwHardware = 3,    // Type C: Proprietary KiloCW USB Keyer Hub
    /// @brief Priority 2: Supported third-party keyer or radio interface (Digirig, SignaLink, WinKeyer).
    ThirdPartyRadio = 4,   // Priority 2: Supported 3rd-Party Keyer / Radio Interface (Digirig, Signalink, WinKeyer)
};

/// @brief Low-level signaling mechanism used to key a transmitter or monitor sidetone.
enum class KeyerBackend : int {
    /// @brief Audio sidetone monitoring only; no external hardware keying.
    SidetoneOnly = 0,
    /// @brief Key transmitter via RS-232/USB-serial DTR modem control line.
    SerialDtr = 1,
    /// @brief Key transmitter via RS-232/USB-serial RTS modem control line.
    SerialRts = 2,
    /// @brief Key transmitter via ASCII/binary serial protocol commands only.
    SerialProtocol = 3,
    /// @brief Key transmitter via combined serial protocol commands and DTR/RTS modem lines.
    SerialCombined = 4,
    /// @brief K1EL WinKeyer Host Mode binary protocol.
    WinKeyer = 5,
    /// @brief Proprietary KiloCW native 115200-baud keyer hub protocol.
    KiloCwNative = 6,
    /// @brief Software-simulated KiloCW hardware keyer for offline testing.
    SimulatedKiloCw = 7,
};

/// @brief High-level wire protocol family associated with a declarative keyer profile.
enum class KeyerProtocol : int {
    /// @brief No hardware keyer protocol active.
    None = 0,
    /// @brief Proprietary 115200-baud ASCII/binary KiloCW protocol with paired TRS USB audio.
    KiloCwNative = 1,   // 115200 baud ASCII/binary protocol + paired TRS USB audio
    /// @brief K1EL WinKeyer USB / WKUSB-AF / WKmini (1200 baud, 8N2 Host Mode).
    WinKeyer = 2,       // K1EL WinKeyer USB / WKUSB-AF / WKmini (1200 8N2 Host Mode)
    /// @brief Generic USB-serial DTR-key / RTS-PTT interface (e.g., Digirig or optocoupler cable).
    SerialDtrRts = 3,   // Generic USB-Serial DTR-key / RTS-PTT (Digirig, optocoupler cable)
    /// @brief Offline simulated KiloCW hardware keyer for UI and presence-gate verification.
    SimulatedKiloCw = 4 // Offline simulated KiloCW Hardware Keyer for testing
};

/// @brief Visual color palette presets for rendering the RX waterfall display.
enum class WaterfallColorMap : int {
    /// @brief High-contrast thermal phosphor gradient (black -> blue -> gold -> white).
    PhosphorThermal = 0,
    /// @brief Low-glare night cyan spectrum gradient.
    NightCyan = 1,
    /// @brief Classic monochrome CRT green phosphor gradient.
    MonochromeGreen = 2,
    /// @brief Vintage amber monochrome phosphor gradient.
    AmberClassic = 3,
};

/// @brief Traffic direction for an entry in the ephemeral session chat transcript.
enum class ChatDirection : int {
    /// @brief Decoded incoming on-air CW text.
    Rx = 0,
    /// @brief Locally transmitted operator CW text.
    Tx = 1,
};

/// @brief Real-time audio level and clipping telemetry computed over the RX input stream.
struct AudioMetrics {
    /// @brief Linear root-mean-square (RMS) amplitude in [0.0, 1.0].
    float rms = 0.0f;
    /// @brief Linear peak-hold amplitude in [0.0, 1.0].
    float peak = 0.0f;
    /// @brief RMS level expressed in decibels full scale (dBFS), floored at -96.0 dBFS.
    float rms_db = -96.0f;
    /// @brief Peak level expressed in decibels full scale (dBFS), floored at -96.0 dBFS.
    float peak_db = -96.0f;
    /// @brief True while recent input samples have reached or exceeded full-scale clipping.
    bool clipping = false;
};

/// @brief Live diagnostic snapshot of the adaptive CW decoder and tone detector state.
struct DecoderTelemetry {
    /// @brief Current Goertzel / bandpass lock frequency in Hertz.
    float locked_freq_hz = kDefaultSidetoneHz;
    /// @brief Continuously tracked remote sender speed in words per minute (WPM).
    float estimated_wpm = 20.0f;
    /// @brief Estimated signal-to-noise ratio of the locked tone in decibels.
    float snr_db = 0.0f;
    /// @brief Smoothed envelope magnitude at the locked tone frequency.
    float signal_level = 0.0f;
    /// @brief Adaptive lower-percentile noise floor estimate.
    float noise_floor = 0.0f;
    /// @brief Upper Schmitt-trigger key-down detection threshold.
    float threshold = 0.0f;
    /// @brief True when the debounced CW detector currently senses mark (key-down).
    bool key_down = false;
    /// @brief True when SNR exceeds the active squelch gate and signal lock is valid.
    bool signal_locked = false;
};

/// @brief Represents one queued, active, completed, or aborted line in the TX FIFO.
struct TxQueueItem {
    /// @brief Monotonically increasing unique identifier assigned upon enqueue.
    uint64_t id = 0;
    /// @brief Full uppercase/normalized text payload to transmit.
    std::string text;
    /// @brief Current transmission lifecycle state.
    TxItemState state = TxItemState::Queued;
    /// @brief Number of characters from `text` already keyed out.
    size_t chars_sent = 0;
};

/// @brief Single chat-bubble entry stored in the RAM-only RX/TX session transcript.
struct ChatMessage {
    /// @brief Monotonically increasing message identifier within the current session.
    uint64_t id = 0;
    /// @brief Indicates whether this bubble contains received (RX) or sent (TX) CW text.
    ChatDirection direction = ChatDirection::Rx;
    /// @brief UTC wall-clock timestamp formatted as `"HH:MMZ"`.
    std::string utc_time;  // "HH:MMZ"
    /// @brief Accumulated Morse text content for this conversational turn.
    std::string text;
    /// @brief Operating frequency in megahertz at the time the bubble was opened.
    std::string freq_mhz;
    /// @brief Amateur radio band designation (e.g. `"40m"`) derived from `freq_mhz`.
    std::string band;
};

/// @brief Persistent operator & station profile auto-populated into ADIF 3.1.4 exports, PDF headers, and TX macros.
struct StationProfile {
    /// @brief Operator station callsign (`<STATION_CALLSIGN>`), e.g. `"KD8UFZ"`.
    std::string station_callsign;
    /// @brief Operator name (`<OPERATOR>`), e.g. `"John Durham"`.
    std::string operator_name;
    /// @brief 4- or 6-character Maidenhead grid square (`<MY_GRIDSQUARE>`), e.g. `"EM79"`.
    std::string my_gridsquare;
    /// @brief City & state / QTH description, e.g. `"Dayton, OH"`.
    std::string my_qth;
    /// @brief Transceiver / rig description (`<MY_RIG>`), e.g. `"YouKits HB-1B Mk3"`.
    std::string my_rig;
    /// @brief Antenna description, e.g. `"EFHW 40-10m"`.
    std::string my_antenna;
    /// @brief Transmit power in Watts (`<TX_PWR>`), e.g. `"5"`.
    std::string tx_pwr;
    /// @brief Operator CQ Zone (`<MY_CQ_ZONE>`), e.g. `"4"`.
    std::string my_cq_zone;
    /// @brief Operator ITU Zone (`<MY_ITU_ZONE>`), e.g. `"8"`.
    std::string my_itu_zone;
    /// @brief Display timezone preference (`"UTC"` default, or `"LOCAL"`).
    std::string timezone_mode = "UTC";
};

/// @brief Amateur radio QSO log entry serialized to and parsed from ADIF 3.1.4 files.
struct QsoRecord {
    /// @brief Contacted station callsign (`<CALL>`).
    std::string callsign;
    /// @brief UTC QSO start date in `YYYYMMDD` format (`<QSO_DATE>`).
    std::string qso_date;    // YYYYMMDD (UTC)
    /// @brief UTC QSO start time in `HHMMSS` format (`<TIME_ON>`).
    std::string time_on;     // HHMMSS (UTC)
    /// @brief UTC QSO end time in `HHMMSS` format (`<TIME_OFF>`).
    std::string time_off;    // HHMMSS (UTC)
    /// @brief Operating frequency string in megahertz, e.g. `"7.030"` (`<FREQ>`).
    std::string freq_mhz;    // e.g. "7.030"
    /// @brief Amateur band name, e.g. `"40m"` (`<BAND>`).
    std::string band;        // e.g. "40m"
    /// @brief Operating mode string, typically `"CW"` (`<MODE>`).
    std::string mode;        // "CW"
    /// @brief Signal report sent to the remote station, e.g. `"599"` (`<RST_SENT>`).
    std::string rst_sent;    // "599"
    /// @brief Signal report received from the remote station, e.g. `"599"` (`<RST_RCVD>`).
    std::string rst_rcvd;    // "599"
    /// @brief Optional contest identifier (`<CONTEST_ID>`), e.g. `"POTA"`, `"CWT"`, `"FIELD-DAY"`.
    std::string contest_id;  // Optional ADIF <CONTEST_ID> (e.g. "POTA", "CWT", "FIELD-DAY")
    /// @brief Short single-line operator comment such as name or QTH (`<COMMENT>`).
    std::string comment;     // Operator Name / QTH / quick notes (<COMMENT>)
    /// @brief Multi-line QSO notes, typically auto-populated with the active RX/TX chat transcript (`<NOTES>`).
    std::string notes;       // Auto-attached RX/TX chat transcript (<NOTES>)
    /// @brief Logging station callsign (`<STATION_CALLSIGN>`).
    std::string station_callsign;
    /// @brief Logging operator name (`<OPERATOR>`).
    std::string operator_name;
    /// @brief Logging station grid square (`<MY_GRIDSQUARE>`).
    std::string my_gridsquare;
    /// @brief Logging station transceiver (`<MY_RIG>`).
    std::string my_rig;
    /// @brief Logging station TX power in watts (`<TX_PWR>`).
    std::string tx_pwr;
    /// @brief Logging station CQ zone (`<MY_CQ_ZONE>`).
    std::string my_cq_zone;
    /// @brief Logging station ITU zone (`<MY_ITU_ZONE>`).
    std::string my_itu_zone;
};

/// @brief Consolidated status snapshot of hardware keyer connectivity and TX gating.
struct KeyerStatus {
    /// @brief True when either a physical serial keyer or the simulated keyer is active.
    bool connected = false;
    /// @brief True when the offline simulated KiloCW hardware keyer is enabled.
    bool simulated = false;
    /// @brief True when the Keyer Presence Gate requires a connected keyer to permit text TX.
    bool presence_gate_enabled = true;
    /// @brief True when text transmission is currently permitted (gate bypassed or keyer connected).
    bool text_tx_unlocked = false;
    /// @brief Active wire protocol family of the connected keyer.
    KeyerProtocol protocol = KeyerProtocol::None;
    /// @brief Registry profile identifier of the connected keyer (e.g. `"kilocw_native"`).
    std::string profile_id;
    /// @brief Human-readable profile display name shown in the UI.
    std::string profile_name;
    /// @brief OS serial device path (e.g. `"/dev/cu.usbmodem..."`) or `"SIMULATED"`.
    std::string device_path;
    /// @brief Firmware identification banner returned during handshake, if supported.
    std::string firmware_banner;
    /// @brief Substring hint used to auto-pair the keyer's integrated USB audio input.
    std::string paired_audio_hint;
    /// @brief True if the active hardware keyer includes a built-in TRS-to-USB audio codec.
    bool has_integrated_trs_audio = false;
    /// @brief Most recent error message from serial open, handshake, or I/O operations.
    std::string last_error;
};

}  // namespace kilocw
