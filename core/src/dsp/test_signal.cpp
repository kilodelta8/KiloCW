// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 John Durham (KD8UFZ)

#include "kilocw/dsp/test_signal.hpp"

#include <algorithm>
#include <cmath>

#include "kilocw/dsp/morse_table.hpp"

namespace kilocw::dsp {

namespace {
constexpr double kTwoPi = 6.283185307179586476925286766559;
constexpr double kPi = 3.1415926535897932384626433832795;
}  // namespace

TestSignalGenerator::TestSignalGenerator(int sample_rate) {
    configure(sample_rate);
}

void TestSignalGenerator::configure(int sample_rate,
                                    float freq_hz,
                                    float wpm,
                                    const std::string& message,
                                    float signal_amp,
                                    float noise_amp,
                                    bool enable_qsb,
                                    bool enable_static_crashes) {
    sample_rate_ = std::max(sample_rate, 8000);
    freq_hz_ = std::clamp(freq_hz, 200.0f, 2000.0f);
    wpm_ = std::clamp(wpm, 5.0f, 45.0f);
    message_ = message.empty() ? "CQ CQ DE KD8UFZ KD8UFZ K   " : message;
    signal_amp_ = std::clamp(signal_amp, 0.0f, 0.95f);
    noise_amp_ = std::clamp(noise_amp, 0.0f, 0.5f);
    enable_qsb_ = enable_qsb;
    enable_static_crashes_ = enable_static_crashes;

    ramp_samples_ = static_cast<size_t>(std::max(1.0, 0.005 * static_cast<double>(sample_rate_)));
    noise_bp_.configure_bandpass(static_cast<float>(sample_rate_), 750.0f, 1.1f);
    rebuild_schedule();
    reset();
}

void TestSignalGenerator::reset() {
    elem_index_ = 0;
    elem_sample_ = 0;
    envelope_ = 0.0f;
    phase_ = 0.0;
    qsb_phase_ = 0.0;
    rng_state_ = 0x13579BDFu;
    noise_bp_.reset();
    static_countdown_ = static_cast<size_t>(sample_rate_) * 2;
    static_remaining_ = 0;
}

void TestSignalGenerator::rebuild_schedule() {
    schedule_.clear();
    const double dit_sec = 1.2 / static_cast<double>(wpm_);
    const size_t dit_samples = static_cast<size_t>(std::llround(dit_sec * static_cast<double>(sample_rate_)));

    // Brief lead-in noise so adaptive noise floor establishes cleanly
    schedule_.push_back({false, dit_samples * 5});

    bool prev_was_char = false;
    for (size_t i = 0; i < message_.size(); ++i) {
        const char ch = message_[i];
        if (ch == ' ') {
            if (prev_was_char) {
                // Already emitted 3-dit inter-char gap; add 4 more dits = 7-dit word gap
                schedule_.push_back({false, dit_samples * 4});
                prev_was_char = false;
            } else {
                schedule_.push_back({false, dit_samples * 4});
            }
            continue;
        }

        const std::string_view code = MorseTable::encode(ch);
        if (code.empty()) {
            continue;
        }

        for (size_t s = 0; s < code.size(); ++s) {
            const size_t mark_len = (code[s] == '-') ? (dit_samples * 3) : dit_samples;
            schedule_.push_back({true, mark_len});
            if (s + 1 < code.size()) {
                schedule_.push_back({false, dit_samples});  // intra-char gap
            }
        }
        schedule_.push_back({false, dit_samples * 3});  // inter-char gap
        prev_was_char = true;
    }

    // Breathing pause before repeating
    schedule_.push_back({false, dit_samples * 8});
}

float TestSignalGenerator::next_white_noise() noexcept {
    // xorshift32 -> uniform [-1, 1]
    uint32_t x = rng_state_;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    rng_state_ = x;
    return (static_cast<float>(x) / 2147483648.0f) - 1.0f;
}

void TestSignalGenerator::generate(float* out, size_t count) {
    if (schedule_.empty()) {
        std::fill(out, out + count, 0.0f);
        return;
    }

    const double phase_inc = kTwoPi * static_cast<double>(freq_hz_) / static_cast<double>(sample_rate_);
    const double qsb_inc = kTwoPi * 0.14 / static_cast<double>(sample_rate_);  // gentle 7-second QSB cycle
    const float ramp_step = 1.0f / static_cast<float>(std::max<size_t>(ramp_samples_, 1));

    for (size_t i = 0; i < count; ++i) {
        const Element& elem = schedule_[elem_index_];
        if (elem.key_down) {
            envelope_ = std::min(1.0f, envelope_ + ramp_step);
        } else {
            envelope_ = std::max(0.0f, envelope_ - ramp_step);
        }

        ++elem_sample_;
        if (elem_sample_ >= elem.samples) {
            elem_sample_ = 0;
            elem_index_ = (elem_index_ + 1) % schedule_.size();
        }

        // Raised-cosine shaping for click-free sidebands
        const float shaped = 0.5f * (1.0f - static_cast<float>(std::cos(kPi * static_cast<double>(envelope_))));

        float qsb = 1.0f;
        if (enable_qsb_) {
            qsb = 0.85f + 0.15f * static_cast<float>(std::sin(qsb_phase_));
            qsb_phase_ += qsb_inc;
            if (qsb_phase_ >= kTwoPi) {
                qsb_phase_ -= kTwoPi;
            }
        }

        const float tone = signal_amp_ * qsb * shaped * static_cast<float>(std::sin(phase_));
        phase_ += phase_inc;
        if (phase_ >= kTwoPi) {
            phase_ -= kTwoPi;
        }

        // Realistic HF passband noise (band-limited + slight broadband hiss)
        const float wn = next_white_noise();
        float noise = noise_amp_ * (0.75f * noise_bp_.process(wn) + 0.25f * wn);

        // Occasional brief static crackle (< 5 ms) to validate noise-floor squelch
        if (enable_static_crashes_) {
            if (static_remaining_ > 0) {
                noise += next_white_noise() * (noise_amp_ * 3.5f);
                --static_remaining_;
            } else if (static_countdown_ == 0) {
                static_remaining_ = static_cast<size_t>(sample_rate_ / 350);  // ~2.8 ms static crash
                static_countdown_ = static_cast<size_t>(sample_rate_) * 3 +
                                    (rng_state_ % static_cast<uint32_t>(sample_rate_ * 2));
            } else {
                --static_countdown_;
            }
        }

        out[i] = std::clamp(tone + noise, -0.99f, 0.99f);
    }
}

}  // namespace kilocw::dsp
