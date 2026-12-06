// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 John Durham (KD8UFZ)

#pragma once

#include <cstddef>
#include <functional>
#include <string>
#include <vector>

#include "kilocw/types.hpp"

namespace kilocw::hal {

struct AudioDeviceInfo {
    std::string id;
    std::string name;
    int default_sample_rate = kDefaultSampleRate;
    bool is_default = false;
    AudioSourceType source_type = AudioSourceType::Unknown;
    uint16_t usb_vid = 0;
    uint16_t usb_pid = 0;
    std::string transport_label;
};

// Abstract Audio Hardware Abstraction Layer (implemented per-platform:
// CoreAudio on macOS, ALSA / PulseAudio / PipeWire on Linux).
class AudioHAL {
public:
    using InputCallback = std::function<void(const float* samples, size_t count, int sample_rate)>;
    using OutputCallback = std::function<void(float* samples, size_t count, int sample_rate)>;

    virtual ~AudioHAL() = default;

    virtual std::vector<AudioDeviceInfo> list_input_devices() const = 0;
    virtual bool start_input(const std::string& device_id, int sample_rate, InputCallback cb) = 0;
    virtual void stop_input() = 0;
    virtual bool is_input_running() const = 0;

    virtual bool start_output(int sample_rate, OutputCallback cb) = 0;
    virtual void stop_output() = 0;
    virtual bool is_output_running() const = 0;
};

// Abstract Keyer Hardware Abstraction Layer.
// Implementations:
//   - SidetoneKeyer (built-in raised-cosine audio sidetone)
//   - SerialKeyer (external USB straight-key controller via 115200 protocol + DTR/RTS)
class KeyerDriver {
public:
    virtual ~KeyerDriver() = default;

    virtual const char* name() const noexcept = 0;
    virtual bool open(const std::string& target) = 0;
    virtual void close() = 0;
    virtual bool is_open() const noexcept = 0;

    // Assert key-down (true) or key-up (false). Must be low-latency and safe to call
    // repeatedly.
    virtual void set_key_down(bool down) = 0;

    // Optional speed notification for microcontroller keyers.
    virtual void set_wpm(float wpm) { (void)wpm; }

    // Immediate safe key-up abort.
    virtual void abort() { set_key_down(false); }
};

// Clean HAL hook ready for future CAT serial transceiver frequency/mode polling.
class CatRadioHAL {
public:
    virtual ~CatRadioHAL() = default;
    virtual bool is_connected() const noexcept = 0;
    virtual bool poll_frequency_mhz(double& out_freq_mhz) = 0;
    virtual bool poll_mode(std::string& out_mode) = 0;
};

}  // namespace kilocw::hal
