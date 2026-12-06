//---------------------------------------------
// @file: core/include/kilocw/dsp/test_signal.hpp
// @author: John Durham (KD8UFZ)
// @date: 2026-12-06
// @description: Built-in deterministic CW test signal synthesizer with raised-cosine keying, band-limited HF noise, QSB fading, and static crashes.
// @license: SPDX-License-Identifier: GPL-3.0-or-later
//---------------------------------------------

#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "kilocw/dsp/biquad.hpp"

namespace kilocw::dsp {

/// @brief Built-in loopback / CW test signal generator for offline DSP verification.
/// @details Synthesizes a clean raised-cosine keyed CW transmission (e.g. `"CQ CQ DE KD8UFZ K"`)
/// mixed with deterministic band-limited HF atmospheric noise, optional slow QSB ionospheric
/// fading, and optional impulsive static crashes so the full RX waterfall and decoder chain
/// can be exercised without live RF hardware.
class TestSignalGenerator {
public:
    /// @brief Constructs a test signal generator initialized with default 700 Hz / 20 WPM CQ loop parameters.
    /// @param sample_rate Audio sample rate in Hertz (default 48000).
    explicit TestSignalGenerator(int sample_rate = 48000);

    /// @brief Configures all carrier, Morse timing, message, noise, and propagation impairment parameters.
    /// @param sample_rate Output audio sample rate in Hertz.
    /// @param freq_hz CW tone pitch in Hertz (default 700.0 Hz).
    /// @param wpm Morse transmission speed in words per minute (default 20.0 WPM).
    /// @param message Repeating ASCII message payload to key in Morse code.
    /// @param signal_amp Peak linear carrier amplitude (default 0.35).
    /// @param noise_amp Band-limited white noise amplitude scaling (default 0.035).
    /// @param enable_qsb When `true`, applies slow sinusoidal QSB fading to the CW carrier.
    /// @param enable_static_crashes When `true`, injects occasional short QRN static bursts.
    void configure(int sample_rate,
                   float freq_hz = 700.0f,
                   float wpm = 20.0f,
                   const std::string& message = "CQ CQ DE KD8UFZ KD8UFZ K   ",
                   float signal_amp = 0.35f,
                   float noise_amp = 0.035f,
                   bool enable_qsb = true,
                   bool enable_static_crashes = true);

    /// @brief Resets playback schedule cursor, oscillator/QSB phases, envelope ramp, PRNG seed, and noise filter state.
    void reset();

    /// @brief Synthesizes `count` mono float audio samples into `out`, looping the message schedule indefinitely.
    /// @param out Destination buffer receiving synthesized mono float samples.
    /// @param count Number of samples to generate.
    void generate(float* out, size_t count);

    /// @brief Returns the configured test carrier frequency in Hertz.
    /// @return Carrier frequency in Hz.
    float frequency_hz() const noexcept { return freq_hz_; }

    /// @brief Returns the configured test Morse keying speed in WPM.
    /// @return Keying speed in words per minute.
    float wpm() const noexcept { return wpm_; }

private:
    /// @brief Single timed mark or space segment within the compiled Morse message schedule.
    struct Element {
        /// @brief True for key-down (mark), false for key-up (space).
        bool key_down;
        /// @brief Duration of this keying element in audio samples.
        size_t samples;
    };

    /// @brief Compiles `message_` into a repeating sequence of timed mark/space `Element` entries.
    void rebuild_schedule();

    /// @brief Advances the deterministic xorshift32 PRNG and returns a zero-mean float sample in `[-1.0, 1.0]`.
    /// @return Uniform pseudo-random white noise sample.
    float next_white_noise() noexcept;

    /// @brief Audio sample rate in Hertz.
    int sample_rate_ = 48000;
    /// @brief CW tone pitch in Hertz.
    float freq_hz_ = 700.0f;
    /// @brief Keying speed in words per minute.
    float wpm_ = 20.0f;
    /// @brief Repeating message string encoded into `schedule_`.
    std::string message_;
    /// @brief Peak linear amplitude of the keyed CW sine carrier.
    float signal_amp_ = 0.35f;
    /// @brief Scaling factor applied to band-limited background noise.
    float noise_amp_ = 0.035f;
    /// @brief Enables slow sinusoidal carrier amplitude fading (QSB).
    bool enable_qsb_ = true;
    /// @brief Enables periodic impulsive QRN static crash bursts.
    bool enable_static_crashes_ = true;

    /// @brief Precomputed sequence of key-down/key-up sample durations for `message_`.
    std::vector<Element> schedule_;
    /// @brief Index of the currently active element in `schedule_`.
    size_t elem_index_ = 0;
    /// @brief Number of samples already emitted within the active element.
    size_t elem_sample_ = 0;

    // Raised-cosine envelope ramp (~5 ms)
    /// @brief Length of the raised-cosine rise/fall edge shaping ramp in samples (~5 ms at 48 kHz).
    size_t ramp_samples_ = 240;
    /// @brief Current normalized linear ramp position in `[0.0, 1.0]`.
    float envelope_ = 0.0f;
    /// @brief Continuous carrier oscillator phase in radians.
    double phase_ = 0.0;
    /// @brief Continuous slow QSB modulation phase in radians.
    double qsb_phase_ = 0.0;

    // Deterministic xorshift32 PRNG + band-limiting filter for realistic HF noise
    /// @brief Internal state of the deterministic xorshift32 pseudo-random generator.
    uint32_t rng_state_ = 0x13579BDFu;
    /// @brief Bandpass biquad shaping white noise into realistic HF receiver audio passband noise.
    Biquad noise_bp_;
    /// @brief Sample countdown until the next synthetic static crash burst begins.
    size_t static_countdown_ = 48000;
    /// @brief Remaining duration in samples of an active static crash burst.
    size_t static_remaining_ = 0;
};

}  // namespace kilocw::dsp
