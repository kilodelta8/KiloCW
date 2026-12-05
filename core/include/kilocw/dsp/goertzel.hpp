// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 John Durham (KD8UFZ)

#pragma once

#include <cstddef>
#include <vector>

namespace kilocw::dsp {

// Hann-windowed Goertzel tone detector for a single target frequency.
class GoertzelDetector {
public:
    GoertzelDetector(float sample_rate, float target_hz, size_t block_size);

    void configure(float sample_rate, float target_hz, size_t block_size);
    void reset() noexcept;

    // Feed one sample. Returns true when a full block completes and writes
    // the normalized tone magnitude (linear amplitude of a sine at target_hz)
    // to out_magnitude.
    bool process_sample(float sample, float& out_magnitude) noexcept;

    size_t block_size() const noexcept { return block_size_; }
    float target_hz() const noexcept { return target_hz_; }
    float frame_duration_ms() const noexcept {
        return (sample_rate_ > 0.0f) ? (1000.0f * static_cast<float>(block_size_) / sample_rate_) : 4.0f;
    }

private:
    float sample_rate_ = 48000.0f;
    float target_hz_ = 700.0f;
    size_t block_size_ = 192;
    float coeff_ = 0.0f;
    float window_sum_ = 1.0f;
    std::vector<float> window_;

    size_t count_ = 0;
    float s1_ = 0.0f;
    float s2_ = 0.0f;
};

}  // namespace kilocw::dsp
