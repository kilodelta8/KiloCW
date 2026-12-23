//---------------------------------------------
// @file: core/include/kilocw/dsp/rx_pipeline.hpp
// @author: John Durham (KD8UFZ)
// @date: 2026-12-06
// @description: End-to-end RX DSP chain combining audio metering, decimated waterfall FFT, cascaded narrow bandpass filtering, Goertzel detection, and adaptive CW decoding.
// @license: SPDX-License-Identifier: GPL-3.0-or-later
//---------------------------------------------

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

/// @brief Complete RX DSP pipeline for CW reception and spectral visualization.
/// @details Runs four processing stages over incoming mono audio:
///   - Peak / RMS audio metering with clipping-hold detection.
///   - Anti-aliased 4x decimation feeding a 2048-point Hann-windowed FFT waterfall (200-1200 Hz, 256 bins).
///   - Three-stage cascaded narrow bandpass filter feeding a Hann-windowed Goertzel tone detector.
///   - Adaptive 5-45 WPM CW decoder with percentile noise-floor AGC and squelch.
class RxPipeline {
public:
    /// @brief Callback invoked whenever a new 256-bin waterfall magnitude row (in dBFS) is computed.
    using WaterfallRowCallback = std::function<void(const float* bins, size_t count)>;

    /// @brief Callback invoked whenever the CW decoder emits decoded characters or spaces.
    using TextCallback = std::function<void(const std::string&)>;

    /// @brief Constructs the RX pipeline configured for the given audio sample rate.
    /// @param sample_rate Input audio sample rate in Hertz (default `kDefaultSampleRate`).
    explicit RxPipeline(int sample_rate = kDefaultSampleRate);

    /// @brief Updates the input sample rate and reconfigures all decimation, bandpass, Goertzel, and decoder stages.
    /// @param sample_rate New audio sample rate in Hertz.
    void set_sample_rate(int sample_rate);

    /// @brief Returns the currently configured audio sample rate in Hertz.
    /// @return Sample rate in Hz.
    int sample_rate() const noexcept { return sample_rate_; }

    /// @brief Tunes the cascaded bandpass filter and Goertzel detector lock frequency.
    /// @param freq_hz Desired CW center frequency in Hertz (clamped within waterfall passband bounds).
    void set_lock_frequency(float freq_hz);

    /// @brief Returns the active decoder lock frequency in Hertz.
    /// @return Lock pitch in Hz.
    float lock_frequency() const noexcept { return lock_freq_hz_; }

    /// @brief Sets the narrowband CW filter passband width in Hertz (`50..750 Hz`).
    /// @param bw_hz Desired passband width in Hz.
    void set_filter_bandwidth_hz(float bw_hz);

    /// @brief Returns the active narrowband CW filter passband width in Hertz.
    float filter_bandwidth_hz() const noexcept { return filter_bandwidth_hz_; }

    /// @brief Finds the nearest identifiable CW signal peak above the noise floor relative to @p ref_hz.
    /// @param ref_hz Current cursor frequency in Hz.
    /// @param out_peak_hz Receives the sub-bin refined peak frequency in `[kWaterfallMinHz, kWaterfallMaxHz]`.
    /// @return `true` if a distinct CW signal peak was found; `false` if only noise is present.
    bool find_nearest_signal_peak_hz(float ref_hz, float& out_peak_hz) const;

    /// @brief Sets the minimum SNR squelch threshold forwarded to the CW decoder.
    /// @param snr_db Squelch threshold in decibels.
    void set_squelch_db(float snr_db);

    /// @brief Returns the active CW decoder squelch threshold in decibels.
    /// @return Squelch threshold in dB.
    float squelch_db() const noexcept { return decoder_.squelch_db(); }

    /// @brief Registers the callback that receives completed waterfall rows.
    /// @param cb Callable accepting a pointer to `kWaterfallBins` dBFS values and the bin count.
    void set_waterfall_callback(WaterfallRowCallback cb) { wf_cb_ = std::move(cb); }

    /// @brief Registers the callback that receives decoded CW text strings.
    /// @param cb Callable accepting decoded ASCII/prosign text chunks.
    void set_text_callback(TextCallback cb);

    /// @brief Resets all filter states, FFT buffers, Goertzel state, decoder history, and audio meters.
    void reset();

    /// @brief Processes a block of incoming mono float audio samples in `[-1.0, 1.0]`.
    /// @param samples Pointer to contiguous input audio samples.
    /// @param count Number of samples in the buffer.
    void process_samples(const float* samples, size_t count);

    /// @brief Returns the latest computed audio metering snapshot (RMS, peak, dBFS, clipping).
    /// @return Copy of current `AudioMetrics`.
    AudioMetrics audio_metrics() const noexcept { return metrics_; }

