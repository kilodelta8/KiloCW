//---------------------------------------------
// @file: platform/linux/src/audio_pulse.cpp
// @author: John Durham (KD8UFZ)
// @date: 2026-12-06
// @description: Linux PulseAudio / PipeWire-Pulse (libpulse-simple) audio capture and playback implementation.
// @license: SPDX-License-Identifier: GPL-3.0-or-later
//---------------------------------------------
// Copyright (c) 2026 John Durham (KD8UFZ)

#include "kilocw_linux/audio_pulse.hpp"

#include <algorithm>
#include <vector>

#if defined(KILOCW_HAS_PULSE)
#include <pulse/error.h>
#include <pulse/simple.h>
#endif

namespace kilocw::linux_hal {

/// @brief Destructor ensuring both PulseAudio capture and playback threads terminate cleanly
///        before object teardown.
PulseAudioHAL::~PulseAudioHAL() {
    stop_input();
    stop_output();
}

/// @brief Returns the default PulseAudio / PipeWire-Pulse input device descriptor.
///
/// The libpulse-simple API relies on the sound server's routing policy (e.g. pavucontrol
/// or WirePlumber) rather than exposing full source enumeration, so this backend reports
/// the logical `"default"` input endpoint.
///
/// @return Single-element vector describing the default PulseAudio / PipeWire input.
std::vector<hal::AudioDeviceInfo> PulseAudioHAL::list_input_devices() const {
    return {{"default", "PulseAudio / PipeWire Default Input", kDefaultSampleRate, true,
             AudioSourceType::BuiltInTrrs, 0, 0, "PulseAudio / PipeWire"}};
}

/// @brief Opens a PulseAudio record stream and spawns the background RX capture thread.
///
/// Uses mono 32-bit little-endian float PCM (`PA_SAMPLE_FLOAT32LE`) and reads fixed
/// 512-frame blocks until `stop_input()` is called or a stream error occurs.
///
/// @param device_id PulseAudio source name; empty string or `"default"` delegates to server default.
/// @param sample_rate Requested sample rate in Hz (clamped to >= 8000 Hz).
/// @param cb Consumer callback invoked with each captured block of mono float samples.
/// @return True if the PulseAudio record connection succeeded and the thread started; false otherwise.
bool PulseAudioHAL::start_input(const std::string& device_id, int sample_rate, InputCallback cb) {
    // Stop any previously active capture thread before creating a new stream
    stop_input();
#if defined(KILOCW_HAS_PULSE)
    // Configure mono float32 sample specification
    pa_sample_spec spec{};
    spec.format = PA_SAMPLE_FLOAT32LE;
    spec.rate = static_cast<uint32_t>(std::max(sample_rate, 8000));
    spec.channels = 1;

    // Pass nullptr to let PulseAudio / PipeWire choose the default capture source
    const char* dev = (device_id.empty() || device_id == "default") ? nullptr : device_id.c_str();
    int err = 0;
    pa_simple* s = pa_simple_new(nullptr, "KiloCW", PA_STREAM_RECORD, dev, "CW RX Audio",
                                 &spec, nullptr, nullptr, &err);
    if (!s) {
        return false;
    }

    // Launch reader thread; owns the `pa_simple*` handle and frees it upon exit
    in_running_.store(true);
    in_thread_ = std::thread([this, s, sr = static_cast<int>(spec.rate), cb = std::move(cb)]() {
        constexpr size_t kFrames = 512;
        std::vector<float> buf(kFrames);
        int read_err = 0;
        while (in_running_.load()) {
            // Blocking read of exactly kFrames float samples; break on server disconnect/error
            if (pa_simple_read(s, buf.data(), buf.size() * sizeof(float), &read_err) < 0) {
                break;
            }
            if (cb) {
                // Forward captured audio samples to the KiloCW DSP receive pipeline
                cb(buf.data(), kFrames, sr);
            }
        }
        pa_simple_free(s);
    });
    return true;
#else
    // Stub path when libpulse-simple was not available at build time
    (void)device_id;
    (void)sample_rate;
    (void)cb;
    return false;
#endif
}

/// @brief Signals the PulseAudio capture worker thread to stop and joins it.
void PulseAudioHAL::stop_input() {
    in_running_.store(false);
    if (in_thread_.joinable()) {
        in_thread_.join();
    }
}

/// @brief Opens a PulseAudio playback stream and spawns the background CW sidetone/TX thread.
///
/// Streams 256-frame mono float32 buffers for low-latency CW sidetone feedback. When stopped,
/// drains remaining queued samples via `pa_simple_drain()` before freeing the connection.
///
/// @param sample_rate Requested playback sample rate in Hz (clamped to >= 8000 Hz).
/// @param cb Producer callback invoked to render each block of mono float PCM frames.
/// @return True if playback initialized and the thread started; false otherwise.
bool PulseAudioHAL::start_output(int sample_rate, OutputCallback cb) {
    // Stop any previously active playback stream first
    stop_output();
#if defined(KILOCW_HAS_PULSE)
    // Configure mono float32 playback specification
    pa_sample_spec spec{};
    spec.format = PA_SAMPLE_FLOAT32LE;
    spec.rate = static_cast<uint32_t>(std::max(sample_rate, 8000));
    spec.channels = 1;

    int err = 0;
    pa_simple* s = pa_simple_new(nullptr, "KiloCW", PA_STREAM_PLAYBACK, nullptr, "CW Sidetone",
                                 &spec, nullptr, nullptr, &err);
    if (!s) {
        return false;
    }

    // Launch playback thread; owns `s`, drains queued audio on exit, and frees the handle
    out_running_.store(true);
    out_thread_ = std::thread([this, s, sr = static_cast<int>(spec.rate), cb = std::move(cb)]() {
        constexpr size_t kFrames = 256;
        std::vector<float> buf(kFrames, 0.0f);
        int write_err = 0;
        while (out_running_.load()) {
            if (cb) {
                // Ask the KiloCW engine to synthesize sidetone or test-signal samples
                cb(buf.data(), kFrames, sr);
            }
            // Write rendered PCM block to PulseAudio / PipeWire; abort loop on stream failure
            if (pa_simple_write(s, buf.data(), buf.size() * sizeof(float), &write_err) < 0) {
                break;
            }
        }
        // Flush pending audio buffers cleanly before closing the server connection
        pa_simple_drain(s, nullptr);
        pa_simple_free(s);
    });
    return true;
#else
    // Stub path when libpulse-simple was not linked
    (void)sample_rate;
    (void)cb;
    return false;
#endif
}

/// @brief Signals the PulseAudio playback worker thread to stop and joins it.
void PulseAudioHAL::stop_output() {
    out_running_.store(false);
    if (out_thread_.joinable()) {
        out_thread_.join();
    }
}

}  // namespace kilocw::linux_hal
