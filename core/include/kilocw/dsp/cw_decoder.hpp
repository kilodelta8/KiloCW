//---------------------------------------------
// @file: core/include/kilocw/dsp/cw_decoder.hpp
// @author: John Durham (KD8UFZ)
// @date: 2026-12-06
// @description: Adaptive 5-45 WPM Morse code decoder featuring percentile noise-floor AGC, Schmitt-trigger debouncing, and timing estimation.
// @license: SPDX-License-Identifier: GPL-3.0-or-later
//---------------------------------------------

#pragma once

#include <cstddef>
#include <deque>
#include <functional>
#include <string>
#include <vector>

#include "kilocw/types.hpp"

namespace kilocw::dsp {

/// @brief Adaptive CW Morse decoder with 5-45 WPM tracking and noise-floor AGC/squelch.
/// @details Consumes periodic tone envelope frames (typically 4 ms each from `GoertzelDetector`),
/// tracks signal peak and lower-percentile noise floor over a 3.2-second sliding window, applies
/// hysteresis thresholding and glitch debouncing, clusters mark durations to estimate sender WPM,
/// and decodes completed dot/dash patterns through `MorseTable`.
class CwDecoder {
public:
    /// @brief Callback type invoked whenever decoded characters or word spaces are emitted.
    using TextCallback = std::function<void(const std::string&)>;

    /// @brief Constructs a CW decoder with the specified envelope frame cadence.
    /// @param frame_ms Duration of each envelope input frame in milliseconds (default 4.0 ms).
    explicit CwDecoder(float frame_ms = 4.0f);

    /// @brief Resets adaptive AGC history, Schmitt-trigger state, WPM estimator, and pending Morse pattern.
    void reset();

    /// @brief Updates the envelope frame duration in milliseconds when sample rate or block size changes.
    /// @param frame_ms Duration of each envelope input frame in milliseconds.
    void set_frame_ms(float frame_ms);

    /// @brief Sets the minimum signal-to-noise ratio (in dB) required to open the CW squelch gate.
    /// @param snr_db Squelch threshold in decibels above the estimated noise floor.
    void set_squelch_db(float snr_db);

    /// @brief Returns the active squelch threshold in decibels.
    /// @return Minimum SNR in dB required to assert key-down.
    float squelch_db() const noexcept { return squelch_db_; }

    /// @brief Registers the callback invoked as decoded CW text becomes available.
    /// @param cb Callable accepting decoded ASCII/prosign text chunks.
    void set_text_callback(TextCallback cb) { text_cb_ = std::move(cb); }

    /// @brief Processes one envelope magnitude sample from the tone detector.
    /// @param magnitude Normalized linear envelope magnitude at the locked CW frequency.
    /// @param broadband_rms Optional broadband input RMS used to suppress out-of-band adjacent-channel filter bleed.
    void process_envelope(float magnitude, float broadband_rms = 0.0f);

    /// @brief Flushes any partially accumulated Morse character pattern (e.g., on stream stop or clear).
    void flush();

    /// @brief Returns the current estimated sender speed in words per minute (PARIS standard: `1200 / dit_ms`).
    /// @return Estimated WPM clamped within `[kMinWpm, kMaxWpm]`.
    float estimated_wpm() const noexcept { return 1200.0f / dit_ms_; }

    /// @brief Returns the currently tracked elementary dit duration in milliseconds.
    /// @return Dit duration in ms.
    float dit_ms() const noexcept { return dit_ms_; }

    /// @brief Returns the estimated tone signal-to-noise ratio in decibels.
    /// @return SNR in dB.
    float snr_db() const noexcept { return snr_db_; }

    /// @brief Returns the smoothed envelope magnitude at the locked frequency.
    /// @return Smoothed linear envelope amplitude.
    float signal_level() const noexcept { return smooth_env_; }

    /// @brief Returns the estimated adaptive noise floor amplitude.
    /// @return Linear noise floor level.
    float noise_floor() const noexcept { return noise_floor_; }

    /// @brief Returns the current upper Schmitt-trigger detection threshold.
    /// @return Linear upper threshold amplitude.
    float threshold() const noexcept { return thresh_high_; }

    /// @brief Returns whether the debounced CW state machine currently detects key-down (mark).
    /// @return `true` if key-down is active, `false` if key-up (space).
    bool key_down() const noexcept { return debounced_key_down_; }

    /// @brief Returns whether an above-squelch CW carrier is currently locked.
    /// @return `true` when SNR exceeds squelch and signal tracking is active.
    bool signal_locked() const noexcept { return signal_locked_; }

private:
    /// @brief Updates rolling percentile noise-floor, peak, SNR, and Schmitt thresholds from the smoothed envelope.
    /// @param env Current smoothed envelope amplitude.
    void update_adaptive_levels(float env);

    /// @brief Classifies a completed mark duration as a dit or dah and updates mark timing history.
    /// @param duration_ms Measured key-down duration in milliseconds.
    void on_mark_complete(float duration_ms);

    /// @brief Re-estimates `dit_ms_` from the recent mark duration history via bimodal dit/dah clustering.
    void update_wpm_from_marks();

    /// @brief Records a completed silence gap to adapt intra-character and inter-character spacing baselines.
    /// @param duration_ms Measured key-up silence duration in milliseconds.
    void on_space_complete(float duration_ms);

    /// @brief Computes the current adaptive inter-character boundary threshold in milliseconds.
    float char_space_threshold_ms() const noexcept;

    /// @brief Computes the current adaptive word-space threshold in milliseconds.
    float word_space_threshold_ms() const noexcept;

