// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 John Durham (KD8UFZ)

#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "kilocw/dsp/biquad.hpp"

namespace kilocw::dsp {

// Built-in loopback / CW test signal generator.
// Synthesizes a clean raised-cosine keyed 700 Hz CW transmission (e.g.,
// "CQ CQ DE KD8UFZ K") mixed with realistic band-limited HF noise and optional
// gentle QSB / static crashes so the full DSP pipeline can be verified offline.
class TestSignalGenerator {
public:
    explicit TestSignalGenerator(int sample_rate = 48000);

    void configure(int sample_rate,
                   float freq_hz = 700.0f,
                   float wpm = 20.0f,
                   const std::string& message = "CQ CQ DE KD8UFZ KD8UFZ K   ",
                   float signal_amp = 0.35f,
                   float noise_amp = 0.035f,
                   bool enable_qsb = true,
                   bool enable_static_crashes = true);

    void reset();

    // Generate `count` mono float samples into `out`.
    void generate(float* out, size_t count);

    float frequency_hz() const noexcept { return freq_hz_; }
    float wpm() const noexcept { return wpm_; }

private:
    struct Element {
        bool key_down;
        size_t samples;
    };

    void rebuild_schedule();
    float next_white_noise() noexcept;

    int sample_rate_ = 48000;
    float freq_hz_ = 700.0f;
    float wpm_ = 20.0f;
    std::string message_;
    float signal_amp_ = 0.35f;
    float noise_amp_ = 0.035f;
    bool enable_qsb_ = true;
    bool enable_static_crashes_ = true;

    std::vector<Element> schedule_;
    size_t elem_index_ = 0;
    size_t elem_sample_ = 0;

    // Raised-cosine envelope ramp (~5 ms)
    size_t ramp_samples_ = 240;
    float envelope_ = 0.0f;
    double phase_ = 0.0;
    double qsb_phase_ = 0.0;

    // Deterministic xorshift32 PRNG + band-limiting filter for realistic HF noise
    uint32_t rng_state_ = 0x13579BDFu;
    Biquad noise_bp_;
    size_t static_countdown_ = 48000;
    size_t static_remaining_ = 0;
};

}  // namespace kilocw::dsp
