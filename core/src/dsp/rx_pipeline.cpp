//---------------------------------------------
// @file: core/src/dsp/rx_pipeline.cpp
// @author: John Durham (KD8UFZ)
// @date: 2026-12-06
// @description: Dual-path CW receive DSP pipeline performing audio metering, 4x-decimated FFT waterfall generation, and narrowband Goertzel CW decoding.
// @license: SPDX-License-Identifier: GPL-3.0-or-later
//---------------------------------------------

#include "kilocw/dsp/rx_pipeline.hpp"

#include <algorithm>
#include <cmath>

namespace kilocw::dsp {

/// @brief Constructs the RX DSP pipeline with pre-allocated FFT buffers, Goertzel detector, and adaptive CW decoder.
/// @param sample_rate Input audio sample rate in Hz (clamped to >= 8000 Hz).
RxPipeline::RxPipeline(int sample_rate)
    : sample_rate_(std::max(sample_rate, 8000)),
      fft_ring_(kFftSize, 0.0f),
      fft_ordered_(kFftSize, 0.0f),
      fft_mag_db_(kFftSize / 2 + 1, -120.0f),
      fft_(kFftSize),
      goertzel_(static_cast<float>(sample_rate_), kDefaultSidetoneHz, 192),
      decoder_(4.0f) {
    reconfigure_filters();
}

/// @brief Updates the input audio sample rate and rebuilds all dependent DSP filters and buffers.
/// @param sample_rate New audio sampling frequency in Hz (clamped to >= 8000 Hz).
void RxPipeline::set_sample_rate(int sample_rate) {
    const int clamped = std::max(sample_rate, 8000);
    // Avoid unnecessary filter resets if the effective sample rate did not change.
    if (clamped == sample_rate_) {
        return;
    }
    sample_rate_ = clamped;
    reconfigure_filters();
    reset();
}

/// @brief Tunes the narrowband CW decoder path to a new target audio pitch within the waterfall span.
/// @param freq_hz Desired CW carrier audio pitch in Hz (clamped to `[kWaterfallMinHz, kWaterfallMaxHz]`).
void RxPipeline::set_lock_frequency(float freq_hz) {
    const float clamped = std::clamp(freq_hz, kWaterfallMinHz, kWaterfallMaxHz);
    // Ignore sub-0.01 Hz no-op retunes to avoid resetting adaptive decoder state.
    if (std::abs(clamped - lock_freq_hz_) < 0.01f) {
        return;
    }
    lock_freq_hz_ = clamped;
    reconfigure_filters();
    // Reset decoder pattern/mark tracking when tuning to a new station so old WPM/envelope levels do not linger.
    decoder_.reset();
}

/// @brief Updates the cascaded bandpass filter bandwidth (`50..750 Hz`) without resetting adaptive decoder state.
/// @param bw_hz Desired passband width in Hz.
void RxPipeline::set_filter_bandwidth_hz(float bw_hz) {
    const float clamped = std::clamp(bw_hz, 50.0f, 750.0f);
    if (std::abs(clamped - filter_bandwidth_hz_) < 0.5f) {
        return;
    }
    filter_bandwidth_hz_ = clamped;
    reconfigure_filters();
}

/// @brief Finds the nearest identifiable CW signal peak above the smoothed waterfall noise floor relative to @p ref_hz.
bool RxPipeline::find_nearest_signal_peak_hz(float ref_hz, float& out_peak_hz) const {
    if (!wf_smooth_valid_) {
        return false;
    }

    // Estimate band noise floor using the 25th percentile across the 200..1200 Hz waterfall span.
    std::array<float, kWaterfallBins> sorted = wf_smooth_db_;
    std::sort(sorted.begin(), sorted.end());
    const float noise_floor_db = sorted[kWaterfallBins / 4];
    const float prominence_db = std::max(7.5f, decoder_.squelch_db() * 0.55f);
    const float threshold_db = std::max(noise_floor_db + prominence_db, -86.0f);

    const float bin_span_hz = (kWaterfallMaxHz - kWaterfallMinHz) / static_cast<float>(kWaterfallBins - 1);
    bool found = false;
    float best_hz = ref_hz;
    float best_dist = 1e9f;

    // Require local dominance over +/-3 bins (~12 Hz) so window sidelobes of one carrier do not form false peaks.
    constexpr int kNeighborhood = 3;
    for (size_t i = 1; i + 1 < kWaterfallBins; ++i) {
        const float v = wf_smooth_db_[i];
        if (v < threshold_db) {
            continue;
        }
        bool is_local_max = true;
        const size_t lo = (i > static_cast<size_t>(kNeighborhood)) ? (i - kNeighborhood) : 0;
        const size_t hi = std::min(kWaterfallBins - 1, i + kNeighborhood);
        for (size_t j = lo; j <= hi; ++j) {
            if (j == i) continue;
            if (wf_smooth_db_[j] > v || (wf_smooth_db_[j] == v && j < i)) {
                is_local_max = false;
                break;
            }
        }
        if (!is_local_max) {
            continue;
        }

        // 3-point parabolic sub-bin interpolation for dead-on cursor centering.
        const float v_prev = wf_smooth_db_[i - 1];
        const float v_next = wf_smooth_db_[i + 1];
        const float denom = v_prev - 2.0f * v + v_next;
        float delta = 0.0f;
        if (denom < -1e-6f) {
            delta = std::clamp(0.5f * (v_prev - v_next) / denom, -0.5f, 0.5f);
        }
        const float peak_hz = std::clamp(
            kWaterfallMinHz + (static_cast<float>(i) + delta) * bin_span_hz,
            kWaterfallMinHz,
            kWaterfallMaxHz);

        const float dist = std::abs(peak_hz - ref_hz);
        if (!found || dist < best_dist) {
            found = true;
            best_dist = dist;
            best_hz = peak_hz;
        }
    }

    if (found) {
        out_peak_hz = best_hz;
    }
    return found;
}

/// @brief Forwards the user squelch SNR threshold to the adaptive CW decoder.
/// @param snr_db Minimum SNR in dB required to un-squelch decoding.
void RxPipeline::set_squelch_db(float snr_db) {
    decoder_.set_squelch_db(snr_db);
}

/// @brief Registers the callback invoked whenever decoded Morse characters or word spaces are emitted.
/// @param cb Text output callback stored locally and forwarded into CwDecoder.
void RxPipeline::set_text_callback(TextCallback cb) {
    text_cb_ = std::move(cb);
    decoder_.set_text_callback(text_cb_);
}

/// @brief Designs all sample-rate- and pitch-dependent filters (decimation LPF, 3-stage BPF, and Goertzel block).
void RxPipeline::reconfigure_filters() {
    const float sr = static_cast<float>(sample_rate_);
    // 4th-order Butterworth anti-aliasing LPF before 4x decimation (cutoff well below Nyquist/4).
    // Cascade of two 2nd-order sections with canonical Butterworth pole Q values:
    //   Q1 = 1 / (2*cos(3*pi/8)) ~= 0.5411961, Q2 = 1 / (2*cos(pi/8)) ~= 1.3065630.
    const float decim_nyquist = sr / (2.0f * static_cast<float>(kDecimation));
    const float lpf_cutoff = std::min(2200.0f, decim_nyquist * 0.40f);
    decim_lp1_.configure_lowpass(sr, lpf_cutoff, 0.5411961f);
    decim_lp2_.configure_lowpass(sr, lpf_cutoff, 1.3065630f);

    // Narrow 3-stage cascaded bandpass around lock_freq_hz_ synced to filter_bandwidth_hz_ (50-750 Hz).
    // Scaling by 0.60 accounts for the bandwidth narrowing of 3 cascaded identical 2nd-order sections.
    const float eff_bw = std::clamp(filter_bandwidth_hz_, 50.0f, 750.0f);
    const float q = std::clamp(lock_freq_hz_ / (eff_bw * 0.60f), 1.1f, 12.0f);
    bp1_.configure_bandpass(sr, lock_freq_hz_, q);
    bp2_.configure_bandpass(sr, lock_freq_hz_, q);
    bp3_.configure_bandpass(sr, lock_freq_hz_, q);

    // Target 4 ms Goertzel envelope frame (~192 samples at 48 kHz -> 250 frames/s) for crisp 45 WPM dit resolution.
    const size_t block_samples =
        static_cast<size_t>(std::max<long long>(32LL, std::llround(0.004 * static_cast<double>(sample_rate_))));
    goertzel_.configure(sr, lock_freq_hz_, block_samples);
    decoder_.set_frame_ms(goertzel_.frame_duration_ms());
}

/// @brief Clears all filter delay lines, FFT ring history, decoder state, and audio level meters.
void RxPipeline::reset() {
    decim_lp1_.reset();
    decim_lp2_.reset();
    decim_phase_ = 0;

    std::fill(fft_ring_.begin(), fft_ring_.end(), 0.0f);
    fft_write_pos_ = 0;
    fft_hop_counter_ = 0;
    wf_smooth_db_.fill(-120.0f);
    wf_smooth_valid_ = false;

    bp1_.reset();
    bp2_.reset();
    bp3_.reset();
    goertzel_.reset();
    decoder_.reset();

    metrics_ = AudioMetrics{};
    meter_peak_hold_ = 0.0f;
    meter_rms_acc_ = 0.0f;
    meter_samples_ = 0;
    clip_hold_samples_ = 0;
}

/// @brief Processes a block of mono float32 RX audio samples through metering, waterfall FFT, and CW decoding.
/// @param samples Pointer to input PCM samples in nominal `[-1.0, 1.0]` range.
/// @param count Number of samples to process.
void RxPipeline::process_samples(const float* samples, size_t count) {
    if (samples == nullptr || count == 0) {
        return;
    }

    // Update meters at ~30 Hz; hold the clip indicator for 0.5 s after any overload.
    const size_t meter_window = static_cast<size_t>(std::max(sample_rate_ / 30, 256));
    const size_t clip_hold_len = static_cast<size_t>(sample_rate_ / 2);

    for (size_t i = 0; i < count; ++i) {
        float x = samples[i];
        if (!std::isfinite(x)) {
            // Reset narrowband IIR state so a bad hardware audio frame cannot latch NaNs.
            bp1_.reset();
            bp2_.reset();
            bp3_.reset();
            goertzel_.reset();
            x = 0.0f;
        }
        const float ax = std::abs(x);

        if (ax > meter_peak_hold_) {
            meter_peak_hold_ = ax;
        }
        meter_rms_acc_ += x * x;
        ++meter_samples_;
        if (ax >= 0.985f) {
            clip_hold_samples_ = clip_hold_len;
        } else if (clip_hold_samples_ > 0) {
            --clip_hold_samples_;
        }

        if (meter_samples_ >= meter_window) {
            const float rms = std::sqrt(meter_rms_acc_ / static_cast<float>(meter_samples_));
            metrics_.rms = rms;
            metrics_.peak = meter_peak_hold_;
            metrics_.rms_db = std::clamp(20.0f * std::log10(std::max(rms, 1e-5f)), -96.0f, 0.0f);
            metrics_.peak_db = std::clamp(20.0f * std::log10(std::max(meter_peak_hold_, 1e-5f)), -96.0f, 0.0f);
            metrics_.clipping = (clip_hold_samples_ > 0);

            meter_peak_hold_ *= 0.65f;  // visual peak decay
            meter_rms_acc_ = 0.0f;
            meter_samples_ = 0;
        }

        // Waterfall path: 4th-order anti-alias LPF -> 4x decimation -> FFT ring.
        const float lp = decim_lp2_.process(decim_lp1_.process(x));
        ++decim_phase_;
        if (decim_phase_ >= kDecimation) {
            decim_phase_ = 0;
            fft_ring_[fft_write_pos_] = lp;
            fft_write_pos_ = (fft_write_pos_ + 1) % kFftSize;
            ++fft_hop_counter_;
            if (fft_hop_counter_ >= kFftHop) {
                fft_hop_counter_ = 0;
                emit_waterfall_row();
            }
        }

        // CW decoder path: 3-stage narrow bandpass -> Goertzel -> adaptive decoder.
        const float bp = bp3_.process(bp2_.process(bp1_.process(x)));
        float mag = 0.0f;
        if (goertzel_.process_sample(bp, mag)) {
            // Use the max of previous and partial-window RMS so CwDecoder rejects sudden loud QRM bleed immediately.
            const float cur_rms = (meter_samples_ > 0)
                                      ? std::sqrt(meter_rms_acc_ / static_cast<float>(meter_samples_))
                                      : metrics_.rms;
            const float broadband_rms = std::max(metrics_.rms, cur_rms);
            decoder_.process_envelope(mag, broadband_rms);
        }
    }
}

/// @brief Linearizes the decimated FFT ring, computes dBFS spectrum, interpolates onto waterfall bins, and emits the row.
void RxPipeline::emit_waterfall_row() {
    // Linearize circular ring into chronological order [oldest .. newest].
    const size_t first_chunk = kFftSize - fft_write_pos_;
    std::copy(fft_ring_.begin() + static_cast<std::ptrdiff_t>(fft_write_pos_),
              fft_ring_.end(),
              fft_ordered_.begin());
    std::copy(fft_ring_.begin(),
              fft_ring_.begin() + static_cast<std::ptrdiff_t>(fft_write_pos_),
              fft_ordered_.begin() + static_cast<std::ptrdiff_t>(first_chunk));

    fft_.compute_magnitude_db(fft_ordered_.data(), fft_mag_db_.data());

    // Interpolate FFT bins linearly onto [kWaterfallMinHz, kWaterfallMaxHz].
    const float decim_sr = static_cast<float>(sample_rate_) / static_cast<float>(kDecimation);
    const float bin_hz = decim_sr / static_cast<float>(kFftSize);
    const size_t max_fft_bin = fft_.num_bins() - 1;

    for (size_t i = 0; i < kWaterfallBins; ++i) {
        const float frac = static_cast<float>(i) / static_cast<float>(kWaterfallBins - 1);
        const float hz = kWaterfallMinHz + frac * (kWaterfallMaxHz - kWaterfallMinHz);
        const float fbin = hz / bin_hz;
        const size_t b0 = std::min(static_cast<size_t>(fbin), max_fft_bin);
        const size_t b1 = std::min(b0 + 1, max_fft_bin);
        const float t = fbin - static_cast<float>(b0);
        wf_row_[i] = fft_mag_db_[b0] * (1.0f - t) + fft_mag_db_[b1] * t;
    }

    // Fast-attack / slow-decay spectral envelope keeps keyed CW carriers visible to SNAP between dits/spaces.
    if (!wf_smooth_valid_) {
        wf_smooth_db_ = wf_row_;
        wf_smooth_valid_ = true;
    } else {
        for (size_t i = 0; i < kWaterfallBins; ++i) {
            const float alpha = (wf_row_[i] > wf_smooth_db_[i]) ? 0.55f : 0.08f;
            wf_smooth_db_[i] = alpha * wf_row_[i] + (1.0f - alpha) * wf_smooth_db_[i];
        }
    }

    if (wf_cb_) {
        wf_cb_(wf_row_.data(), kWaterfallBins);
    }
}

/// @brief Snapshots current lock frequency and adaptive CW decoder telemetry metrics.
/// @return DecoderTelemetry struct containing WPM, SNR, signal/noise/threshold levels, and lock flags.
DecoderTelemetry RxPipeline::telemetry() const noexcept {
    DecoderTelemetry t{};
    t.locked_freq_hz = lock_freq_hz_;
    t.estimated_wpm = decoder_.estimated_wpm();
    t.snr_db = decoder_.snr_db();
    t.signal_level = decoder_.signal_level();
    t.noise_floor = decoder_.noise_floor();
    t.threshold = decoder_.threshold();
    t.key_down = decoder_.key_down();
    t.signal_locked = decoder_.signal_locked();
    return t;
}

}  // namespace kilocw::dsp
