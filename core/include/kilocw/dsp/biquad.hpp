//---------------------------------------------
// @file: core/include/kilocw/dsp/biquad.hpp
// @author: John Durham (KD8UFZ)
// @date: 2026-12-06
// @description: Direct Form II Transposed second-order IIR biquad filter supporting lowpass and bandpass modes with NaN/Inf self-healing.
// @license: SPDX-License-Identifier: GPL-3.0-or-later
//---------------------------------------------

#pragma once

#include <cmath>

namespace kilocw::dsp {

/// @brief Direct Form II Transposed biquad filter (lowpass / bandpass) with self-healing NaN/Inf guard.
/// @details Implements a standard second-order IIR section parameterized by normalized
/// feedforward (`b0_`, `b1_`, `b2_`) and feedback (`a1_`, `a2_`) coefficients. Any
/// non-finite input or internal state triggers an automatic zero-reset to prevent
/// permanent filter lockup on malformed audio buffers.
class Biquad {
public:
    /// @brief Constructs a unity-gain pass-through biquad with zeroed delay state.
    Biquad() = default;

    /// @brief Configures the biquad as a second-order lowpass filter (RBJ Audio EQ Cookbook).
    /// @param sample_rate Audio sample rate in Hertz.
    /// @param cutoff_hz Corner (-3 dB) cutoff frequency in Hertz.
    /// @param q Filter quality factor (defaults to Butterworth `1 / sqrt(2)`).
    void configure_lowpass(float sample_rate, float cutoff_hz, float q = 0.70710678f);

    /// @brief Configures the biquad as a constant-0 dB-peak-gain bandpass filter.
    /// @param sample_rate Audio sample rate in Hertz.
    /// @param center_hz Center passband frequency in Hertz.
    /// @param q Filter quality factor controlling bandwidth (`BW = center_hz / q`).
    void configure_bandpass(float sample_rate, float center_hz, float q);

    /// @brief Zeroes internal delay registers (`z1_`, `z2_`) without altering filter coefficients.
    void reset() noexcept;

    /// @brief Processes a single input audio sample through the Direct Form II Transposed biquad.
    /// @details Executes the difference equations:
    ///   - `y[n] = b0 * x[n] + z1[n-1]`
    ///   - `z1[n] = b1 * x[n] - a1 * y[n] + z2[n-1]`
    ///   - `z2[n] = b2 * x[n] - a2 * y[n]`
    /// Includes both input sanitization and post-step non-finite state self-healing.
    /// @param x Input sample value.
    /// @return Filtered output sample, or `0.0f` if non-finite arithmetic was detected and cleared.
    inline float process(float x) noexcept {
        // Guard against NaN/Inf inputs from upstream audio hardware or drivers by clamping to silence.
        if (!std::isfinite(x)) {
            x = 0.0f;
        }
        // Compute current output from feedforward tap b0 and first delay state z1_.
        const float y = b0_ * x + z1_;
        // Update first delay state with b1 feedforward, a1 feedback, and previous second delay state.
        z1_ = b1_ * x - a1_ * y + z2_;
        // Update second delay state with b2 feedforward and a2 feedback.
        z2_ = b2_ * x - a2_ * y;
        // Self-heal if numerical instability or overflow produced non-finite output or delay states.
        if (!std::isfinite(y) || !std::isfinite(z1_) || !std::isfinite(z2_)) {
            reset();
            return 0.0f;
        }
        // Return the validated filtered sample.
        return y;
    }

private:
    /// @brief Normalized feedforward (numerator) coefficients; default is unity pass-through.
    float b0_ = 1.0f, b1_ = 0.0f, b2_ = 0.0f;
    /// @brief Normalized feedback (denominator) coefficients (`a0` normalized to 1.0).
    float a1_ = 0.0f, a2_ = 0.0f;
    /// @brief Direct Form II Transposed delay state registers.
    float z1_ = 0.0f, z2_ = 0.0f;
};

}  // namespace kilocw::dsp
