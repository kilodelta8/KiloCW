// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 John Durham (KD8UFZ)

#include "kilocw/dsp/goertzel.hpp"

#include <algorithm>
#include <cmath>

namespace kilocw::dsp {

namespace {
constexpr double kTwoPi = 6.283185307179586476925286766559;
}

GoertzelDetector::GoertzelDetector(float sample_rate, float target_hz, size_t block_size) {
    configure(sample_rate, target_hz, block_size);
}

void GoertzelDetector::configure(float sample_rate, float target_hz, size_t block_size) {
    sample_rate_ = std::max(sample_rate, 1000.0f);
    target_hz_ = std::clamp(target_hz, 50.0f, sample_rate_ * 0.45f);
    block_size_ = std::max<size_t>(block_size, 16);

    const double omega = kTwoPi * static_cast<double>(target_hz_) / static_cast<double>(sample_rate_);
    coeff_ = static_cast<float>(2.0 * std::cos(omega));

    window_.resize(block_size_);
    double w_sum = 0.0;
    for (size_t i = 0; i < block_size_; ++i) {
        const double w = 0.5 * (1.0 - std::cos(kTwoPi * static_cast<double>(i) / static_cast<double>(block_size_)));
        window_[i] = static_cast<float>(w);
        w_sum += w;
    }
    // Single-sided amplitude normalization: for A*sin(wt), |X| ≈ A * (w_sum / 2).
    window_sum_ = static_cast<float>(std::max(w_sum * 0.5, 1e-6));

    reset();
}

void GoertzelDetector::reset() noexcept {
    count_ = 0;
    s1_ = 0.0f;
    s2_ = 0.0f;
}

bool GoertzelDetector::process_sample(float sample, float& out_magnitude) noexcept {
    if (!std::isfinite(sample)) {
        sample = 0.0f;
    }
    const float x = sample * window_[count_];
    const float s0 = x + coeff_ * s1_ - s2_;
    if (!std::isfinite(s0)) {
        reset();
        out_magnitude = 0.0f;
        return false;
    }
    s2_ = s1_;
    s1_ = s0;
    ++count_;

    if (count_ >= block_size_) {
        const float power = s1_ * s1_ + s2_ * s2_ - coeff_ * s1_ * s2_;
        out_magnitude = std::isfinite(power)
                            ? (std::sqrt(std::max(power, 0.0f)) / window_sum_)
                            : 0.0f;
        count_ = 0;
        s1_ = 0.0f;
        s2_ = 0.0f;
        return true;
    }
    return false;
}

}  // namespace kilocw::dsp
