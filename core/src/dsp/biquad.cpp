// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 John Durham (KD8UFZ)

#include "kilocw/dsp/biquad.hpp"

#include <algorithm>
#include <cmath>

namespace kilocw::dsp {

namespace {
constexpr double kTwoPi = 6.283185307179586476925286766559;
}

void Biquad::configure_lowpass(float sample_rate, float cutoff_hz, float q) {
    const double sr = std::max(static_cast<double>(sample_rate), 1000.0);
    const double fc = std::clamp(static_cast<double>(cutoff_hz), 10.0, sr * 0.45);
    const double q_safe = std::max(static_cast<double>(q), 0.1);

    const double w0 = kTwoPi * fc / sr;
    const double cos_w0 = std::cos(w0);
    const double sin_w0 = std::sin(w0);
    const double alpha = sin_w0 / (2.0 * q_safe);

    const double a0 = 1.0 + alpha;
    const double inv_a0 = 1.0 / a0;

    b0_ = static_cast<float>(((1.0 - cos_w0) * 0.5) * inv_a0);
    b1_ = static_cast<float>((1.0 - cos_w0) * inv_a0);
    b2_ = b0_;
    a1_ = static_cast<float>((-2.0 * cos_w0) * inv_a0);
    a2_ = static_cast<float>((1.0 - alpha) * inv_a0);
}

void Biquad::configure_bandpass(float sample_rate, float center_hz, float q) {
    const double sr = std::max(static_cast<double>(sample_rate), 1000.0);
    const double fc = std::clamp(static_cast<double>(center_hz), 50.0, sr * 0.45);
    const double q_safe = std::max(static_cast<double>(q), 0.5);

    const double w0 = kTwoPi * fc / sr;
    const double cos_w0 = std::cos(w0);
    const double sin_w0 = std::sin(w0);
    const double alpha = sin_w0 / (2.0 * q_safe);

    // Constant 0 dB peak gain bandpass filter
    const double a0 = 1.0 + alpha;
    const double inv_a0 = 1.0 / a0;

    b0_ = static_cast<float>(alpha * inv_a0);
    b1_ = 0.0f;
    b2_ = static_cast<float>(-alpha * inv_a0);
    a1_ = static_cast<float>((-2.0 * cos_w0) * inv_a0);
    a2_ = static_cast<float>((1.0 - alpha) * inv_a0);
}

void Biquad::reset() noexcept {
    z1_ = 0.0f;
    z2_ = 0.0f;
}

}  // namespace kilocw::dsp
