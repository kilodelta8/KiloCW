// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 John Durham (KD8UFZ)

#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace kilocw {

inline constexpr const char* kVersionString = "0.0.4-alpha";
inline constexpr int kDefaultSampleRate = 48000;
inline constexpr float kWaterfallMinHz = 200.0f;
inline constexpr float kWaterfallMaxHz = 1200.0f;
inline constexpr size_t kWaterfallBins = 256;
inline constexpr float kMinWpm = 5.0f;
inline constexpr float kMaxWpm = 45.0f;
inline constexpr float kDefaultSidetoneHz = 700.0f;
inline constexpr float kDefaultTxWpm = 20.0f;

enum class TxSendMode : int {
    SendOnEnter = 0,
    SendAsYouType = 1,
};

enum class TxItemState : int {
    Queued = 0,
    Sending = 1,
    Sent = 2,
    Aborted = 3,
};

enum class AudioSourceType : int {
    Unknown = 0,
    BuiltInTrrs = 1,       // Type A: Built-in 3.5mm TRRS Headset/Mic Jack or Internal Mic
    UsbAudio = 2,          // Type B: Generic USB Audio Device
    KiloCwHardware = 3,    // Type C: Proprietary KiloCW USB Keyer Hub
    ThirdPartyRadio = 4,   // Priority 2: Supported 3rd-Party Keyer / Radio Interface (Digirig, Signalink, WinKeyer)
};

enum class KeyerBackend : int {
    SidetoneOnly = 0,
    SerialDtr = 1,
    SerialRts = 2,
    SerialProtocol = 3,
    SerialCombined = 4,
    WinKeyer = 5,
    KiloCwNative = 6,
    SimulatedKiloCw = 7,
};

enum class KeyerProtocol : int {
    None = 0,
    KiloCwNative = 1,   // 115200 baud ASCII/binary protocol + paired TRS USB audio
    WinKeyer = 2,       // K1EL WinKeyer USB / WKUSB-AF / WKmini (1200 8N2 Host Mode)
    SerialDtrRts = 3,   // Generic USB-Serial DTR-key / RTS-PTT (Digirig, optocoupler cable)
    SimulatedKiloCw = 4 // Offline simulated KiloCW Hardware Keyer for testing
};

enum class WaterfallColorMap : int {
    PhosphorThermal = 0,
    NightCyan = 1,
    MonochromeGreen = 2,
    AmberClassic = 3,
};

enum class ChatDirection : int {
    Rx = 0,
    Tx = 1,
};

struct AudioMetrics {
    float rms = 0.0f;
    float peak = 0.0f;
    float rms_db = -96.0f;
    float peak_db = -96.0f;
    bool clipping = false;
};

struct DecoderTelemetry {
    float locked_freq_hz = kDefaultSidetoneHz;
    float estimated_wpm = 20.0f;
    float snr_db = 0.0f;
    float signal_level = 0.0f;
    float noise_floor = 0.0f;
    float threshold = 0.0f;
    bool key_down = false;
    bool signal_locked = false;
};

struct TxQueueItem {
    uint64_t id = 0;
    std::string text;
    TxItemState state = TxItemState::Queued;
    size_t chars_sent = 0;
};

struct ChatMessage {
    uint64_t id = 0;
    ChatDirection direction = ChatDirection::Rx;
    std::string utc_time;  // "HH:MMZ"
    std::string text;
    std::string freq_mhz;
    std::string band;
};

struct QsoRecord {
    std::string callsign;
    std::string qso_date;    // YYYYMMDD (UTC)
    std::string time_on;     // HHMMSS (UTC)
    std::string time_off;    // HHMMSS (UTC)
    std::string freq_mhz;    // e.g. "7.030"
    std::string band;        // e.g. "40m"
    std::string mode;        // "CW"
    std::string rst_sent;    // "599"
    std::string rst_rcvd;    // "599"
    std::string contest_id;  // Optional ADIF <CONTEST_ID> (e.g. "POTA", "CWT", "FIELD-DAY")
    std::string comment;     // Operator Name / QTH / quick notes (<COMMENT>)
    std::string notes;       // Auto-attached RX/TX chat transcript (<NOTES>)
};

struct KeyerStatus {
    bool connected = false;
    bool simulated = false;
    bool presence_gate_enabled = true;
    bool text_tx_unlocked = false;
    KeyerProtocol protocol = KeyerProtocol::None;
    std::string profile_id;
    std::string profile_name;
    std::string device_path;
    std::string firmware_banner;
    std::string paired_audio_hint;
    bool has_integrated_trs_audio = false;
    std::string last_error;
};

}  // namespace kilocw
