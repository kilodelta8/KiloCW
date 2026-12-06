//---------------------------------------------
// @file: core/src/dsp/cw_decoder.cpp
// @author: John Durham (KD8UFZ)
// @date: 2026-12-06
// @description: Adaptive CW envelope decoder with percentile AGC, Schmitt trigger, debounce, and 2-means WPM tracking.
// @license: SPDX-License-Identifier: GPL-3.0-or-later
//---------------------------------------------

#include "kilocw/dsp/cw_decoder.hpp"

#include <algorithm>
#include <cmath>
#include <numeric>

#include "kilocw/dsp/morse_table.hpp"

namespace kilocw::dsp {

namespace {
/// @brief Minimum allowed dit duration derived from PARIS timing (1200 ms / WPM): 26.67 ms at 45 WPM.
constexpr float kMinDitMs = 1200.0f / kMaxWpm;  // 26.67 ms (45 WPM)
/// @brief Maximum allowed dit duration derived from PARIS timing: 240.0 ms at 5 WPM.
constexpr float kMaxDitMs = 1200.0f / kMinWpm;  // 240.0 ms (5 WPM)
/// @brief Hard floor preventing division-by-zero or false triggers on digital silence.
constexpr float kAbsNoiseFloor = 5e-4f;
/// @brief Symmetric debounce window (ms) rejecting sub-12 ms static spikes and micro-fades.
constexpr float kDebounceMs = 12.0f;  // rejects impulsive static clicks < 12 ms
}  // namespace

/// @brief Constructs a CwDecoder with the given envelope frame step and default 14.5 dB squelch.
/// @param frame_ms Duration in milliseconds represented by each call to process_envelope() (clamped to >= 1 ms).
CwDecoder::CwDecoder(float frame_ms) : frame_ms_(std::max(frame_ms, 1.0f)) {
    // Pre-allocate rolling history ring and scratch sort buffer to avoid heap allocations on the audio thread.
    env_ring_.assign(kHistoryBuckets, 0.0f);
    scratch_sort_.reserve(kHistoryBuckets);
    set_squelch_db(14.5f);
    reset();
}

/// @brief Resets all adaptive AGC levels, debounce timers, WPM estimates, and Morse pattern state.
void CwDecoder::reset() {
    // Reset envelope smoothing and adaptive noise/peak estimators to baseline silence values.
    smooth_env_ = 0.0f;
    prev_env_ = 0.0f;
    prev2_env_ = 0.0f;
    noise_floor_ = kAbsNoiseFloor;
    signal_peak_ = kAbsNoiseFloor * 2.0f;
    fast_peak_ = kAbsNoiseFloor;
    thresh_high_ = kAbsNoiseFloor * 3.5f;
    thresh_low_ = kAbsNoiseFloor * 2.0f;
    snr_db_ = 0.0f;
    signal_locked_ = false;

    // Clear rolling 3.2-second percentile ring buffer and bucket accumulator.
    std::fill(env_ring_.begin(), env_ring_.end(), 0.0f);
    env_ring_idx_ = 0;
    env_ring_count_ = 0;
    bucket_accum_ = 0.0f;
    bucket_frames_ = 0;

    // Reset Schmitt trigger and symmetric debounce state machine to key-up.
    raw_key_down_ = false;
    debounced_key_down_ = false;
    pending_state_ms_ = 0.0f;
    current_state_ms_ = 0.0f;
    quiet_frames_ms_ = 0.0f;

    // Seed initial speed estimate at 20 WPM (60 ms dit) and suppress leading word space.
    dit_ms_ = 60.0f;  // 20 WPM initial estimate
    recent_marks_.clear();
    current_pattern_.clear();
    word_space_emitted_ = true;
    has_emitted_char_ = false;
}

/// @brief Updates the time step per envelope frame.
/// @param frame_ms New frame interval in milliseconds (clamped to >= 1.0 ms).
void CwDecoder::set_frame_ms(float frame_ms) {
    frame_ms_ = std::max(frame_ms, 1.0f);
}

/// @brief Configures the minimum SNR threshold required to declare carrier lock and un-squelch decoding.
/// @param snr_db Squelch threshold in dB (clamped to [3 dB, 30 dB]).
void CwDecoder::set_squelch_db(float snr_db) {
    // Convert dB amplitude ratio: ratio = 10^(snr_db / 20).
    squelch_db_ = std::clamp(snr_db, 3.0f, 30.0f);
    squelch_ratio_ = std::pow(10.0f, squelch_db_ / 20.0f);
}

/// @brief Updates smoothed envelope, percentile noise floor / signal peak, SNR estimate, and hysteresis thresholds.
/// @param env Gated instantaneous tone magnitude for the current frame.
void CwDecoder::update_adaptive_levels(float env) {
    // 1-pole IIR smoothing reduces Rayleigh narrowband noise variance while keeping <8 ms edge response.
    constexpr float kSmoothAlpha = 0.45f;
    smooth_env_ = kSmoothAlpha * env + (1.0f - kSmoothAlpha) * smooth_env_;

    // Fast peak tracker only responds to 3-frame sustained energy (12 ms at 4 ms/frame)
    // via a 3-sample sliding minimum so short static impulses never inflate the AGC peak.
    const float sustained = std::min({smooth_env_, prev_env_, prev2_env_});
    prev2_env_ = prev_env_;
    prev_env_ = smooth_env_;
    if (sustained > fast_peak_) {
        // Rapid attack toward newly detected sustained carrier amplitude.
        fast_peak_ = 0.55f * sustained + 0.45f * fast_peak_;
    } else {
        // Slow exponential decay (~2.6 s time constant at 4 ms/frame) so peak survives 5 WPM word gaps.
        fast_peak_ *= 0.9985f;  // ~2.6 s decay constant at 4 ms/frame (survives 5 WPM word gaps)
    }

    // Decimate smoothed envelope into 20 ms averaged buckets feeding a 3.2-second rolling window.
    bucket_accum_ += smooth_env_;
    ++bucket_frames_;
    if (bucket_frames_ >= kFramesPerBucket) {
        const float bucket_val = bucket_accum_ / static_cast<float>(bucket_frames_);
        bucket_accum_ = 0.0f;
        bucket_frames_ = 0;

        // Insert bucket mean into circular ring buffer.
        env_ring_[env_ring_idx_] = bucket_val;
        env_ring_idx_ = (env_ring_idx_ + 1) % kHistoryBuckets;
        if (env_ring_count_ < kHistoryBuckets) {
            ++env_ring_count_;
        }

        // Sort populated ring entries into scratch storage to extract robust order statistics.
        scratch_sort_.assign(env_ring_.begin(),
                             env_ring_.begin() + static_cast<std::ptrdiff_t>(env_ring_count_));
        std::sort(scratch_sort_.begin(), scratch_sort_.end());

        // 15th percentile estimates key-up noise floor; 95th percentile estimates key-down carrier peak.
        const size_t n = scratch_sort_.size();
        const float p15 = scratch_sort_[static_cast<size_t>(static_cast<float>(n - 1) * 0.15f)];
        const float p95 = scratch_sort_[static_cast<size_t>(static_cast<float>(n - 1) * 0.95f)];

        // During initial ~0.8 s warmup (< 40 buckets), only track downward (or steady flat noise) so
        // starting immediately on a key-down dah never drags noise_floor up to signal level.
        const float target_noise = std::max(p15, kAbsNoiseFloor);
        if (target_noise < noise_floor_) {
            noise_floor_ = 0.40f * target_noise + 0.60f * noise_floor_;
        } else if (env_ring_count_ >= 40) {
            noise_floor_ = 0.10f * target_noise + 0.90f * noise_floor_;
        } else if (p95 < target_noise * 2.5f) {
            // Pure noise during warmup (flat distribution with low peak-to-floor ratio): converge quickly.
            noise_floor_ = 0.65f * target_noise + 0.35f * noise_floor_;
        }

        // Anchor signal peak to the maximum of rolling p95, fast peak tracker, and minimal noise margin.
        signal_peak_ = std::max({p95, fast_peak_, noise_floor_ * 1.05f});
    } else {
        // Between bucket boundaries, allow fast_peak_ to lift signal_peak_ immediately on key-down.
        signal_peak_ = std::max(signal_peak_, fast_peak_);
    }

    // Compute instantaneous amplitude SNR in dB: 20 * log10(signal_peak / noise_floor).
    const float ratio = signal_peak_ / std::max(noise_floor_, kAbsNoiseFloor);
    snr_db_ = 20.0f * std::log10(std::max(ratio, 1.0f));

    // Compute adaptive Schmitt trigger thresholds guarded below by the user squelch ratio.
    const float min_high = std::max(noise_floor_ * squelch_ratio_, kAbsNoiseFloor * 3.5f);
    const float min_low = std::max(noise_floor_ * std::max(1.6f, squelch_ratio_ * 0.65f),
                                   kAbsNoiseFloor * 2.0f);

    // Place high threshold at 48% and low threshold at 28% of dynamic range (signal_peak - noise_floor).
    const float span = std::max(signal_peak_ - noise_floor_, 0.0f);
    thresh_high_ = std::max(noise_floor_ + 0.48f * span, min_high);
    thresh_low_ = std::max(noise_floor_ + 0.28f * span, min_low);
    // Guarantee at least 15% hysteresis separation so thresholds never invert under low SNR.
    if (thresh_low_ > thresh_high_ * 0.85f) {
        thresh_low_ = thresh_high_ * 0.85f;
    }

    // Declare signal lock only when SNR meets squelch and amplitude exceeds absolute silence floor.
    signal_locked_ = (ratio >= squelch_ratio_) && (signal_peak_ > kAbsNoiseFloor * 3.5f);
}

/// @brief Processes one Goertzel envelope frame through bleed gating, Schmitt trigger, debounce, and Morse timing.
/// @param magnitude Narrowband tone envelope magnitude at the tuned CW pitch.
/// @param broadband_rms Wideband audio RMS over the same frame, used to suppress strong adjacent-channel bleed.
void CwDecoder::process_envelope(float magnitude, float broadband_rms) {
    // Reject adjacent-channel filter bleed-through (>32 dB below total broadband audio; 0.025 ~= -32 dB).
    const float bleed_floor = broadband_rms * 0.025f;
    const float gated_mag = (magnitude < bleed_floor) ? (magnitude * 0.25f) : magnitude;
    update_adaptive_levels(gated_mag);

    // During first 80 ms of startup (< 4 buckets), if broadband noise dominates over in-band tone,
    // allow noise_floor to settle before gating key-down to prevent startup garbage characters.
    const bool settling_noise = (env_ring_count_ < 4) && (broadband_rms > 0.0f) &&
                                (smooth_env_ < broadband_rms * 0.65f);

    // Dual-threshold Schmitt trigger converts continuous envelope into raw binary key-down state.
    if (!raw_key_down_) {
        if (!settling_noise && smooth_env_ >= thresh_high_ && smooth_env_ >= bleed_floor * 1.4f) {
            raw_key_down_ = true;
        }
    } else {
        if (smooth_env_ <= thresh_low_ || smooth_env_ < bleed_floor) {
            raw_key_down_ = false;
        }
    }

    // Symmetric debounce filter (rejects spikes & micro-dips shorter than kDebounceMs).
    if (raw_key_down_ != debounced_key_down_) {
        // Accumulate duration spent in the candidate new state.
        pending_state_ms_ += frame_ms_;
        if (pending_state_ms_ >= kDebounceMs) {
            // Transition confirmed: commit finished duration of previous state and swap state.
            const float finished_duration = current_state_ms_;
            const bool was_key_down = debounced_key_down_;
            debounced_key_down_ = raw_key_down_;
            current_state_ms_ = pending_state_ms_;
            pending_state_ms_ = 0.0f;

            if (was_key_down) {
                // Completed a mark (key-down pulse): classify dit/dah and reset quiet watchdog.
                on_mark_complete(finished_duration);
                quiet_frames_ms_ = 0.0f;
            }
        }
    } else {
        if (pending_state_ms_ > 0.0f) {
            // Brief glitch reverted before kDebounceMs; absorb its duration back into current state.
            current_state_ms_ += pending_state_ms_;
            pending_state_ms_ = 0.0f;
        }
        current_state_ms_ += frame_ms_;
    }

    // Space handling while both debounced and raw key states are up (carrier off).
    if (!debounced_key_down_ && !raw_key_down_) {
        quiet_frames_ms_ += frame_ms_;

        // Emit completed character after inter-character gap (nominal 3*dit; threshold 2.15*dit tolerates hand keying).
        if (!current_pattern_.empty() && current_state_ms_ >= 2.15f * dit_ms_) {
            emit_current_pattern();
        }

        // Emit a single word space after inter-word gap (nominal 7*dit; threshold 5.3*dit tolerates slight compression).
        if (has_emitted_char_ && !word_space_emitted_ && current_state_ms_ >= 5.3f * dit_ms_) {
            emit_text(" ");
            word_space_emitted_ = true;
        }

        // If band has been quiet for > 8 seconds, softly reset mark history for the next operator's speed.
        if (quiet_frames_ms_ > 8000.0f && !recent_marks_.empty()) {
            recent_marks_.clear();
        }
    }
}

/// @brief Handles a completed debounced key-down pulse by updating WPM and appending a dit or dah.
/// @param duration_ms Measured duration of the finished key-down mark in milliseconds.
void CwDecoder::on_mark_complete(float duration_ms) {
    // Discard implausibly short or long pulses (static crash ring < 18 ms or tuning carrier > 1.2 s).
    if (duration_ms < 18.0f || duration_ms > 1200.0f) {
        return;
    }

    // Append mark to rolling history window used by the adaptive WPM tracker.
    recent_marks_.push_back(duration_ms);
    if (recent_marks_.size() > kMaxMarkHistory) {
        recent_marks_.pop_front();
    }

    // Re-estimate dit duration before classifying the mark.
    update_wpm_from_marks();

    // Classify as dit ('.') or dah ('-') using the midpoint boundary 2.0 * dit_ms (halfway between 1x and 3x).
    const char sym = (duration_ms < 2.0f * dit_ms_) ? '.' : '-';
    current_pattern_.push_back(sym);
    word_space_emitted_ = false;

    // Guard against runaway invalid pattern (longest valid Morse/prosign entry is < 9 elements).
    if (current_pattern_.size() >= 9) {
        emit_current_pattern();
    }
}

/// @brief Estimates Morse dit duration (`dit_ms_`) from recent mark durations via 1D 2-means clustering.
void CwDecoder::update_wpm_from_marks() {
    // At least two marks are required to inspect duration spread.
    if (recent_marks_.size() < 2) {
        return;
    }

    // Find extreme mark lengths in the history window.
    const auto [min_it, max_it] = std::minmax_element(recent_marks_.begin(), recent_marks_.end());
    const float d_min = *min_it;
    const float d_max = *max_it;

    if (d_min <= 0.0f) {
        return;
    }

    // Ratio >= 1.85 indicates both dits (1x) and dahs (3x) are present in the window.
    const float spread = d_max / d_min;
    if (spread >= 1.85f) {
        // 1D 2-means clustering separating dits (short cluster) and dahs (long cluster).
        // Initialize decision boundary at geometric mean sqrt(d_min * d_max).
        float split = std::sqrt(d_min * d_max);
        float short_mean = d_min;
        float long_mean = d_max;

        // Four Lloyd iterations suffice to converge 1D bimodal clusters.
        for (int iter = 0; iter < 4; ++iter) {
            float s_sum = 0.0f, l_sum = 0.0f;
            int s_cnt = 0, l_cnt = 0;
            for (float m : recent_marks_) {
                if (m < split) {
                    s_sum += m;
                    ++s_cnt;
                } else {
                    l_sum += m;
                    ++l_cnt;
                }
            }
            // Abort early if either cluster empties.
            if (s_cnt == 0 || l_cnt == 0) {
                break;
            }
            short_mean = s_sum / static_cast<float>(s_cnt);
            long_mean = l_sum / static_cast<float>(l_cnt);
            split = 0.5f * (short_mean + long_mean);
        }

        // Accept clustering only when dah/dit ratio lies within plausible Morse weighting [1.9, 4.5].
        const float cluster_ratio = long_mean / std::max(short_mean, 1.0f);
        if (cluster_ratio >= 1.9f && cluster_ratio <= 4.5f) {
            // Blend direct dit mean (55%) with dah/3 estimate (45%) for resistance to keying weight bias.
            const float candidate_dit =
                std::clamp(0.55f * short_mean + 0.45f * (long_mean / 3.0f), kMinDitMs, kMaxDitMs);
            const float rel_diff = std::abs(candidate_dit - dit_ms_) / std::max(dit_ms_, 1.0f);

            // Fast acquisition (alpha=0.75) at start of signal or on major WPM shift (>35%); smooth tracking (0.25) once locked.
            const float alpha = (recent_marks_.size() <= 6 || rel_diff > 0.35f) ? 0.75f : 0.25f;
            dit_ms_ = std::clamp((1.0f - alpha) * dit_ms_ + alpha * candidate_dit, kMinDitMs, kMaxDitMs);
        }
    } else if (recent_marks_.size() >= 6) {
        // Uniform marks (e.g. "SSSSS" all-dits or "OOOOO" all-dahs): only re-anchor if clearly far from current dit_ms.
        float avg = std::accumulate(recent_marks_.begin(), recent_marks_.end(), 0.0f) /
                    static_cast<float>(recent_marks_.size());
        if (avg < 0.55f * dit_ms_) {
            // Much faster stream of uniform dits: jump down to match.
            dit_ms_ = std::clamp(avg, kMinDitMs, kMaxDitMs);
        } else if (avg > 4.5f * dit_ms_) {
            // Much slower stream of uniform dahs: assume 3x dit length and slow down.
            dit_ms_ = std::clamp(avg / 3.0f, kMinDitMs, kMaxDitMs);
        }
    }
}

/// @brief Decodes and emits the accumulated dit/dah sequence via MorseTable, then clears the pattern buffer.
void CwDecoder::emit_current_pattern() {
    if (current_pattern_.empty()) {
        return;
    }
    // Look up Morse string (e.g. ".-" -> "A"); unrecognized sequences return empty string.
    const std::string decoded = MorseTable::decode(current_pattern_);
    current_pattern_.clear();
    if (!decoded.empty()) {
        has_emitted_char_ = true;
        emit_text(decoded);
    }
}

/// @brief Forwards decoded text to the registered callback if present and non-empty.
/// @param text Decoded character, prosign, or word space string.
void CwDecoder::emit_text(const std::string& text) {
    if (text_cb_ && !text.empty()) {
        text_cb_(text);
    }
}

/// @brief Flushes any pending incomplete Morse pattern at end-of-stream or retune.
void CwDecoder::flush() {
    emit_current_pattern();
}

}  // namespace kilocw::dsp
