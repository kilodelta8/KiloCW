//---------------------------------------------
// @file: core/include/kilocw/dsp/goertzel.hpp
// @author: John Durham (KD8UFZ)
// @date: 2026-12-06
// @description: Hann-windowed single-frequency Goertzel tone detector for narrowband CW envelope extraction.
// @license: SPDX-License-Identifier: GPL-3.0-or-later
//---------------------------------------------

#pragma once

#include <cstddef>
#include <vector>

namespace kilocw::dsp {

/// @brief Hann-windowed Goertzel tone detector for a single target frequency.
/// @details Evaluates a single DFT frequency bin using a second-order Goertzel resonator
/// combined with a Hann analysis window to suppress sidelobe leakage from adjacent CW signals.
class GoertzelDetector {
public:
    /// @brief Constructs and configures a Goertzel detector for a target CW tone frequency.
    /// @param sample_rate Input audio sample rate in Hertz.
    /// @param target_hz Target CW pitch frequency in Hertz.
    /// @param block_size Number of samples accumulated per envelope detection frame.
    GoertzelDetector(float sample_rate, float target_hz, size_t block_size);

    /// @brief Reconfigures sample rate, target tone frequency, and block size, recomputing window and resonator coefficient.
    /// @param sample_rate Input audio sample rate in Hertz.
    /// @param target_hz Target CW pitch frequency in Hertz.
    /// @param block_size Number of samples accumulated per envelope detection frame.
    void configure(float sample_rate, float target_hz, size_t block_size);

    /// @brief Resets the sample counter and resonator state registers (`s1_`, `s2_`) to zero.
    void reset() noexcept;

    /// @brief Feeds one audio sample into the Goertzel resonator.
    /// @param sample Input mono float sample.
    /// @param[out] out_magnitude Receives the normalized linear sine-wave amplitude at `target_hz` when a block completes.
    /// @return `true` when a full block of `block_size_` samples completes and `out_magnitude` has been updated; `false` otherwise.
    bool process_sample(float sample, float& out_magnitude) noexcept;

    /// @brief Returns the configured detection block size in samples.
    /// @return Number of samples per Goertzel frame.
    size_t block_size() const noexcept { return block_size_; }

    /// @brief Returns the currently tuned target frequency in Hertz.
    /// @return Target CW pitch frequency in Hertz.
    float target_hz() const noexcept { return target_hz_; }

    /// @brief Returns the duration of one Goertzel detection frame in milliseconds.
    /// @return Frame duration computed as `1000 * block_size_ / sample_rate_`, or `4.0f` if sample rate is non-positive.
    float frame_duration_ms() const noexcept {
        // Compute frame length in milliseconds, falling back to 4.0 ms if sample rate is invalid.
        return (sample_rate_ > 0.0f) ? (1000.0f * static_cast<float>(block_size_) / sample_rate_) : 4.0f;
    }

private:
    /// @brief Configured audio sample rate in Hertz.
    float sample_rate_ = 48000.0f;
    /// @brief Tuned CW detection frequency in Hertz.
    float target_hz_ = 700.0f;
    /// @brief Number of samples per Goertzel integration block (192 samples = 4 ms at 48 kHz).
    size_t block_size_ = 192;
    /// @brief Precomputed Goertzel feedback coefficient `2 * cos(2 * pi * target_hz / sample_rate)`.
    float coeff_ = 0.0f;
    /// @brief Sum of Hann window weights used to normalize output magnitude to linear sine amplitude.
    float window_sum_ = 1.0f;
    /// @brief Precomputed Hann window coefficients of length `block_size_`.
    std::vector<float> window_;

    /// @brief Number of samples accumulated in the current block (`0 .. block_size_ - 1`).
    size_t count_ = 0;
    /// @brief Previous Goertzel resonator state `s[n-1]`.
    float s1_ = 0.0f;
    /// @brief Two-steps-ago Goertzel resonator state `s[n-2]`.
    float s2_ = 0.0f;
};

}  // namespace kilocw::dsp
