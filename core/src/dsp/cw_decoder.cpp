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
constexpr float kMinDitMs = 1200.0f / kMaxWpm;
/// @brief Maximum allowed dit duration derived from PARIS timing: 240.0 ms at 5 WPM.
constexpr float kMaxDitMs = 1200.0f / kMinWpm;
/// @brief Hard floor preventing division-by-zero or false triggers on digital silence.
constexpr float kAbsNoiseFloor = 5e-4f;
/// @brief Symmetric debounce window (ms) rejecting sub-12 ms static spikes and micro-fades.
constexpr float kDebounceMs = 12.0f;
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

    std::fill(env_ring_.begin(), env_ring_.end(), 0.0f);
    env_ring_idx_ = 0;
    env_ring_count_ = 0;
    bucket_accum_ = 0.0f;
    bucket_frames_ = 0;

    raw_key_down_ = false;
    debounced_key_down_ = false;
    pending_state_ms_ = 0.0f;
    current_state_ms_ = 0.0f;
    quiet_frames_ms_ = 0.0f;

    dit_ms_ = 60.0f;  // 20 WPM initial estimate
    recent_marks_.clear();
    elem_space_ms_ = 60.0f;
    char_space_ms_ = 180.0f;
    recent_gaps_.clear();
    current_pattern_.clear();
    word_space_emitted_ = true;
    last_emitted_was_space_ = true;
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
        fast_peak_ = 0.55f * sustained + 0.45f * fast_peak_;
    } else {
        // ~2.6 s decay constant at 4 ms/frame so peak survives 5 WPM word gaps.
        fast_peak_ *= 0.9985f;
    }

    // Decimate smoothed envelope into 20 ms averaged buckets feeding a 3.2-second rolling window.
    bucket_accum_ += smooth_env_;
    ++bucket_frames_;
    if (bucket_frames_ >= kFramesPerBucket) {
        const float bucket_val = bucket_accum_ / static_cast<float>(bucket_frames_);
        bucket_accum_ = 0.0f;
        bucket_frames_ = 0;

        env_ring_[env_ring_idx_] = bucket_val;
        env_ring_idx_ = (env_ring_idx_ + 1) % kHistoryBuckets;
        if (env_ring_count_ < kHistoryBuckets) {
            ++env_ring_count_;
        }

        scratch_sort_.assign(env_ring_.begin(),
                             env_ring_.begin() + static_cast<std::ptrdiff_t>(env_ring_count_));
        std::sort(scratch_sort_.begin(), scratch_sort_.end());

        // p15 tracks key-up noise floor; p95 tracks key-down carrier peak.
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
        } else if (p95 < target_noise * 2.5f && (env_ring_count_ >= 12 || target_noise < 0.08f)) {
            // Flat noise distribution during warmup: converge quickly without latching onto an initial key-down dah.
            noise_floor_ = 0.65f * target_noise + 0.35f * noise_floor_;
        }

        signal_peak_ = std::max({p95, fast_peak_, noise_floor_ * 1.05f});
    } else {
        signal_peak_ = std::max(signal_peak_, fast_peak_);
    }

    const float ratio = signal_peak_ / std::max(noise_floor_, kAbsNoiseFloor);
    snr_db_ = 20.0f * std::log10(std::max(ratio, 1.0f));

    const float min_high = std::max(noise_floor_ * squelch_ratio_, kAbsNoiseFloor * 3.5f);
    const float min_low = std::max(noise_floor_ * std::max(1.6f, squelch_ratio_ * 0.65f),
                                   kAbsNoiseFloor * 2.0f);

    // Schmitt thresholds at 48% / 28% of dynamic range, with >= 15% hysteresis separation.
    const float span = std::max(signal_peak_ - noise_floor_, 0.0f);
    thresh_high_ = std::max(noise_floor_ + 0.48f * span, min_high);
    thresh_low_ = std::max(noise_floor_ + 0.28f * span, min_low);
    if (thresh_low_ > thresh_high_ * 0.85f) {
        thresh_low_ = thresh_high_ * 0.85f;
    }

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
        pending_state_ms_ += frame_ms_;
        if (pending_state_ms_ >= kDebounceMs) {
            const float finished_duration = current_state_ms_;
            const bool was_key_down = debounced_key_down_;
            debounced_key_down_ = raw_key_down_;
            current_state_ms_ = pending_state_ms_;
            pending_state_ms_ = 0.0f;

            if (was_key_down) {
                on_mark_complete(finished_duration);
                quiet_frames_ms_ = 0.0f;
            } else {
                on_space_complete(finished_duration);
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

        // Emit completed character after inter-character gap (adaptive floor tolerates hand keying).
        if (!current_pattern_.empty() && current_state_ms_ >= char_space_threshold_ms()) {
            emit_current_pattern();
        }

        // Emit a single word space only once the gap exceeds both the standard word floor (>= 5.5*dit)
        // and the adaptive character-space baseline (>= 1.85*char_space_ms), preventing single-letter splits.
        if (has_emitted_char_ && !word_space_emitted_ && !last_emitted_was_space_ &&
            current_state_ms_ >= word_space_threshold_ms()) {
            emit_text(" ");
            word_space_emitted_ = true;
            last_emitted_was_space_ = true;
        }

        // If band has been quiet for > 8 seconds, softly reset timing history for the next operator's speed.
        if (quiet_frames_ms_ > 8000.0f && (!recent_marks_.empty() || !recent_gaps_.empty())) {
            recent_marks_.clear();
            recent_gaps_.clear();
            elem_space_ms_ = dit_ms_;
            char_space_ms_ = 3.0f * dit_ms_;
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

    recent_marks_.push_back(duration_ms);
    if (recent_marks_.size() > kMaxMarkHistory) {
        recent_marks_.pop_front();
    }

    update_wpm_from_marks();

    // Midpoint boundary 2.0 * dit_ms sits halfway between 1x dit and 3x dah.
    const char sym = (duration_ms < 2.0f * dit_ms_) ? '.' : '-';
    current_pattern_.push_back(sym);
    word_space_emitted_ = false;

    // Longest valid Morse/prosign entry is < 9 elements.
    if (current_pattern_.size() >= 9) {
        emit_current_pattern();
    }
}

/// @brief Estimates Morse dit duration (`dit_ms_`) from recent mark durations via 1D 2-means clustering.
void CwDecoder::update_wpm_from_marks() {
    if (recent_marks_.size() < 2) {
        return;
    }

    const auto [min_it, max_it] = std::minmax_element(recent_marks_.begin(), recent_marks_.end());
    const float d_min = *min_it;
    const float d_max = *max_it;

    if (d_min <= 0.0f) {
        return;
    }

    // Ratio >= 1.85 indicates both dits (1x) and dahs (3x) are present in the window.
    const float spread = d_max / d_min;
    if (spread >= 1.85f) {
        // 1D 2-means separating dits and dahs, seeded at geometric mean sqrt(d_min * d_max).
        float split = std::sqrt(d_min * d_max);
        float short_mean = d_min;
        float long_mean = d_max;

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

            // Fast acquisition (alpha=0.75) on startup or >35% WPM shift; smooth tracking (0.25) once locked.
            const float alpha = (recent_marks_.size() <= 6 || rel_diff > 0.35f) ? 0.75f : 0.25f;
            dit_ms_ = std::clamp((1.0f - alpha) * dit_ms_ + alpha * candidate_dit, kMinDitMs, kMaxDitMs);
            elem_space_ms_ = std::clamp(elem_space_ms_, 0.65f * dit_ms_, 1.60f * dit_ms_);
            char_space_ms_ = std::clamp(char_space_ms_, 2.40f * dit_ms_, 11.0f * dit_ms_);
        }
    } else if (recent_marks_.size() >= 6) {
        // Uniform marks (e.g. "SSSSS" all-dits or "OOOOO" all-dahs): only re-anchor if far from current dit_ms.
        float avg = std::accumulate(recent_marks_.begin(), recent_marks_.end(), 0.0f) /
                    static_cast<float>(recent_marks_.size());
        if (avg < 0.55f * dit_ms_) {
            dit_ms_ = std::clamp(avg, kMinDitMs, kMaxDitMs);
            elem_space_ms_ = dit_ms_;
            char_space_ms_ = 3.0f * dit_ms_;
        } else if (avg > 4.5f * dit_ms_) {
            dit_ms_ = std::clamp(avg / 3.0f, kMinDitMs, kMaxDitMs);
            elem_space_ms_ = dit_ms_;
            char_space_ms_ = 3.0f * dit_ms_;
        }
    }
}

/// @brief Adapts intra-character element gap and inter-character space baseline from a finished silence interval.
/// @param duration_ms Completed key-up silence duration in milliseconds.
void CwDecoder::on_space_complete(float duration_ms) {
    if (!has_emitted_char_ && current_pattern_.empty()) {
        return;
    }
    // Ignore sub-noise micro-gaps and multi-second pauses between transmissions.
    if (duration_ms < 0.40f * dit_ms_ || duration_ms > std::max(3000.0f, 25.0f * dit_ms_)) {
        return;
    }

    const float char_thresh = char_space_threshold_ms();
    if (duration_ms < char_thresh) {
        // Intra-character element gap (nominally 1.0 * dit).
        elem_space_ms_ = std::clamp(0.80f * elem_space_ms_ + 0.20f * duration_ms,
                                    0.65f * dit_ms_, 1.60f * dit_ms_);
        return;
    }

    // Non-element silence gap: record in rolling gap history and separate inter-character vs inter-word clusters.
    recent_gaps_.push_back(duration_ms);
    if (recent_gaps_.size() > kMaxGapHistory) {
        recent_gaps_.pop_front();
    }

    if (recent_gaps_.size() == 1) {
        if (duration_ms <= 9.5f * dit_ms_) {
            char_space_ms_ = std::clamp(0.55f * char_space_ms_ + 0.45f * duration_ms,
                                        2.40f * dit_ms_, 11.0f * dit_ms_);
        }
        return;
    }

    std::vector<float> sorted(recent_gaps_.begin(), recent_gaps_.end());
    std::sort(sorted.begin(), sorted.end());
    const float g_min = sorted.front();
    const float g_max = sorted.back();
    const float g_med = sorted[sorted.size() / 2];

    if (g_min > 0.0f && (g_max / g_min) >= 1.65f) {
        // 1D 2-means separates inter-character gaps (lower cluster) from inter-word gaps (upper cluster).
        float split = std::sqrt(g_min * g_max);
        float short_mean = g_min;
        float long_mean = g_max;
        for (int iter = 0; iter < 4; ++iter) {
            float s_sum = 0.0f, l_sum = 0.0f;
            int s_cnt = 0, l_cnt = 0;
            for (float g : recent_gaps_) {
                if (g < split) {
                    s_sum += g;
                    ++s_cnt;
                } else {
                    l_sum += g;
                    ++l_cnt;
                }
            }
            if (s_cnt == 0 || l_cnt == 0) {
                break;
            }
            short_mean = s_sum / static_cast<float>(s_cnt);
            long_mean = l_sum / static_cast<float>(l_cnt);
            split = 0.5f * (short_mean + long_mean);
        }
        const float gap_ratio = long_mean / std::max(short_mean, 1.0f);
        if (gap_ratio >= 1.60f && gap_ratio <= 4.50f) {
            const float target = std::clamp(short_mean, 2.40f * dit_ms_, 11.0f * dit_ms_);
            const float alpha = (recent_gaps_.size() <= 6) ? 0.55f : 0.25f;
            char_space_ms_ = std::clamp((1.0f - alpha) * char_space_ms_ + alpha * target,
                                        2.40f * dit_ms_, 11.0f * dit_ms_);
        }
    } else if (sorted.size() >= 2 && g_med <= 11.0f * dit_ms_) {
        // Tight single cluster before a word break arrives (common on Farnsworth or wide hand keying):
        // track the inter-character gap directly so letters within the first word stay fused together.
        const float target = std::clamp(g_med, 2.40f * dit_ms_, 11.0f * dit_ms_);
        const float alpha = (recent_gaps_.size() <= 6) ? 0.55f : 0.25f;
        char_space_ms_ = std::clamp((1.0f - alpha) * char_space_ms_ + alpha * target,
                                    2.40f * dit_ms_, 11.0f * dit_ms_);
    }
}

/// @brief Computes the adaptive inter-character silence boundary in milliseconds.
float CwDecoder::char_space_threshold_ms() const noexcept {
    // Keep boundary cleanly between intra-character element spacing (~1*dit) and inter-character spacing (~3*dit).
    return std::clamp(std::max(2.15f * dit_ms_, 1.65f * elem_space_ms_),
                      1.95f * dit_ms_, 2.65f * dit_ms_);
}

/// @brief Computes the adaptive word-space silence threshold in milliseconds.
float CwDecoder::word_space_threshold_ms() const noexcept {
    // Require both the standard word-space floor (>= 5.5*dit) and adaptive character-space clearance (>= 1.85*char_space_ms).
    const float floor_ms = 5.5f * dit_ms_;
    const float adaptive_ms = 1.85f * char_space_ms_;
    const float upper_cap_ms = std::max(14.0f * dit_ms_, 2.15f * char_space_ms_);
    return std::clamp(std::max(floor_ms, adaptive_ms), floor_ms, std::min(upper_cap_ms, 2600.0f));
}

/// @brief Decodes and emits the accumulated dit/dah sequence via MorseTable, then clears the pattern buffer.
void CwDecoder::emit_current_pattern() {
    if (current_pattern_.empty()) {
        return;
    }
    const std::string decoded = MorseTable::decode(current_pattern_);
    current_pattern_.clear();
    if (!decoded.empty()) {
        has_emitted_char_ = true;
        last_emitted_was_space_ = false;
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
