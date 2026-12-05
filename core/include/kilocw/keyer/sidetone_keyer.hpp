// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 John Durham (KD8UFZ)

#pragma once

#include <atomic>
#include <cstddef>
#include <string>

#include "kilocw/keyer/keyer_hal.hpp"

namespace kilocw::keyer {

// Built-in Audio Sidetone Keyer:
// Generates a phase-continuous sine wave with click-free raised-cosine
// rise/fall envelope (default 5 ms ramp) for zero-click CW monitoring.
class SidetoneKeyer final : public hal::KeyerDriver {
public:
    SidetoneKeyer() = default;

    const char* name() const noexcept override { return "Built-in Audio Sidetone"; }
    bool open(const std::string& target = "") override;
    void close() override;
    bool is_open() const noexcept override { return open_.load(std::memory_order_relaxed); }

    void set_key_down(bool down) override;
    void abort() override;

    void set_frequency_hz(float freq_hz);
    float frequency_hz() const noexcept { return freq_hz_.load(std::memory_order_relaxed); }

    void set_volume(float volume);  // 0.0 .. 1.0
    float volume() const noexcept { return volume_.load(std::memory_order_relaxed); }

    void set_ramp_ms(float ramp_ms);  // default 5.0 ms raised-cosine rise/fall
    float ramp_ms() const noexcept { return ramp_ms_.load(std::memory_order_relaxed); }

    // Render `count` mono float samples into `out` (overwriting buffer).
    void render(float* out, size_t count, int sample_rate);

private:
    std::atomic<bool> open_{true};
    std::atomic<bool> key_down_{false};
    std::atomic<float> freq_hz_{kDefaultSidetoneHz};
    std::atomic<float> volume_{0.28f};
    std::atomic<float> ramp_ms_{5.0f};

    double phase_ = 0.0;
    float ramp_pos_ = 0.0f;  // 0.0 (key-up) .. 1.0 (key-down), shaped via raised cosine
};

}  // namespace kilocw::keyer
