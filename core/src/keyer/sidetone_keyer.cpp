//---------------------------------------------
// @file: core/src/keyer/sidetone_keyer.cpp
// @author: John Durham (KD8UFZ)
// @date: 2026-12-06
// @description: Lock-free software CW sidetone sine oscillator with raised-cosine anti-click edge shaping.
// @license: SPDX-License-Identifier: GPL-3.0-or-later
//---------------------------------------------

#include "kilocw/keyer/sidetone_keyer.hpp"

#include <algorithm>
#include <cmath>

namespace kilocw::keyer {

namespace {
/// @brief Full-circle constant 2*pi for oscillator phase stepping.
constexpr double kTwoPi = 6.283185307179586476925286766559;
/// @brief Half-circle constant pi for raised-cosine envelope shaping.
constexpr double kPi = 3.1415926535897932384626433832795;
}  // namespace

/// @brief Marks the software sidetone keyer as open and ready to synthesize audio.
/// @param target Unused interface parameter (required by IKeyer base class).
/// @return Always returns true.
bool SidetoneKeyer::open(const std::string& /*target*/) {
    open_.store(true, std::memory_order_relaxed);
    return true;
}

/// @brief Releases key-down and closes the software sidetone keyer.
void SidetoneKeyer::close() {
    key_down_.store(false, std::memory_order_relaxed);
    open_.store(false, std::memory_order_relaxed);
}

/// @brief Atomically sets the desired sidetone key-down state for the audio render thread.
/// @param down True to ramp sidetone carrier up; false to ramp down smoothly.
void SidetoneKeyer::set_key_down(bool down) {
    key_down_.store(down, std::memory_order_relaxed);
}

/// @brief Immediately commands key-up so the sidetone ramps smoothly to silence on TX abort.
void SidetoneKeyer::abort() {
    key_down_.store(false, std::memory_order_relaxed);
}

/// @brief Sets the sidetone oscillator pitch in Hz.
/// @param freq_hz Desired audio tone frequency in Hz (clamped to `[200, 1500]` Hz).
void SidetoneKeyer::set_frequency_hz(float freq_hz) {
    freq_hz_.store(std::clamp(freq_hz, 200.0f, 1500.0f), std::memory_order_relaxed);
}

/// @brief Sets the linear output amplitude gain of the sidetone oscillator.
/// @param volume Linear gain clamped to `[0.0, 1.0]`.
void SidetoneKeyer::set_volume(float volume) {
    volume_.store(std::clamp(volume, 0.0f, 1.0f), std::memory_order_relaxed);
}

/// @brief Sets the rise/fall edge ramp duration used for click-free raised-cosine keying.
/// @param ramp_ms Edge ramp duration in milliseconds (clamped to `[2.0, 15.0]` ms).
void SidetoneKeyer::set_ramp_ms(float ramp_ms) {
    ramp_ms_.store(std::clamp(ramp_ms, 2.0f, 15.0f), std::memory_order_relaxed);
}

/// @brief Renders @p count mono PCM samples of raised-cosine-shaped CW sidetone into @p out.
/// @param out Destination audio sample buffer of length @p count.
/// @param count Number of samples to synthesize.
/// @param sample_rate Audio output sample rate in Hz (clamped to >= 8000 Hz).
void SidetoneKeyer::render(float* out, size_t count, int sample_rate) {
    if (out == nullptr || count == 0) {
        return;
    }
    // Load lock-free control flags set by UI/TX threads.
    const bool is_open = open_.load(std::memory_order_relaxed);
    const bool down = is_open && key_down_.load(std::memory_order_relaxed);

    // Fast path: when key is up and envelope has already decayed to zero, fill silence without trig calls.
    if (!down && ramp_pos_ <= 0.0f) {
        std::fill(out, out + count, 0.0f);
        return;
    }

    // Snapshot atomic oscillator parameters once per render block for sample-accurate continuity.
    const double sr = static_cast<double>(std::max(sample_rate, 8000));
    const double freq = static_cast<double>(freq_hz_.load(std::memory_order_relaxed));
    const float vol = volume_.load(std::memory_order_relaxed);
    const float ramp_sec = ramp_ms_.load(std::memory_order_relaxed) * 0.001f;
    const float ramp_step = 1.0f / std::max(1.0f, static_cast<float>(sr) * ramp_sec);
    const double phase_inc = kTwoPi * freq / sr;

    for (size_t i = 0; i < count; ++i) {
        // Slew linear ramp parameter ramp_pos_ in [0, 1] toward key-down (1) or key-up (0).
        if (down) {
            ramp_pos_ = std::min(1.0f, ramp_pos_ + ramp_step);
        } else {
            ramp_pos_ = std::max(0.0f, ramp_pos_ - ramp_step);
        }

        // Output exact zero once the falling ramp reaches 0.0f.
        if (ramp_pos_ <= 0.0f) {
            out[i] = 0.0f;
            continue;
        }

        // Raised-cosine envelope: 0.5 * (1 - cos(pi * ramp_pos_)) has zero-derivative endpoints,
        // eliminating wideband key-click harmonics on both leading and trailing edges.
        const float env = 0.5f * (1.0f - static_cast<float>(std::cos(kPi * static_cast<double>(ramp_pos_))));
        out[i] = vol * env * static_cast<float>(std::sin(phase_));

        // Advance oscillator phase and wrap modulo 2*pi to avoid long-term double precision drift.
        phase_ += phase_inc;
        if (phase_ >= kTwoPi) {
            phase_ -= kTwoPi;
        }
    }
}

}  // namespace kilocw::keyer
