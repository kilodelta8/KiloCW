//---------------------------------------------
// @file: core/src/dsp/biquad.cpp
// @author: John Durham (KD8UFZ)
// @date: 2026-12-06
// @description: Second-order IIR biquad filter coefficient computation (RBJ low-pass and constant-0-dB band-pass).
// @license: SPDX-License-Identifier: GPL-3.0-or-later
//---------------------------------------------

#include "kilocw/dsp/biquad.hpp"

#include <algorithm>
#include <cmath>

namespace kilocw::dsp {

namespace {
/// @brief Full-circle constant 2*pi in double precision for accurate bilinear filter design.
constexpr double kTwoPi = 6.283185307179586476925286766559;
}

/// @brief Configures the biquad as a 2nd-order RBJ low-pass IIR filter.
/// @param sample_rate Audio sampling frequency in Hz (clamped to >= 1000 Hz).
/// @param cutoff_hz Corner (-3 dB for Butterworth Q=0.7071) frequency in Hz (clamped to [10 Hz, 0.45*Fs]).
/// @param q Filter quality factor Q controlling resonance around @p cutoff_hz (clamped to >= 0.1).
void Biquad::configure_lowpass(float sample_rate, float cutoff_hz, float q) {
    // Clamp inputs into numerically stable bounds well below Nyquist (0.45 * Fs) to prevent pole blowup.
    const double sr = std::max(static_cast<double>(sample_rate), 1000.0);
    const double fc = std::clamp(static_cast<double>(cutoff_hz), 10.0, sr * 0.45);
    const double q_safe = std::max(static_cast<double>(q), 0.1);

    // Compute normalized angular cutoff w0 = 2*pi*fc/Fs and RBJ bandwidth parameter alpha = sin(w0)/(2*Q).
    const double w0 = kTwoPi * fc / sr;
    const double cos_w0 = std::cos(w0);
    const double sin_w0 = std::sin(w0);
    const double alpha = sin_w0 / (2.0 * q_safe);

    // Precompute denominator normalization factor 1/a0 where a0 = 1 + alpha.
    const double a0 = 1.0 + alpha;
    const double inv_a0 = 1.0 / a0;

    // RBJ low-pass transfer function H(z) = (b0 + b1*z^-1 + b2*z^-2) / (1 + a1*z^-1 + a2*z^-2):
    //   b0 = b2 = (1 - cos(w0)) / (2*a0), b1 = (1 - cos(w0)) / a0,
    //   a1 = -2*cos(w0) / a0,             a2 = (1 - alpha) / a0.
    b0_ = static_cast<float>(((1.0 - cos_w0) * 0.5) * inv_a0);
    b1_ = static_cast<float>((1.0 - cos_w0) * inv_a0);
    b2_ = b0_;
    a1_ = static_cast<float>((-2.0 * cos_w0) * inv_a0);
    a2_ = static_cast<float>((1.0 - alpha) * inv_a0);
}

/// @brief Configures the biquad as a 2nd-order constant-0-dB-peak-gain RBJ band-pass IIR filter.
/// @param sample_rate Audio sampling frequency in Hz (clamped to >= 1000 Hz).
/// @param center_hz Passband center frequency in Hz (clamped to [50 Hz, 0.45*Fs]).
/// @param q Filter selectivity Q = fc / BW (clamped to >= 0.5).
void Biquad::configure_bandpass(float sample_rate, float center_hz, float q) {
    // Guard against degenerate sample rates, out-of-band center frequencies, and overly broad Q.
    const double sr = std::max(static_cast<double>(sample_rate), 1000.0);
    const double fc = std::clamp(static_cast<double>(center_hz), 50.0, sr * 0.45);
    const double q_safe = std::max(static_cast<double>(q), 0.5);

    // Compute normalized center angular frequency w0 and RBJ alpha parameter.
    const double w0 = kTwoPi * fc / sr;
    const double cos_w0 = std::cos(w0);
    const double sin_w0 = std::sin(w0);
    const double alpha = sin_w0 / (2.0 * q_safe);

    // Constant 0 dB peak gain bandpass filter: |H(e^{j*w0})| = 1.0 regardless of Q,
    // which keeps CW tone amplitude calibrated as the operator narrows or widens filter bandwidth.
    const double a0 = 1.0 + alpha;
    const double inv_a0 = 1.0 / a0;

    // RBJ constant-peak-gain BPF coefficients:
    //   b0 = alpha / a0, b1 = 0, b2 = -alpha / a0 (zeros at DC and Nyquist),
    //   a1 = -2*cos(w0) / a0, a2 = (1 - alpha) / a0.
    b0_ = static_cast<float>(alpha * inv_a0);
    b1_ = 0.0f;
    b2_ = static_cast<float>(-alpha * inv_a0);
    a1_ = static_cast<float>((-2.0 * cos_w0) * inv_a0);
    a2_ = static_cast<float>((1.0 - alpha) * inv_a0);
}

/// @brief Clears internal Transposed Direct Form II delay registers to zero.
void Biquad::reset() noexcept {
    // Zeroing z1_ and z2_ eliminates transient ringing when retuning or restarting audio streams.
    z1_ = 0.0f;
    z2_ = 0.0f;
}

}  // namespace kilocw::dsp
