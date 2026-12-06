//---------------------------------------------
// @file: core/src/dsp/goertzel.cpp
// @author: John Durham (KD8UFZ)
// @date: 2026-12-06
// @description: Hann-windowed single-frequency Goertzel tone magnitude detector for narrowband CW envelope extraction.
// @license: SPDX-License-Identifier: GPL-3.0-or-later
//---------------------------------------------

#include "kilocw/dsp/goertzel.hpp"

#include <algorithm>
#include <cmath>

namespace kilocw::dsp {

namespace {
/// @brief Full-circle constant 2*pi used for angular tone frequency and Hann window evaluation.
constexpr double kTwoPi = 6.283185307179586476925286766559;
}

/// @brief Constructs and immediately configures a Goertzel tone detector.
/// @param sample_rate Audio sampling frequency in Hz.
/// @param target_hz Tone frequency to detect in Hz.
/// @param block_size Number of samples per envelope output frame.
GoertzelDetector::GoertzelDetector(float sample_rate, float target_hz, size_t block_size) {
    configure(sample_rate, target_hz, block_size);
}

/// @brief Recomputes the Goertzel resonator coefficient, Hann window, and coherent normalization gain.
/// @param sample_rate Audio sampling frequency in Hz (clamped to >= 1000 Hz).
/// @param target_hz Target CW tone frequency in Hz (clamped to [50 Hz, 0.45*Fs]).
/// @param block_size Analysis block length N in samples (clamped to >= 16).
void GoertzelDetector::configure(float sample_rate, float target_hz, size_t block_size) {
    // Clamp parameters to valid, Nyquist-safe ranges before computing filter coefficients.
    sample_rate_ = std::max(sample_rate, 1000.0f);
    target_hz_ = std::clamp(target_hz, 50.0f, sample_rate_ * 0.45f);
    block_size_ = std::max<size_t>(block_size, 16);

    // Real-valued 2nd-order Goertzel recursion coefficient: coeff = 2 * cos(2*pi*f_target / Fs).
    const double omega = kTwoPi * static_cast<double>(target_hz_) / static_cast<double>(sample_rate_);
    coeff_ = static_cast<float>(2.0 * std::cos(omega));

    // Precompute periodic Hann window w[i] = 0.5 * (1 - cos(2*pi*i / N)) to suppress spectral leakage
    // from adjacent CW signals and key-click sidebands.
    window_.resize(block_size_);
    double w_sum = 0.0;
    for (size_t i = 0; i < block_size_; ++i) {
        const double w = 0.5 * (1.0 - std::cos(kTwoPi * static_cast<double>(i) / static_cast<double>(block_size_)));
        window_[i] = static_cast<float>(w);
        w_sum += w;
    }
    // Single-sided amplitude normalization: for A*sin(wt), |X| ~= A * (w_sum / 2),
    // so dividing sqrt(power) by (w_sum * 0.5) recovers peak sine amplitude A.
    window_sum_ = static_cast<float>(std::max(w_sum * 0.5, 1e-6));

    // Clear resonator delay states so stale energy from the previous frequency does not leak.
    reset();
}

/// @brief Resets the Goertzel resonator states and sample counter to zero.
void GoertzelDetector::reset() noexcept {
    count_ = 0;
    s1_ = 0.0f;
    s2_ = 0.0f;
}

/// @brief Feeds one audio sample into the Goertzel block accumulator and outputs magnitude upon block completion.
/// @param sample Input audio sample (non-finite values are sanitized to 0.0f).
/// @param out_magnitude Reference populated with normalized tone amplitude when a block finishes.
/// @return True when @c block_size_ samples have been processed and @p out_magnitude is valid; false otherwise.
bool GoertzelDetector::process_sample(float sample, float& out_magnitude) noexcept {
    // Guard against NaN/Inf inputs corrupting the recursive IIR accumulator.
    if (!std::isfinite(sample)) {
        sample = 0.0f;
    }
    // Apply Hann window weight for the current block index and evaluate s[n] = x[n] + coeff*s[n-1] - s[n-2].
    const float x = sample * window_[count_];
    const float s0 = x + coeff_ * s1_ - s2_;
    // Self-heal if numerical overflow produces a non-finite resonator state.
    if (!std::isfinite(s0)) {
        reset();
        out_magnitude = 0.0f;
        return false;
    }
    // Shift resonator state registers and advance sample counter.
    s2_ = s1_;
    s1_ = s0;
    ++count_;

    // At block boundary, compute squared DFT magnitude |X(omega)|^2 = s1^2 + s2^2 - coeff*s1*s2.
    if (count_ >= block_size_) {
        const float power = s1_ * s1_ + s2_ * s2_ - coeff_ * s1_ * s2_;
        // Clamp tiny negative floating-point cancellation artifacts to 0 before sqrt and normalize by window gain.
        out_magnitude = std::isfinite(power)
                            ? (std::sqrt(std::max(power, 0.0f)) / window_sum_)
                            : 0.0f;
        // Reset accumulator directly for the next contiguous non-overlapping block.
        count_ = 0;
        s1_ = 0.0f;
        s2_ = 0.0f;
        return true;
    }
    return false;
}

}  // namespace kilocw::dsp
