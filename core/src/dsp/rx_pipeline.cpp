// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 John Durham (KD8UFZ)

#include "kilocw/dsp/rx_pipeline.hpp"

#include <algorithm>
#include <cmath>

namespace kilocw::dsp {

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

void RxPipeline::set_sample_rate(int sample_rate) {
    const int clamped = std::max(sample_rate, 8000);
    if (clamped == sample_rate_) {
        return;
    }
    sample_rate_ = clamped;
    reconfigure_filters();
    reset();
}

void RxPipeline::set_lock_frequency(float freq_hz) {
    const float clamped = std::clamp(freq_hz, kWaterfallMinHz, kWaterfallMaxHz);
    if (std::abs(clamped - lock_freq_hz_) < 0.01f) {
        return;
    }
    lock_freq_hz_ = clamped;
    reconfigure_filters();
    // Reset decoder pattern/mark tracking when tuning to a new station
    decoder_.reset();
}

void RxPipeline::set_squelch_db(float snr_db) {
    decoder_.set_squelch_db(snr_db);
}

void RxPipeline::set_text_callback(TextCallback cb) {
    text_cb_ = std::move(cb);
    decoder_.set_text_callback(text_cb_);
}

void RxPipeline::reconfigure_filters() {
    const float sr = static_cast<float>(sample_rate_);
    // 4th-order Butterworth anti-aliasing LPF before 4x decimation (cutoff well below Nyquist/4)
    const float decim_nyquist = sr / (2.0f * static_cast<float>(kDecimation));
    const float lpf_cutoff = std::min(2200.0f, decim_nyquist * 0.40f);
    decim_lp1_.configure_lowpass(sr, lpf_cutoff, 0.5411961f);
    decim_lp2_.configure_lowpass(sr, lpf_cutoff, 1.3065630f);

    // Narrow 3-stage cascaded bandpass around lock_freq_hz_ (200-1200 Hz support;
    // Q >= 2.2 keeps ~90 Hz bandwidth even down at 200 Hz while rejecting adjacent signals).
    const float q = std::clamp(lock_freq_hz_ / 110.0f, 2.2f, 12.0f);
    bp1_.configure_bandpass(sr, lock_freq_hz_, q);
    bp2_.configure_bandpass(sr, lock_freq_hz_, q);
    bp3_.configure_bandpass(sr, lock_freq_hz_, q);

    // 4 ms Goertzel block (~192 samples at 48 kHz -> 250 frames/s)
    const size_t block_samples =
        static_cast<size_t>(std::max<long long>(32LL, std::llround(0.004 * static_cast<double>(sample_rate_))));
    goertzel_.configure(sr, lock_freq_hz_, block_samples);
    decoder_.set_frame_ms(goertzel_.frame_duration_ms());
}

void RxPipeline::reset() {
    decim_lp1_.reset();
    decim_lp2_.reset();
    decim_phase_ = 0;

    std::fill(fft_ring_.begin(), fft_ring_.end(), 0.0f);
    fft_write_pos_ = 0;
    fft_hop_counter_ = 0;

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

void RxPipeline::process_samples(const float* samples, size_t count) {
    if (samples == nullptr || count == 0) {
        return;
    }

    const size_t meter_window = static_cast<size_t>(std::max(sample_rate_ / 30, 256));
    const size_t clip_hold_len = static_cast<size_t>(sample_rate_ / 2);  // hold clip LED 0.5 s

    for (size_t i = 0; i < count; ++i) {
        float x = samples[i];
        if (!std::isfinite(x)) {
            // Self-healing NaN/Inf anomaly guard: sanitize sample & reset filters cleanly
            bp1_.reset();
            bp2_.reset();
            bp3_.reset();
            goertzel_.reset();
            x = 0.0f;
        }
        const float ax = std::abs(x);

        // Input metering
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

            meter_peak_hold_ *= 0.65f;  // smooth visual peak decay
            meter_rms_acc_ = 0.0f;
            meter_samples_ = 0;
        }

        // Waterfall path: anti-alias LPF -> 4x decimation -> FFT ring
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

        // CW Decoder path: 3-stage narrow bandpass -> Goertzel tone detector -> adaptive decoder
        const float bp = bp3_.process(bp2_.process(bp1_.process(x)));
        float mag = 0.0f;
        if (goertzel_.process_sample(bp, mag)) {
            const float cur_rms = (meter_samples_ > 0)
                                      ? std::sqrt(meter_rms_acc_ / static_cast<float>(meter_samples_))
                                      : metrics_.rms;
            const float broadband_rms = std::max(metrics_.rms, cur_rms);
            decoder_.process_envelope(mag, broadband_rms);
        }
    }
}

void RxPipeline::emit_waterfall_row() {
    // Linearize circular ring into fft_ordered_
    const size_t first_chunk = kFftSize - fft_write_pos_;
    std::copy(fft_ring_.begin() + static_cast<std::ptrdiff_t>(fft_write_pos_),
              fft_ring_.end(),
              fft_ordered_.begin());
    std::copy(fft_ring_.begin(),
              fft_ring_.begin() + static_cast<std::ptrdiff_t>(fft_write_pos_),
              fft_ordered_.begin() + static_cast<std::ptrdiff_t>(first_chunk));

    fft_.compute_magnitude_db(fft_ordered_.data(), fft_mag_db_.data());

    // Map FFT bins linearly onto [kWaterfallMinHz, kWaterfallMaxHz] across kWaterfallBins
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

    if (wf_cb_) {
        wf_cb_(wf_row_.data(), kWaterfallBins);
    }
}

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
