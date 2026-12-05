// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 John Durham (KD8UFZ)

#pragma once

#include <atomic>
#include <string>
#include <thread>
#include <vector>

#include "kilocw/keyer/keyer_hal.hpp"

namespace kilocw::linux_hal {

// Linux ALSA AudioHAL implementation (uses libasound2 when KILOCW_HAS_ALSA is enabled).
class AlsaAudioHAL final : public hal::AudioHAL {
public:
    AlsaAudioHAL() = default;
    ~AlsaAudioHAL() override;

    std::vector<hal::AudioDeviceInfo> list_input_devices() const override;
    bool start_input(const std::string& device_id, int sample_rate, InputCallback cb) override;
    void stop_input() override;
    bool is_input_running() const override { return in_running_.load(); }

    bool start_output(int sample_rate, OutputCallback cb) override;
    void stop_output() override;
    bool is_output_running() const override { return out_running_.load(); }

private:
    std::atomic<bool> in_running_{false};
    std::atomic<bool> out_running_{false};
    std::thread in_thread_;
    std::thread out_thread_;
};

}  // namespace kilocw::linux_hal
