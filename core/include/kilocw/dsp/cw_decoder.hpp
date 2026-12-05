// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 John Durham (KD8UFZ)

#pragma once

#include <cstddef>
#include <deque>
#include <functional>
#include <string>
#include <vector>

#include "kilocw/types.hpp"

namespace kilocw::dsp {

// Adaptive CW Morse decoder with 5-45 WPM tracking and noise-floor AGC/squelch.
class CwDecoder {
public:
    using TextCallback = std::function<void(const std::string&)>;

    explicit CwDecoder(float frame_ms = 4.0f);

    void reset();
    void set_frame_ms(float frame_ms);
    void set_squelch_db(float snr_db);
    float squelch_db() const noexcept { return squelch_db_; }

    void set_text_callback(TextCallback cb) { text_cb_ = std::move(cb); }

    // Feed one envelope magnitude sample from Goertzel/detector, along with optional
    // broadband input RMS to suppress out-of-band adjacent-channel filter bleed.
    void process_envelope(float magnitude, float broadband_rms = 0.0f);

    // Flush any pending Morse character (e.g. on stop).
    void flush();

    float estimated_wpm() const noexcept { return 1200.0f / dit_ms_; }
    float dit_ms() const noexcept { return dit_ms_; }
    float snr_db() const noexcept { return snr_db_; }
    float signal_level() const noexcept { return smooth_env_; }
    float noise_floor() const noexcept { return noise_floor_; }
    float threshold() const noexcept { return thresh_high_; }
    bool key_down() const noexcept { return debounced_key_down_; }
    bool signal_locked() const noexcept { return signal_locked_; }

private:
    void update_adaptive_levels(float env);
    void on_mark_complete(float duration_ms);
    void update_wpm_from_marks();
    void emit_current_pattern();
    void emit_text(const std::string& text);

    float frame_ms_ = 4.0f;
    float squelch_db_ = 6.5f;  // minimum SNR above noise floor to gate key-down
    float squelch_ratio_ = 2.113f;

    // Envelope & percentile noise-floor/signal-peak AGC
    float smooth_env_ = 0.0f;
    float noise_floor_ = 5e-4f;
    float signal_peak_ = 1e-3f;
    float fast_peak_ = 5e-4f;
    float prev_env_ = 0.0f;
    float prev2_env_ = 0.0f;
    float thresh_high_ = 1e-3f;
    float thresh_low_ = 6e-4f;
    float snr_db_ = 0.0f;
    bool signal_locked_ = false;

    // 3.2-second rolling window (160 buckets of 20 ms each) so even 5 WPM
    // dahs (720 ms) and word spaces (1680 ms) never distort p15/p95 estimates.
    static constexpr size_t kHistoryBuckets = 160;
    static constexpr size_t kFramesPerBucket = 5;  // 5 * 4 ms = 20 ms
    std::vector<float> env_ring_;
    size_t env_ring_idx_ = 0;
    size_t env_ring_count_ = 0;
    float bucket_accum_ = 0.0f;
    size_t bucket_frames_ = 0;
    std::vector<float> scratch_sort_;

    // Schmitt trigger + glitch debounce state
    bool raw_key_down_ = false;
    bool debounced_key_down_ = false;
    float pending_state_ms_ = 0.0f;
    float current_state_ms_ = 0.0f;
    float quiet_frames_ms_ = 0.0f;

    // Adaptive timing (5-45 WPM -> dit in [26.67, 240.0] ms)
    float dit_ms_ = 60.0f;  // initial 20 WPM
    std::deque<float> recent_marks_;
    static constexpr size_t kMaxMarkHistory = 24;

    std::string current_pattern_;
    bool word_space_emitted_ = true;
    bool has_emitted_char_ = false;

    TextCallback text_cb_;
};

}  // namespace kilocw::dsp
