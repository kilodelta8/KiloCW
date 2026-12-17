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

/// @brief Stops and joins capture and playback threads before teardown.
PulseAudioHAL::~PulseAudioHAL() {
    stop_input();
    stop_output();
}

/// @brief Returns the default PulseAudio / PipeWire-Pulse input descriptor.
///
/// libpulse-simple does not expose source enumeration (routing is handled by
/// pavucontrol / WirePlumber), so only the logical "default" input is reported.
///
/// @return Single-element vector for the default input.
std::vector<hal::AudioDeviceInfo> PulseAudioHAL::list_input_devices() const {
    return {{"default", "PulseAudio / PipeWire Default Input", kDefaultSampleRate, true,
             AudioSourceType::BuiltInTrrs, 0, 0, "PulseAudio / PipeWire"}};
}

/// @brief Opens a PulseAudio record stream and starts the RX capture thread.
///
/// Reads fixed 512-frame mono float32 blocks until stop_input() or stream error.
///
/// @param device_id Source name; empty or "default" uses the server default.
/// @param sample_rate Requested sample rate in Hz (clamped to >= 8000).
/// @param cb Invoked with each captured block of mono float samples.
/// @return True if the stream opened and the thread started.
bool PulseAudioHAL::start_input(const std::string& device_id, int sample_rate, InputCallback cb) {
    stop_input();
#if defined(KILOCW_HAS_PULSE)
    pa_sample_spec spec{};
    spec.format = PA_SAMPLE_FLOAT32LE;
    spec.rate = static_cast<uint32_t>(std::max(sample_rate, 8000));
    spec.channels = 1;

    // nullptr selects the sound server's default capture source.
    const char* dev = (device_id.empty() || device_id == "default") ? nullptr : device_id.c_str();
    int err = 0;
    pa_simple* s = pa_simple_new(nullptr, "KiloCW", PA_STREAM_RECORD, dev, "CW RX Audio",
                                 &spec, nullptr, nullptr, &err);
    if (!s) {
        return false;
    }

    // Worker thread owns s and frees it on exit.
    in_running_.store(true);
    in_thread_ = std::thread([this, s, sr = static_cast<int>(spec.rate), cb = std::move(cb)]() {
        constexpr size_t kFrames = 512;
        std::vector<float> buf(kFrames);
        int read_err = 0;
        while (in_running_.load()) {
            if (pa_simple_read(s, buf.data(), buf.size() * sizeof(float), &read_err) < 0) {
                break;
            }
            if (cb) {
                cb(buf.data(), kFrames, sr);
            }
        }
        pa_simple_free(s);
    });
    return true;
#else
    (void)device_id;
    (void)sample_rate;
    (void)cb;
    return false;
#endif
}

/// @brief Stops and joins the PulseAudio capture thread.
void PulseAudioHAL::stop_input() {
    in_running_.store(false);
    if (in_thread_.joinable()) {
        in_thread_.join();
    }
}

/// @brief Returns available PulseAudio / PipeWire playback sinks (default speakers first).
std::vector<hal::AudioDeviceInfo> PulseAudioHAL::list_output_devices() const {
    std::vector<hal::AudioDeviceInfo> devs;
    hal::AudioDeviceInfo def{};
    def.id = "default";
    def.name = "Built-in / Default Speakers";
    def.default_sample_rate = kDefaultSampleRate;
    def.is_default = true;
    devs.push_back(def);
    return devs;
}

/// @brief Opens a PulseAudio playback stream on the selected sink and starts the sidetone/TX thread.
///
/// Writes 256-frame mono float32 blocks and drains queued audio before closing.
///
/// @param sample_rate Requested sample rate in Hz (clamped to >= 8000).
/// @param cb Fills each block of mono float PCM frames.
/// @return True if playback opened and the thread started.
bool PulseAudioHAL::start_output(int sample_rate, OutputCallback cb) {
    stop_output();
#if defined(KILOCW_HAS_PULSE)
    pa_sample_spec spec{};
    spec.format = PA_SAMPLE_FLOAT32LE;
    spec.rate = static_cast<uint32_t>(std::max(sample_rate, 8000));
    spec.channels = 1;

    int err = 0;
    const char* sink = (output_device_id_.empty() || output_device_id_ == "default") ? nullptr : output_device_id_.c_str();
    pa_simple* s = pa_simple_new(nullptr, "KiloCW", PA_STREAM_PLAYBACK, sink, "CW Sidetone",
                                 &spec, nullptr, nullptr, &err);
    if (!s) {
        return false;
    }

    // Worker thread owns s, drains queued audio on exit, then frees it.
    out_running_.store(true);
    out_thread_ = std::thread([this, s, sr = static_cast<int>(spec.rate), cb = std::move(cb)]() {
        constexpr size_t kFrames = 256;
        std::vector<float> buf(kFrames, 0.0f);
        int write_err = 0;
        while (out_running_.load()) {
            if (cb) {
                cb(buf.data(), kFrames, sr);
            }
            if (pa_simple_write(s, buf.data(), buf.size() * sizeof(float), &write_err) < 0) {
                break;
            }
        }
        pa_simple_drain(s, nullptr);
        pa_simple_free(s);
    });
    return true;
#else
    (void)sample_rate;
    (void)cb;
    return false;
#endif
}

/// @brief Stops and joins the PulseAudio playback thread.
void PulseAudioHAL::stop_output() {
    out_running_.store(false);
    if (out_thread_.joinable()) {
        out_thread_.join();
    }
}

}  // namespace kilocw::linux_hal
