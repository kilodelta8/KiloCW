//---------------------------------------------
// @file: core/src/dsp/test_signal.cpp
// @author: John Durham (KD8UFZ)
// @date: 2026-12-06
// @description: Synthetic HF CW test signal generator with raised-cosine keying, QSB fading, band-limited noise, and QRN static crashes.
// @license: SPDX-License-Identifier: GPL-3.0-or-later
//---------------------------------------------

#include "kilocw/dsp/test_signal.hpp"

#include <algorithm>
#include <cmath>

#include "kilocw/dsp/morse_table.hpp"

namespace kilocw::dsp {

namespace {
/// @brief Full-circle constant 2*pi for carrier and QSB oscillator phase increments.
constexpr double kTwoPi = 6.283185307179586476925286766559;
/// @brief Half-circle constant pi for raised-cosine keying edge shaping.
constexpr double kPi = 3.1415926535897932384626433832795;
}  // namespace

/// @brief Constructs a synthetic CW test signal generator using default parameters at @p sample_rate.
/// @param sample_rate Audio sample rate in Hz.
TestSignalGenerator::TestSignalGenerator(int sample_rate) {
    configure(sample_rate);
}

/// @brief Configures all synthesis parameters, rebuilds the Morse timing schedule, and resets oscillator state.
/// @param sample_rate Audio sampling frequency in Hz (clamped to >= 8000 Hz).
/// @param freq_hz Carrier audio pitch in Hz (clamped to [200, 2000] Hz).
/// @param wpm Morse transmission speed in words per minute (clamped to [5, 45] WPM).
/// @param message Text message to transmit in a continuous loop (defaults to a CQ call if empty).
/// @param signal_amp Peak CW carrier amplitude (clamped to [0.0, 0.95]).
/// @param noise_amp Background HF passband noise amplitude (clamped to [0.0, 0.5]).
/// @param enable_qsb Enables slow sinusoidal ionospheric fading (QSB) on the CW carrier.
/// @param enable_static_crashes Enables periodic short broadband static bursts (QRN).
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

    // 5 ms rise/fall edge ramp for click-free keying sidebands.
    ramp_samples_ = static_cast<size_t>(std::max(1.0, 0.005 * static_cast<double>(sample_rate_)));
    // Shape white noise with a broad 750 Hz bandpass (Q=1.1) mimicking an HF receiver passband.
    noise_bp_.configure_bandpass(static_cast<float>(sample_rate_), 750.0f, 1.1f);
    rebuild_schedule();
    reset();
}

/// @brief Resets playback cursor, envelope, oscillator phases, PRNG seed, and QRN crash timers.
void TestSignalGenerator::reset() {
    elem_index_ = 0;
    elem_sample_ = 0;
    envelope_ = 0.0f;
    phase_ = 0.0;
    qsb_phase_ = 0.0;
    // Fixed seed keeps unit tests deterministic.
    rng_state_ = 0x13579BDFu;
    noise_bp_.reset();
    static_countdown_ = static_cast<size_t>(sample_rate_) * 2;
    static_remaining_ = 0;
}

/// @brief Compiles @c message_ into a cyclic sequence of sample-counted key-down marks and key-up spaces.
void TestSignalGenerator::rebuild_schedule() {
    schedule_.clear();
    // Standard PARIS timing: dit duration = 1.2 / WPM seconds.
    const double dit_sec = 1.2 / static_cast<double>(wpm_);
    const size_t dit_samples = static_cast<size_t>(std::llround(dit_sec * static_cast<double>(sample_rate_)));

    // 5-dit lead-in noise lets the adaptive decoder establish its noise floor before the first mark.
    schedule_.push_back({false, dit_samples * 5});

    bool prev_was_char = false;
    for (size_t i = 0; i < message_.size(); ++i) {
        const char ch = message_[i];
        if (ch == ' ') {
            if (prev_was_char) {
                // Already emitted 3-dit inter-char gap; add 4 more dits = 7-dit word gap.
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
                schedule_.push_back({false, dit_samples});
            }
        }
        // Standard 3-dit inter-character gap.
        schedule_.push_back({false, dit_samples * 3});
        prev_was_char = true;
    }

    // 8-dit pause before looping.
    schedule_.push_back({false, dit_samples * 8});
}

/// @brief Generates a fast deterministic uniform white-noise sample in `[-1.0, 1.0]` using xorshift32.
/// @return Pseudo-random float sample distributed uniformly over `[-1, 1]`.
float TestSignalGenerator::next_white_noise() noexcept {
    // Marsaglia xorshift32 recurrence (shifts 13, 17, 5) mapped from uint32_t [0, 2^32) -> [-1, 1].
    uint32_t x = rng_state_;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    rng_state_ = x;
    return (static_cast<float>(x) / 2147483648.0f) - 1.0f;
}

/// @brief Synthesizes @p count mono PCM samples of keyed CW audio plus optional QSB, HF noise, and QRN crashes.
/// @param out Destination buffer of length @p count.
/// @param count Number of samples to synthesize.
void TestSignalGenerator::generate(float* out, size_t count) {
    if (schedule_.empty()) {
        std::fill(out, out + count, 0.0f);
        return;
    }

    const double phase_inc = kTwoPi * static_cast<double>(freq_hz_) / static_cast<double>(sample_rate_);
    const double qsb_inc = kTwoPi * 0.14 / static_cast<double>(sample_rate_);  // ~7 s QSB cycle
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

        // Raised-cosine envelope suppresses keying clicks.
        const float shaped = 0.5f * (1.0f - static_cast<float>(std::cos(kPi * static_cast<double>(envelope_))));

        // Slow QSB amplitude modulation between 0.70x and 1.00x carrier gain.
        float qsb = 1.0f;
        if (enable_qsb_) {
            qsb = 0.85f + 0.15f * static_cast<float>(std::sin(qsb_phase_));
            qsb_phase_ += qsb_inc;
            if (qsb_phase_ >= kTwoPi) {
                qsb_phase_ -= kTwoPi;
            }
        }

        // Wrap phase modulo 2*pi to preserve precision over long runs.
        const float tone = signal_amp_ * qsb * shaped * static_cast<float>(std::sin(phase_));
        phase_ += phase_inc;
        if (phase_ >= kTwoPi) {
            phase_ -= kTwoPi;
        }

        // 75% bandpass-colored noise + 25% broadband hiss.
        const float wn = next_white_noise();
        float noise = noise_amp_ * (0.75f * noise_bp_.process(wn) + 0.25f * wn);

        // Occasional brief static crackle (< 5 ms) to exercise squelch and debounce rejection.
        if (enable_static_crashes_) {
            if (static_remaining_ > 0) {
                noise += next_white_noise() * (noise_amp_ * 3.5f);
                --static_remaining_;
            } else if (static_countdown_ == 0) {
                // ~2.8 ms static burst; next interval randomized between 3 and 5 seconds.
                static_remaining_ = static_cast<size_t>(sample_rate_ / 350);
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
