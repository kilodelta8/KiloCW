// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 John Durham (KD8UFZ)

#include "kilocw/dsp/cw_decoder.hpp"

#include <algorithm>
#include <cmath>
#include <numeric>

#include "kilocw/dsp/morse_table.hpp"

namespace kilocw::dsp {

namespace {
constexpr float kMinDitMs = 1200.0f / kMaxWpm;  // 26.67 ms (45 WPM)
constexpr float kMaxDitMs = 1200.0f / kMinWpm;  // 240.0 ms (5 WPM)
constexpr float kAbsNoiseFloor = 5e-4f;
constexpr float kDebounceMs = 12.0f;  // rejects impulsive static clicks < 12 ms
}  // namespace

CwDecoder::CwDecoder(float frame_ms) : frame_ms_(std::max(frame_ms, 1.0f)) {
    env_ring_.assign(kHistoryBuckets, 0.0f);
    scratch_sort_.reserve(kHistoryBuckets);
    set_squelch_db(14.5f);
    reset();
}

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
    current_pattern_.clear();
    word_space_emitted_ = true;
    has_emitted_char_ = false;
}

void CwDecoder::set_frame_ms(float frame_ms) {
    frame_ms_ = std::max(frame_ms, 1.0f);
}

void CwDecoder::set_squelch_db(float snr_db) {
    squelch_db_ = std::clamp(snr_db, 3.0f, 30.0f);
    squelch_ratio_ = std::pow(10.0f, squelch_db_ / 20.0f);
}

void CwDecoder::update_adaptive_levels(float env) {
    // 1-pole smoothing reduces Rayleigh noise variance while keeping <8 ms edge response
    constexpr float kSmoothAlpha = 0.45f;
    smooth_env_ = kSmoothAlpha * env + (1.0f - kSmoothAlpha) * smooth_env_;

    // Fast peak tracker only responds to 3-frame sustained energy (12 ms)
    // so short static impulses never inflate the AGC peak.
    const float sustained = std::min({smooth_env_, prev_env_, prev2_env_});
    prev2_env_ = prev_env_;
    prev_env_ = smooth_env_;
    if (sustained > fast_peak_) {
        fast_peak_ = 0.55f * sustained + 0.45f * fast_peak_;
    } else {
        fast_peak_ *= 0.9985f;  // ~2.6 s decay constant at 4 ms/frame (survives 5 WPM word gaps)
    }

    // Accumulate 20 ms buckets into 3.2-second rolling window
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

        const size_t n = scratch_sort_.size();
        const float p15 = scratch_sort_[static_cast<size_t>(static_cast<float>(n - 1) * 0.15f)];
        const float p95 = scratch_sort_[static_cast<size_t>(static_cast<float>(n - 1) * 0.95f)];

        // During initial 1.2s warmup, only track downward (or steady quiet noise) so
        // starting immediately on a key-down dah never drags noise_floor up to signal level.
        const float target_noise = std::max(p15, kAbsNoiseFloor);
        if (target_noise < noise_floor_) {
            noise_floor_ = 0.40f * target_noise + 0.60f * noise_floor_;
        } else if (env_ring_count_ >= 40) {
            noise_floor_ = 0.10f * target_noise + 0.90f * noise_floor_;
        } else if (p95 < target_noise * 2.5f) {
            // Pure noise during warmup (flat distribution): converge quickly
            noise_floor_ = 0.65f * target_noise + 0.35f * noise_floor_;
        }

        signal_peak_ = std::max({p95, fast_peak_, noise_floor_ * 1.05f});
    } else {
        signal_peak_ = std::max(signal_peak_, fast_peak_);
    }

    const float ratio = signal_peak_ / std::max(noise_floor_, kAbsNoiseFloor);
    snr_db_ = 20.0f * std::log10(std::max(ratio, 1.0f));

    // Adaptive hysteresis thresholds guarded by squelch ratio
    const float min_high = std::max(noise_floor_ * squelch_ratio_, kAbsNoiseFloor * 3.5f);
    const float min_low = std::max(noise_floor_ * std::max(1.6f, squelch_ratio_ * 0.65f),
                                   kAbsNoiseFloor * 2.0f);

    const float span = std::max(signal_peak_ - noise_floor_, 0.0f);
    thresh_high_ = std::max(noise_floor_ + 0.48f * span, min_high);
    thresh_low_ = std::max(noise_floor_ + 0.28f * span, min_low);
    if (thresh_low_ > thresh_high_ * 0.85f) {
        thresh_low_ = thresh_high_ * 0.85f;
    }

    signal_locked_ = (ratio >= squelch_ratio_) && (signal_peak_ > kAbsNoiseFloor * 3.5f);
}

