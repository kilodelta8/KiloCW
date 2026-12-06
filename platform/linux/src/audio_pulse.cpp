// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 John Durham (KD8UFZ)

#include "kilocw_linux/audio_pulse.hpp"

#include <algorithm>
#include <vector>

#if defined(KILOCW_HAS_PULSE)
#include <pulse/error.h>
#include <pulse/simple.h>
#endif

namespace kilocw::linux_hal {

PulseAudioHAL::~PulseAudioHAL() {
    stop_input();
    stop_output();
}

std::vector<hal::AudioDeviceInfo> PulseAudioHAL::list_input_devices() const {
    return {{"default", "PulseAudio / PipeWire Default Input", kDefaultSampleRate, true,
             AudioSourceType::BuiltInTrrs, 0, 0, "PulseAudio / PipeWire"}};
}

bool PulseAudioHAL::start_input(const std::string& device_id, int sample_rate, InputCallback cb) {
    stop_input();
#if defined(KILOCW_HAS_PULSE)
    pa_sample_spec spec{};
    spec.format = PA_SAMPLE_FLOAT32LE;
    spec.rate = static_cast<uint32_t>(std::max(sample_rate, 8000));
    spec.channels = 1;

    const char* dev = (device_id.empty() || device_id == "default") ? nullptr : device_id.c_str();
    int err = 0;
    pa_simple* s = pa_simple_new(nullptr, "KiloCW", PA_STREAM_RECORD, dev, "CW RX Audio",
                                 &spec, nullptr, nullptr, &err);
    if (!s) {
        return false;
    }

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

void PulseAudioHAL::stop_input() {
    in_running_.store(false);
    if (in_thread_.joinable()) {
        in_thread_.join();
    }
}

bool PulseAudioHAL::start_output(int sample_rate, OutputCallback cb) {
    stop_output();
#if defined(KILOCW_HAS_PULSE)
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

void PulseAudioHAL::stop_output() {
    out_running_.store(false);
    if (out_thread_.joinable()) {
        out_thread_.join();
    }
}

}  // namespace kilocw::linux_hal
