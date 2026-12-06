// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 John Durham (KD8UFZ)

#include "kilocw/dsp/fft.hpp"

#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace kilocw::dsp {

namespace {
constexpr double kTwoPi = 6.283185307179586476925286766559;
}

RealFFT::RealFFT(size_t fft_size) : n_(fft_size), log2_n_(0) {
    if (n_ < 2 || (n_ & (n_ - 1)) != 0) {
        throw std::invalid_argument("FFT size must be a power of 2 >= 2");
    }
    for (size_t tmp = n_; tmp > 1; tmp >>= 1) {
        ++log2_n_;
    }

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

    window_.resize(n_);
    double w_sum = 0.0;
    for (size_t i = 0; i < n_; ++i) {
        const double w = 0.5 * (1.0 - std::cos(kTwoPi * static_cast<double>(i) / static_cast<double>(n_)));
        window_[i] = static_cast<float>(w);
        w_sum += w;
    }
    window_coherent_gain_ = static_cast<float>(w_sum * 0.5);  // single-sided full-scale sine -> 1.0

    twiddles_.resize(n_ / 2);
    for (size_t i = 0; i < n_ / 2; ++i) {
        const double angle = -kTwoPi * static_cast<double>(i) / static_cast<double>(n_);
        twiddles_[i] = std::complex<float>(static_cast<float>(std::cos(angle)),
                                           static_cast<float>(std::sin(angle)));
    }

    work_.resize(n_);
}

void RealFFT::compute_magnitude_db(const float* time_samples, float* out_db) {
    for (size_t i = 0; i < n_; ++i) {
        const float s = std::isfinite(time_samples[i]) ? time_samples[i] : 0.0f;
        work_[bit_rev_[i]] = std::complex<float>(s * window_[i], 0.0f);
    }

    for (size_t len = 2; len <= n_; len <<= 1) {
        const size_t half = len >> 1;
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

    const size_t bins = n_ / 2 + 1;
    const float inv_gain = 1.0f / std::max(window_coherent_gain_, 1e-9f);
    for (size_t k = 0; k < bins; ++k) {
        const float re = work_[k].real();
        const float im = work_[k].imag();
        float mag = std::sqrt(re * re + im * im) * inv_gain;
        if (k == 0 || k == n_ / 2) {
            mag *= 0.5f;
        }
        const float db = 20.0f * std::log10(std::max(mag, 1e-6f));
        out_db[k] = std::clamp(db, -120.0f, 6.0f);
    }
}

}  // namespace kilocw::dsp
