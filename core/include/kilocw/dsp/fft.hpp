//---------------------------------------------
// @file: core/include/kilocw/dsp/fft.hpp
// @author: John Durham (KD8UFZ)
// @date: 2026-12-06
// @description: Zero-dependency Radix-2 Cooley-Tukey FFT with precomputed Hann window and dBFS magnitude spectrum output.
// @license: SPDX-License-Identifier: GPL-3.0-or-later
//---------------------------------------------

#pragma once

#include <complex>
#include <cstddef>
#include <vector>

namespace kilocw::dsp {

/// @brief Zero-dependency Radix-2 Cooley-Tukey FFT with precomputed Hann window.
/// @details Precomputes bit-reversal indices, Hann window weights, coherent gain normalization,
/// and radix-2 twiddle factors at construction time so real-time waterfall spectral transforms
/// execute with zero dynamic heap allocations.
class RealFFT {
public:
    /// @brief Constructs an FFT plan and scratch workspace for a power-of-two transform size.
    /// @param fft_size Number of real time-domain input samples per transform (must be a power of two).
    explicit RealFFT(size_t fft_size);

    /// @brief Returns the configured transform length in samples (`N`).
    /// @return FFT size `n_`.
    size_t size() const noexcept { return n_; }

    /// @brief Returns the number of unique single-sided frequency bins (`N / 2 + 1`).
    /// @return Bin count covering DC through Nyquist inclusive.
    size_t num_bins() const noexcept { return n_ / 2 + 1; }

    /// @brief Computes the single-sided magnitude spectrum in dBFS for a real-valued input frame.
    /// @details Applies the precomputed Hann window, performs in-place bit-reversed radix-2
    /// butterfly stages in `work_`, normalizes by `window_coherent_gain_`, and converts each
    /// bin magnitude to decibels full scale (dBFS).
    /// @param time_samples Input buffer of `size()` real-valued audio samples.
    /// @param out_db Output buffer of length `num_bins()` receiving magnitude values in dBFS.
    void compute_magnitude_db(const float* time_samples, float* out_db);

private:
    /// @brief Transform length `N` (power of two).
    size_t n_;
    /// @brief Base-2 logarithm of `n_` (number of butterfly stages).
    size_t log2_n_;
    /// @brief Precomputed bit-reversal permutation lookup table of length `n_`.
    std::vector<size_t> bit_rev_;
    /// @brief Precomputed Hann window coefficients of length `n_`.
    std::vector<float> window_;
    /// @brief Coherent gain scaling factor of the Hann window for accurate dBFS amplitude calibration.
    float window_coherent_gain_;
    /// @brief Precomputed complex twiddle factors `exp(-j * 2 * pi * k / N)`.
    std::vector<std::complex<float>> twiddles_;
    /// @brief Reusable complex scratch buffer of length `n_` used during FFT execution.
    std::vector<std::complex<float>> work_;
};

}  // namespace kilocw::dsp