void CwDecoder::process_envelope(float magnitude, float broadband_rms) {
    // Reject adjacent-channel filter bleed-through (>32 dB below total broadband audio)
    const float bleed_floor = broadband_rms * 0.025f;
    const float gated_mag = (magnitude < bleed_floor) ? (magnitude * 0.25f) : magnitude;
    update_adaptive_levels(gated_mag);

    // During first 80 ms of startup, if broadband noise dominates over in-band tone,
    // allow noise_floor to settle before gating key-down.
    const bool settling_noise = (env_ring_count_ < 4) && (broadband_rms > 0.0f) &&
                                (smooth_env_ < broadband_rms * 0.65f);

    // Schmitt trigger
    if (!raw_key_down_) {
        if (!settling_noise && smooth_env_ >= thresh_high_ && smooth_env_ >= bleed_floor * 1.4f) {
            raw_key_down_ = true;
        }
    } else {
        if (smooth_env_ <= thresh_low_ || smooth_env_ < bleed_floor) {
            raw_key_down_ = false;
        }
    }

    // Symmetric debounce filter (rejects spikes & micro-dips < kDebounceMs)
    if (raw_key_down_ != debounced_key_down_) {
        pending_state_ms_ += frame_ms_;
        if (pending_state_ms_ >= kDebounceMs) {
            const float finished_duration = current_state_ms_;
            const bool was_key_down = debounced_key_down_;
            debounced_key_down_ = raw_key_down_;
            current_state_ms_ = pending_state_ms_;
            pending_state_ms_ = 0.0f;

            if (was_key_down) {
                // Completed a mark (key-down pulse)
                on_mark_complete(finished_duration);
                quiet_frames_ms_ = 0.0f;
            }
        }
    } else {
        if (pending_state_ms_ > 0.0f) {
            // Brief glitch reverted before kDebounceMs; absorb into current state
            current_state_ms_ += pending_state_ms_;
            pending_state_ms_ = 0.0f;
        }
        current_state_ms_ += frame_ms_;
    }

    // Space handling while key is up
    if (!debounced_key_down_ && !raw_key_down_) {
        quiet_frames_ms_ += frame_ms_;

        // Emit character after inter-character gap (>= 2.15 * dit)
        if (!current_pattern_.empty() && current_state_ms_ >= 2.15f * dit_ms_) {
            emit_current_pattern();
        }

        // Emit word space after >= 5.3 * dit
        if (has_emitted_char_ && !word_space_emitted_ && current_state_ms_ >= 5.3f * dit_ms_) {
            emit_text(" ");
            word_space_emitted_ = true;
        }

        // If band has been quiet for > 8 seconds, softly reset mark history for next sender
        if (quiet_frames_ms_ > 8000.0f && !recent_marks_.empty()) {
            recent_marks_.clear();
        }
    }
}

void CwDecoder::on_mark_complete(float duration_ms) {
    // Discard implausibly short or long pulses (static crash ring < 18 ms or tuning carrier)
    if (duration_ms < 18.0f || duration_ms > 1200.0f) {
        return;
    }

    recent_marks_.push_back(duration_ms);
    if (recent_marks_.size() > kMaxMarkHistory) {
        recent_marks_.pop_front();
    }

    update_wpm_from_marks();

    // Classify as dit ('.') or dah ('-') around 2.0 * dit_ms
    const char sym = (duration_ms < 2.0f * dit_ms_) ? '.' : '-';
    current_pattern_.push_back(sym);
    word_space_emitted_ = false;

    // Guard against runaway invalid pattern
    if (current_pattern_.size() >= 9) {
        emit_current_pattern();
    }
}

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

    const float spread = d_max / d_min;
    if (spread >= 1.85f) {
        // 1D 2-means clustering separating dits (1x) and dahs (3x)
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

        const float cluster_ratio = long_mean / std::max(short_mean, 1.0f);
        if (cluster_ratio >= 1.9f && cluster_ratio <= 4.5f) {
            const float candidate_dit =
                std::clamp(0.55f * short_mean + 0.45f * (long_mean / 3.0f), kMinDitMs, kMaxDitMs);
            const float rel_diff = std::abs(candidate_dit - dit_ms_) / std::max(dit_ms_, 1.0f);

            // Fast acquisition at start of signal or on major WPM shift, smooth tracking once locked
            const float alpha = (recent_marks_.size() <= 6 || rel_diff > 0.35f) ? 0.75f : 0.25f;
            dit_ms_ = std::clamp((1.0f - alpha) * dit_ms_ + alpha * candidate_dit, kMinDitMs, kMaxDitMs);
        }
    } else if (recent_marks_.size() >= 6) {
        // Uniform marks (e.g. "SSSSS" or "OOOOO"): only re-anchor if clearly far from current dit_ms
        float avg = std::accumulate(recent_marks_.begin(), recent_marks_.end(), 0.0f) /
                    static_cast<float>(recent_marks_.size());
        if (avg < 0.55f * dit_ms_) {
            dit_ms_ = std::clamp(avg, kMinDitMs, kMaxDitMs);
        } else if (avg > 4.5f * dit_ms_) {
            dit_ms_ = std::clamp(avg / 3.0f, kMinDitMs, kMaxDitMs);
        }
    }
}

void CwDecoder::emit_current_pattern() {
    if (current_pattern_.empty()) {
        return;
    }
    const std::string decoded = MorseTable::decode(current_pattern_);
    current_pattern_.clear();
    if (!decoded.empty()) {
        has_emitted_char_ = true;
        emit_text(decoded);
    }
}

void CwDecoder::emit_text(const std::string& text) {
    if (text_cb_ && !text.empty()) {
        text_cb_(text);
    }
}

void CwDecoder::flush() {
    emit_current_pattern();
}

}  // namespace kilocw::dsp