    /// @brief Returns the latest CW decoder telemetry snapshot (lock freq, WPM, SNR, levels, lock state).
    /// @return Populated `DecoderTelemetry` struct.
    DecoderTelemetry telemetry() const noexcept;

private:
    /// @brief Recalculates anti-aliasing lowpass, cascaded bandpass, Goertzel, and decoder timing parameters.
    void reconfigure_filters();

    /// @brief Runs the 2048-point FFT on the decimated ring buffer, maps bins to 256 waterfall columns, and fires `wf_cb_`.
    void emit_waterfall_row();

    /// @brief Current input audio sample rate in Hertz.
    int sample_rate_ = kDefaultSampleRate;
    /// @brief Tuned CW tone lock frequency in Hertz.
    float lock_freq_hz_ = kDefaultSidetoneHz;
    /// @brief Configured CW filter passband width in Hertz (`50..750 Hz`).
    float filter_bandwidth_hz_ = 200.0f;

    // Decimation by 4 for sharp 300-1200 Hz waterfall FFT (12 kHz -> 2048-pt FFT = 5.86 Hz/bin)
    /// @brief Integer decimation factor applied prior to the waterfall FFT.
    static constexpr size_t kDecimation = 4;
    /// @brief Transform size for the decimated waterfall FFT.
    static constexpr size_t kFftSize = 2048;
    /// @brief Hop size in decimated samples between consecutive waterfall rows (~21.3 ms at 12 kHz -> ~46.9 rows/sec).
    static constexpr size_t kFftHop = 256;

    /// @brief First stage of the 4th-order anti-aliasing lowpass filter before 4x decimation.
    Biquad decim_lp1_;
    /// @brief Second stage of the 4th-order anti-aliasing lowpass filter before 4x decimation.
    Biquad decim_lp2_;
    /// @brief Sample counter modulo `kDecimation` selecting every 4th filtered sample.
    size_t decim_phase_ = 0;

    /// @brief Circular buffer holding the most recent `kFftSize` decimated samples.
    std::vector<float> fft_ring_;
    /// @brief Current write position inside `fft_ring_`.
    size_t fft_write_pos_ = 0;
    /// @brief Counter tracking decimated samples since the last waterfall FFT hop.
    size_t fft_hop_counter_ = 0;
    /// @brief Linearized time-ordered FFT input scratch buffer of length `kFftSize`.
    std::vector<float> fft_ordered_;
    /// @brief Single-sided FFT magnitude output buffer in dBFS (`kFftSize / 2 + 1` bins).
    std::vector<float> fft_mag_db_;
    /// @brief Interpolated 256-bin waterfall row covering `[kWaterfallMinHz, kWaterfallMaxHz]`.
    std::array<float, kWaterfallBins> wf_row_{};
    /// @brief Fast-attack / slow-decay smoothed waterfall spectrum used by nearest-signal SNAP peak detection.
    std::array<float, kWaterfallBins> wf_smooth_db_{};
    /// @brief True once at least one waterfall FFT frame has populated `wf_smooth_db_`.
    bool wf_smooth_valid_ = false;
    /// @brief Radix-2 FFT engine instance for waterfall spectral analysis.
    RealFFT fft_;

    // Narrow 3-stage cascaded bandpass + Goertzel + adaptive CW decoder
    /// @brief First narrow bandpass biquad centered at `lock_freq_hz_`.
    Biquad bp1_;
    /// @brief Second narrow bandpass biquad centered at `lock_freq_hz_`.
    Biquad bp2_;
    /// @brief Third narrow bandpass biquad centered at `lock_freq_hz_`.
    Biquad bp3_;
    /// @brief Single-frequency Hann-windowed Goertzel tone envelope detector.
    GoertzelDetector goertzel_;
    /// @brief Adaptive CW timing and Morse decoding state machine.
    CwDecoder decoder_;

    // Metering
    /// @brief Most recently published audio level metrics.
    AudioMetrics metrics_{};
    /// @brief Peak amplitude accumulator over the active metering window.
    float meter_peak_hold_ = 0.0f;
    /// @brief Sum-of-squares accumulator for RMS computation over the active metering window.
    float meter_rms_acc_ = 0.0f;
    /// @brief Number of samples accumulated in the current metering window.
    size_t meter_samples_ = 0;
    /// @brief Remaining samples to hold the clipping indicator true after a full-scale transient.
    size_t clip_hold_samples_ = 0;

    /// @brief Registered callback for newly computed waterfall rows.
    WaterfallRowCallback wf_cb_;
    /// @brief Registered callback for decoded CW text output.
    TextCallback text_cb_;
};

}  // namespace kilocw::dsp
