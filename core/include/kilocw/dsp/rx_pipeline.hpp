// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 John Durham (KD8UFZ)

#pragma once

#include <array>
#include <cstddef>
#include <functional>
#include <string>
#include <vector>

#include "kilocw/dsp/biquad.hpp"
#include "kilocw/dsp/cw_decoder.hpp"
#include "kilocw/dsp/fft.hpp"
#include "kilocw/dsp/goertzel.hpp"
#include "kilocw/types.hpp"

namespace kilocw::dsp {

// Complete RX DSP pipeline:
//   - Peak / RMS audio metering + clipping detection
//   - Anti-aliased 4x decimation + 2048-pt Hann FFT waterfall rows (300-1200 Hz, 256 bins)
//   - Cascaded narrow bandpass filter + Hann-windowed Goertzel tone detector
//   - Adaptive 5-45 WPM CW decoder with noise-floor AGC/squelch
class RxPipeline {
public:
    using WaterfallRowCallback = std::function<void(const float* bins, size_t count)>;
    using TextCallback = std::function<void(const std::string&)>;

    explicit RxPipeline(int sample_rate = kDefaultSampleRate);

    void set_sample_rate(int sample_rate);
    int sample_rate() const noexcept { return sample_rate_; }

    // Tune bandpass + Goertzel lock frequency (clamped to [300, 1200] Hz).
    void set_lock_frequency(float freq_hz);
    float lock_frequency() const noexcept { return lock_freq_hz_; }

    void set_squelch_db(float snr_db);
    float squelch_db() const noexcept { return decoder_.squelch_db(); }

    void set_waterfall_callback(WaterfallRowCallback cb) { wf_cb_ = std::move(cb); }
    void set_text_callback(TextCallback cb);

    void reset();

    // Process incoming mono float audio samples in [-1.0, 1.0].
    void process_samples(const float* samples, size_t count);

    AudioMetrics audio_metrics() const noexcept { return metrics_; }
    DecoderTelemetry telemetry() const noexcept;

private:
    void reconfigure_filters();
    void emit_waterfall_row();

    int sample_rate_ = kDefaultSampleRate;
    float lock_freq_hz_ = kDefaultSidetoneHz;

    // Decimation by 4 for sharp 300-1200 Hz waterfall FFT (12 kHz -> 2048-pt FFT = 5.86 Hz/bin)
    static constexpr size_t kDecimation = 4;
    static constexpr size_t kFftSize = 2048;
    static constexpr size_t kFftHop = 256;  // ~21.3 ms at 12 kHz -> ~46.9 rows/sec

    Biquad decim_lp1_;
    Biquad decim_lp2_;
    size_t decim_phase_ = 0;

    std::vector<float> fft_ring_;
    size_t fft_write_pos_ = 0;
    size_t fft_hop_counter_ = 0;
    std::vector<float> fft_ordered_;
    std::vector<float> fft_mag_db_;
    std::array<float, kWaterfallBins> wf_row_{};
    RealFFT fft_;

    // Narrow 3-stage cascaded bandpass + Goertzel + adaptive CW decoder
    Biquad bp1_;
    Biquad bp2_;
    Biquad bp3_;
    GoertzelDetector goertzel_;
    CwDecoder decoder_;

    // Metering
    AudioMetrics metrics_{};
    float meter_peak_hold_ = 0.0f;
    float meter_rms_acc_ = 0.0f;
    size_t meter_samples_ = 0;
    size_t clip_hold_samples_ = 0;

    WaterfallRowCallback wf_cb_;
    TextCallback text_cb_;
};

}  // namespace kilocw::dsp
