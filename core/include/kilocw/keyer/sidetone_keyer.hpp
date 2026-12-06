//---------------------------------------------
// @file: core/include/kilocw/keyer/sidetone_keyer.hpp
// @author: John Durham (KD8UFZ)
// @date: 2026-12-06
// @description: Built-in phase-continuous CW audio sidetone synthesizer with click-free raised-cosine rise/fall envelope shaping.
// @license: SPDX-License-Identifier: GPL-3.0-or-later
//---------------------------------------------

#pragma once

#include <atomic>
#include <cstddef>
#include <string>

#include "kilocw/keyer/keyer_hal.hpp"

namespace kilocw::keyer {

/// @brief Built-in audio sidetone CW keyer driver.
/// @details Generates a phase-continuous sine wave shaped by a click-free raised-cosine
/// rise/fall envelope (default 5.0 ms ramp) for zero-click local CW monitoring on the
/// audio output thread. All parameter setters are lock-free atomics safe to call from the UI thread.
class SidetoneKeyer final : public hal::KeyerDriver {
public:
    /// @brief Constructs an open sidetone keyer initialized to `kDefaultSidetoneHz` and 5 ms edge shaping.
    SidetoneKeyer() = default;

    /// @brief Returns the human-readable driver name.
    /// @return Static string `"Built-in Audio Sidetone"`.
    const char* name() const noexcept override { return "Built-in Audio Sidetone"; }

    /// @brief Enables sidetone audio rendering.
    /// @param target Ignored target identifier (present for `KeyerDriver` interface conformance).
    /// @return Always returns `true`.
    bool open(const std::string& target = "") override;

    /// @brief Disables sidetone rendering and immediately forces key-up.
    void close() override;

    /// @brief Returns whether the sidetone generator is currently enabled.
    /// @return `true` if open; `false` otherwise.
    bool is_open() const noexcept override { return open_.load(std::memory_order_relaxed); }

    /// @brief Sets the desired straight-key state driving the raised-cosine sidetone envelope.
    /// @param down `true` to ramp envelope toward key-down, `false` to ramp down to silence.
    void set_key_down(bool down) override;

    /// @brief Immediately releases key-down to silence the sidetone cleanly.
    void abort() override;

    /// @brief Sets the sidetone oscillator pitch in Hertz.
    /// @param freq_hz Desired tone frequency in Hz (clamped to valid audio passband bounds).
    void set_frequency_hz(float freq_hz);

    /// @brief Returns the active sidetone pitch in Hertz.
    /// @return Sidetone frequency in Hz.
    float frequency_hz() const noexcept { return freq_hz_.load(std::memory_order_relaxed); }

    /// @brief Sets the sidetone output gain in `[0.0, 1.0]`.
    /// @param volume Linear output volume scaling factor.
    void set_volume(float volume);  // 0.0 .. 1.0

    /// @brief Returns the current sidetone output gain in `[0.0, 1.0]`.
    /// @return Linear volume scaling factor.
    float volume() const noexcept { return volume_.load(std::memory_order_relaxed); }

    /// @brief Sets the raised-cosine rise/fall edge ramp duration in milliseconds.
    /// @param ramp_ms Edge shaping duration in ms (default 5.0 ms for zero key-clicks).
    void set_ramp_ms(float ramp_ms);  // default 5.0 ms raised-cosine rise/fall

    /// @brief Returns the configured raised-cosine ramp duration in milliseconds.
    /// @return Ramp duration in ms.
    float ramp_ms() const noexcept { return ramp_ms_.load(std::memory_order_relaxed); }

    /// @brief Renders `count` mono float sidetone samples into `out`, overwriting existing buffer contents.
    /// @param out Destination mono float audio buffer.
    /// @param count Number of samples to synthesize.
    /// @param sample_rate Active audio playback sample rate in Hertz.
    void render(float* out, size_t count, int sample_rate);

private:
    /// @brief Atomic enable state of the built-in sidetone driver.
    std::atomic<bool> open_{true};
    /// @brief Atomic target straight-key state (`true` = key-down).
    std::atomic<bool> key_down_{false};
    /// @brief Atomic sidetone oscillator frequency in Hertz.
    std::atomic<float> freq_hz_{kDefaultSidetoneHz};
    /// @brief Atomic linear output amplitude scaling in `[0.0, 1.0]`.
    std::atomic<float> volume_{0.28f};
    /// @brief Atomic raised-cosine edge ramp time in milliseconds.
    std::atomic<float> ramp_ms_{5.0f};

    /// @brief Phase-continuous oscillator accumulator in radians (owned by audio render thread).
    double phase_ = 0.0;
    /// @brief Current linear ramp progress in `[0.0, 1.0]` mapped through `0.5 * (1 - cos(pi * ramp_pos_))`.
    float ramp_pos_ = 0.0f;  // 0.0 (key-up) .. 1.0 (key-down), shaped via raised cosine
};

}  // namespace kilocw::keyer
