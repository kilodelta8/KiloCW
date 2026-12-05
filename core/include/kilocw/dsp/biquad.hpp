// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 John Durham (KD8UFZ)

#pragma once

namespace kilocw::dsp {

// Direct Form II Transposed biquad filter (lowpass / bandpass).
class Biquad {
public:
    Biquad() = default;

    void configure_lowpass(float sample_rate, float cutoff_hz, float q = 0.70710678f);
    void configure_bandpass(float sample_rate, float center_hz, float q);
    void reset() noexcept;

    inline float process(float x) noexcept {
        const float y = b0_ * x + z1_;
        z1_ = b1_ * x - a1_ * y + z2_;
        z2_ = b2_ * x - a2_ * y;
        return y;
    }

private:
    float b0_ = 1.0f, b1_ = 0.0f, b2_ = 0.0f;
    float a1_ = 0.0f, a2_ = 0.0f;
    float z1_ = 0.0f, z2_ = 0.0f;
};

}  // namespace kilocw::dsp