    /// @brief Decodes `current_pattern_` via `MorseTable`, emits the result, and clears the pattern buffer.
    void emit_current_pattern();

    /// @brief Delivers decoded text to `text_cb_` if a callback is registered.
    /// @param text Decoded character, prosign, or space string.
    void emit_text(const std::string& text);

    /// @brief Duration of one incoming envelope frame in milliseconds.
    float frame_ms_ = 4.0f;
    /// @brief Minimum SNR in dB above noise floor required to gate key-down detection.
    float squelch_db_ = 6.5f;
    /// @brief Linear amplitude ratio equivalent of `squelch_db_` (`10^(squelch_db_ / 20)`).
    float squelch_ratio_ = 2.113f;

    // Envelope & percentile noise-floor/signal-peak AGC
    /// @brief Median/low-pass smoothed envelope level.
    float smooth_env_ = 0.0f;
    /// @brief Estimated lower-percentile (p15) noise floor amplitude.
    float noise_floor_ = 5e-4f;
    /// @brief Estimated upper-percentile (p95) signal peak amplitude.
    float signal_peak_ = 1e-3f;
    /// @brief Fast-attack peak follower for responsive threshold tracking during QSB.
    float fast_peak_ = 5e-4f;
    /// @brief Previous frame envelope sample (used for 3-point median/spike filtering).
    float prev_env_ = 0.0f;
    /// @brief Two-frames-ago envelope sample (used for 3-point median/spike filtering).
    float prev2_env_ = 0.0f;
    /// @brief Upper Schmitt-trigger threshold for mark (key-down) entry.
    float thresh_high_ = 1e-3f;
    /// @brief Lower Schmitt-trigger threshold for space (key-up) release.
    float thresh_low_ = 6e-4f;
    /// @brief Current computed signal-to-noise ratio in decibels.
    float snr_db_ = 0.0f;
    /// @brief True when signal SNR satisfies the squelch gate.
    bool signal_locked_ = false;

    // 3.2-second rolling window (160 buckets of 20 ms each) so even 5 WPM
    // dahs (720 ms) and word spaces (1680 ms) never distort p15/p95 estimates.
    /// @brief Number of 20 ms buckets in the rolling percentile AGC history ring.
    static constexpr size_t kHistoryBuckets = 160;
    /// @brief Number of 4 ms envelope frames averaged into each 20 ms history bucket.
    static constexpr size_t kFramesPerBucket = 5;
    /// @brief Circular buffer storing 20 ms averaged envelope buckets.
    std::vector<float> env_ring_;
    /// @brief Next write index in `env_ring_`.
    size_t env_ring_idx_ = 0;
    /// @brief Number of valid buckets populated in `env_ring_` (up to `kHistoryBuckets`).
    size_t env_ring_count_ = 0;
    /// @brief Running sum of envelope values for the currently accumulating bucket.
    float bucket_accum_ = 0.0f;
    /// @brief Number of frames accumulated into `bucket_accum_` so far.
    size_t bucket_frames_ = 0;
    /// @brief Preallocated scratch buffer for sorting buckets to extract p15/p95 percentiles without heap allocation.
    std::vector<float> scratch_sort_;

    // Schmitt trigger + glitch debounce state
    /// @brief Instantaneous hysteresis-thresholded key-down state prior to debouncing.
    bool raw_key_down_ = false;
    /// @brief Debounced key-down state driving mark/space duration timers.
    bool debounced_key_down_ = false;
    /// @brief Elapsed duration in ms that `raw_key_down_` has differed from `debounced_key_down_`.
    float pending_state_ms_ = 0.0f;
    /// @brief Elapsed duration in ms of the current debounced mark or space interval.
    float current_state_ms_ = 0.0f;
    /// @brief Continuous duration in ms spent below signal lock (for quiet idle reset).
    float quiet_frames_ms_ = 0.0f;

    // Adaptive timing (5-45 WPM -> dit in [26.67, 240.0] ms)
    /// @brief Current adaptive dit length in milliseconds (initialized to 60 ms = 20 WPM).
    float dit_ms_ = 60.0f;
    /// @brief Rolling queue of recent mark durations (ms) used to track sender WPM.
    std::deque<float> recent_marks_;
    /// @brief Maximum number of recent mark durations retained for WPM estimation.
    static constexpr size_t kMaxMarkHistory = 24;
    /// @brief Tracked intra-character element gap in milliseconds (nominally 1 * dit).
    float elem_space_ms_ = 60.0f;
    /// @brief Tracked inter-character space baseline in milliseconds (nominally 3 * dit, higher for Farnsworth).
    float char_space_ms_ = 180.0f;
    /// @brief Rolling history of non-element silence gaps (ms) used to separate inter-char vs inter-word spaces.
    std::deque<float> recent_gaps_;
    /// @brief Maximum number of recent inter-character/word gap durations retained for spacing adaptation.
    static constexpr size_t kMaxGapHistory = 24;

    /// @brief Accumulated dot/dash sequence for the character currently being received.
    std::string current_pattern_;
    /// @brief Guard flag preventing duplicate word spaces during extended silence.
    bool word_space_emitted_ = true;
    /// @brief Guard flag ensuring two consecutive spaces are never emitted back-to-back.
    bool last_emitted_was_space_ = true;
    /// @brief Tracks whether at least one character has been decoded since reset (prevents leading spaces).
    bool has_emitted_char_ = false;

    /// @brief Registered callback for emitting decoded CW text.
    TextCallback text_cb_;
};

}  // namespace kilocw::dsp
