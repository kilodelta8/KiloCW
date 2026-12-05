// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 John Durham (KD8UFZ)

#pragma once

#include <complex>
#include <cstddef>
#include <vector>

namespace kilocw::dsp {

// Zero-dependency Radix-2 Cooley-Tukey FFT with precomputed Hann window.
class RealFFT {
public:
    explicit RealFFT(size_t fft_size);

    size_t size() const noexcept { return n_; }
    size_t num_bins() const noexcept { return n_ / 2 + 1; }

    // Computes single-sided magnitude spectrum in dBFS (length = n_/2 + 1).
    void compute_magnitude_db(const float* time_samples, float* out_db);

private:
    size_t n_;
    size_t log2_n_;
    std::vector<size_t> bit_rev_;
    std::vector<float> window_;
    float window_coherent_gain_;
    std::vector<std::complex<float>> twiddles_;
    std::vector<std::complex<float>> work_;
};

}  // namespace kilocw::dsp
