//---------------------------------------------
// @file: core/src/dsp/fft.cpp
// @author: John Durham (KD8UFZ)
// @date: 2026-12-06
// @description: Radix-2 Cooley-Tukey FFT with Hann windowing and calibrated single-sided dBFS magnitude spectrum output.
// @license: SPDX-License-Identifier: GPL-3.0-or-later
//---------------------------------------------

#include "kilocw/dsp/fft.hpp"

#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace kilocw::dsp {

namespace {
/// @brief Full-circle constant 2*pi used for Hann window and twiddle-factor phase computation.
constexpr double kTwoPi = 6.283185307179586476925286766559;
}

/// @brief Constructs a RealFFT plan and precomputes bit-reversal indices, Hann window, and twiddle factors.
/// @param fft_size Transform length N (must be a power of 2 and >= 2).
/// @throws std::invalid_argument If @p fft_size is < 2 or not a power of two.
RealFFT::RealFFT(size_t fft_size) : n_(fft_size), log2_n_(0) {
    // Validate power-of-two constraint using bit trick (n & (n - 1)) == 0.
    if (n_ < 2 || (n_ & (n_ - 1)) != 0) {
        throw std::invalid_argument("FFT size must be a power of 2 >= 2");
    }
    // Compute log2(N), i.e. the number of radix-2 butterfly stages.
    for (size_t tmp = n_; tmp > 1; tmp >>= 1) {
        ++log2_n_;
    }

    // Precompute bit-reversed permutation table for decimation-in-time (DIT) in-place input loading.
    bit_rev_.resize(n_);
    for (size_t i = 0; i < n_; ++i) {
        size_t rev = 0;
        size_t x = i;
        for (size_t b = 0; b < log2_n_; ++b) {
            rev = (rev << 1) | (x & 1u);
            x >>= 1;
        }
        bit_rev_[i] = rev;
    }

    // Precompute periodic Hann window w[i] = 0.5 * (1 - cos(2*pi*i / N)) and its coherent gain sum.
    window_.resize(n_);
    double w_sum = 0.0;
    for (size_t i = 0; i < n_; ++i) {
        const double w = 0.5 * (1.0 - std::cos(kTwoPi * static_cast<double>(i) / static_cast<double>(n_)));
        window_[i] = static_cast<float>(w);
        w_sum += w;
    }
    // Single-sided coherent gain: a unit-amplitude cosine splits equally into +f and -f bins (0.5 * sum(w)),
    // so dividing by (w_sum * 0.5) calibrates a full-scale sine wave to 0.0 dBFS.
    window_coherent_gain_ = static_cast<float>(w_sum * 0.5);  // single-sided full-scale sine -> 1.0

    // Precompute half-circle complex twiddle factors W_N^k = exp(-j * 2*pi*k / N) for k in [0, N/2).
    twiddles_.resize(n_ / 2);
    for (size_t i = 0; i < n_ / 2; ++i) {
        const double angle = -kTwoPi * static_cast<double>(i) / static_cast<double>(n_);
        twiddles_[i] = std::complex<float>(static_cast<float>(std::cos(angle)),
                                           static_cast<float>(std::sin(angle)));
    }

    // Pre-allocate complex work buffer so compute_magnitude_db() is completely allocation-free.
    work_.resize(n_);
}

/// @brief Computes the Hann-windowed single-sided magnitude spectrum in dBFS for a real input block.
/// @param time_samples Pointer to @c n_ real-valued time-domain audio samples.
/// @param out_db Destination buffer of length @c n_/2 + 1 receiving magnitude values in dBFS clamped to [-120, +6] dB.
void RealFFT::compute_magnitude_db(const float* time_samples, float* out_db) {
    // Load real samples multiplied by the Hann window directly into bit-reversed positions.
    // Non-finite samples (NaN/Inf) are sanitized to 0.0f to prevent polluting the entire spectrum.
    for (size_t i = 0; i < n_; ++i) {
        const float s = std::isfinite(time_samples[i]) ? time_samples[i] : 0.0f;
        work_[bit_rev_[i]] = std::complex<float>(s * window_[i], 0.0f);
    }

    // Iterative in-place radix-2 Cooley-Tukey DIT butterfly stages (len = 2, 4, ..., N).
    for (size_t len = 2; len <= n_; len <<= 1) {
        const size_t half = len >> 1;
        // Stride into the N/2 twiddle table for the current sub-DFT length.
        const size_t step = n_ / len;
        for (size_t i = 0; i < n_; i += len) {
            for (size_t j = 0; j < half; ++j) {
                const auto u = work_[i + j];
                const auto v = work_[i + j + half] * twiddles_[j * step];
                work_[i + j] = u + v;
                work_[i + j + half] = u - v;
            }
        }
    }

    // Extract single-sided bins [0 .. N/2] (DC through Nyquist) and convert normalized magnitude to dBFS.
    const size_t bins = n_ / 2 + 1;
    const float inv_gain = 1.0f / std::max(window_coherent_gain_, 1e-9f);
    for (size_t k = 0; k < bins; ++k) {
        const float re = work_[k].real();
        const float im = work_[k].imag();
        float mag = std::sqrt(re * re + im * im) * inv_gain;
        // DC (k=0) and Nyquist (k=N/2) bins have no negative-frequency mirror, so halve them to match coherent gain.
        if (k == 0 || k == n_ / 2) {
            mag *= 0.5f;
        }
        // Floor magnitude at 1e-6 (-120 dB) before log10 and clamp final output to display range [-120, +6] dB.
        const float db = 20.0f * std::log10(std::max(mag, 1e-6f));
        out_db[k] = std::clamp(db, -120.0f, 6.0f);
    }
}

}  // namespace kilocw::dsp
