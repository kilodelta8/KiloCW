// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 John Durham (KD8UFZ)

#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace kilocw {

inline constexpr int kDefaultSampleRate = 48000;
inline constexpr float kWaterfallMinHz = 300.0f;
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

enum class KeyerBackend : int {
    SidetoneOnly = 0,
    SerialDtr = 1,
    SerialRts = 2,
    SerialProtocol = 3,
    SerialCombined = 4,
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

struct QsoRecord {
    std::string callsign;
    std::string qso_date;  // YYYYMMDD (UTC)
    std::string time_on;   // HHMMSS (UTC)
    std::string time_off;  // HHMMSS (UTC)
    std::string freq_mhz;  // e.g. "7.030"
    std::string band;      // e.g. "40m"
    std::string mode;      // "CW"
    std::string rst_sent;  // "599"
    std::string rst_rcvd;  // "599"
    std::string comment;
};

}  // namespace kilocw
