// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 John Durham (KD8UFZ)

#include "kilocw/keyer/sidetone_keyer.hpp"

#include <algorithm>
#include <cmath>

namespace kilocw::keyer {

namespace {
constexpr double kTwoPi = 6.283185307179586476925286766559;
constexpr double kPi = 3.1415926535897932384626433832795;
}  // namespace

bool SidetoneKeyer::open(const std::string& /*target*/) {
    open_.store(true, std::memory_order_relaxed);
    return true;
}

void SidetoneKeyer::close() {
    key_down_.store(false, std::memory_order_relaxed);
    open_.store(false, std::memory_order_relaxed);
}

void SidetoneKeyer::set_key_down(bool down) {
    key_down_.store(down, std::memory_order_relaxed);
}

void SidetoneKeyer::abort() {
    key_down_.store(false, std::memory_order_relaxed);
}

void SidetoneKeyer::set_frequency_hz(float freq_hz) {
    freq_hz_.store(std::clamp(freq_hz, 250.0f, 1500.0f), std::memory_order_relaxed);
}

void SidetoneKeyer::set_volume(float volume) {
    volume_.store(std::clamp(volume, 0.0f, 1.0f), std::memory_order_relaxed);
}

void SidetoneKeyer::set_ramp_ms(float ramp_ms) {
    ramp_ms_.store(std::clamp(ramp_ms, 2.0f, 15.0f), std::memory_order_relaxed);
}

void SidetoneKeyer::render(float* out, size_t count, int sample_rate) {
    if (out == nullptr || count == 0) {
        return;
    }
    const bool is_open = open_.load(std::memory_order_relaxed);
    const bool down = is_open && key_down_.load(std::memory_order_relaxed);

    if (!down && ramp_pos_ <= 0.0f) {
        std::fill(out, out + count, 0.0f);
        return;
    }

    const double sr = static_cast<double>(std::max(sample_rate, 8000));
    const double freq = static_cast<double>(freq_hz_.load(std::memory_order_relaxed));
    const float vol = volume_.load(std::memory_order_relaxed);
    const float ramp_sec = ramp_ms_.load(std::memory_order_relaxed) * 0.001f;
    const float ramp_step = 1.0f / std::max(1.0f, static_cast<float>(sr) * ramp_sec);
    const double phase_inc = kTwoPi * freq / sr;

    for (size_t i = 0; i < count; ++i) {
        if (down) {
            ramp_pos_ = std::min(1.0f, ramp_pos_ + ramp_step);
        } else {
            ramp_pos_ = std::max(0.0f, ramp_pos_ - ramp_step);
        }

        if (ramp_pos_ <= 0.0f) {
            out[i] = 0.0f;
            continue;
        }

        // Raised-cosine envelope: zero-derivative endpoints eliminate key clicks
        const float env = 0.5f * (1.0f - static_cast<float>(std::cos(kPi * static_cast<double>(ramp_pos_))));
        out[i] = vol * env * static_cast<float>(std::sin(phase_));

        phase_ += phase_inc;
        if (phase_ >= kTwoPi) {
            phase_ -= kTwoPi;
        }
    }
}

}  // namespace kilocw::keyer
