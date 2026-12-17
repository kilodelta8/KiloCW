//---------------------------------------------
// @file: platform/linux/include/kilocw_linux/audio_alsa.hpp
// @author: John Durham (KD8UFZ)
// @date: 2026-12-06
// @description: Linux ALSA (libasound2) implementation of the KiloCW AudioHAL interface.
// @license: SPDX-License-Identifier: GPL-3.0-or-later
//---------------------------------------------
// Copyright (c) 2026 John Durham (KD8UFZ)

#pragma once

#include <atomic>
#include <string>
#include <thread>
#include <vector>

#include "kilocw/keyer/keyer_hal.hpp"

namespace kilocw::linux_hal {

/// @class AlsaAudioHAL
/// @brief ALSA (libasound2) AudioHAL backend when KILOCW_HAS_ALSA is defined.
///
/// Runs capture and playback on separate worker threads using mono float32 PCM.
/// Returns false from start_input() and start_output() when built without libasound2.
class AlsaAudioHAL final : public hal::AudioHAL {
public:
    /// @brief Constructs an idle AlsaAudioHAL.
    AlsaAudioHAL() = default;

    /// @brief Stops active streams and joins worker threads.
    ~AlsaAudioHAL() override;

    /// @brief Enumerates ALSA PCM capture devices.
    /// @return Capture device descriptors, always starting with "default".
    std::vector<hal::AudioDeviceInfo> list_input_devices() const override;

    /// @brief Enumerates ALSA PCM playback devices for Monitor Output selection.
    std::vector<hal::AudioDeviceInfo> list_output_devices() const override;

    /// @brief Sets the target ALSA playback PCM device ID used on the next `start_output()`.
    void set_output_device(const std::string& device_id) override { output_device_id_ = device_id; }

    /// @brief Opens an ALSA capture stream and starts the reader thread.
    /// @param device_id ALSA PCM device name ("default" when empty).
    /// @param sample_rate Requested sample rate in Hz (clamped to >= 8000).
    /// @param cb Invoked on the capture thread with each block of float samples.
    /// @return True if the stream opened and the thread started.
    bool start_input(const std::string& device_id, int sample_rate, InputCallback cb) override;

    /// @brief Stops and joins the capture thread.
    void stop_input() override;

    /// @brief Returns whether capture is running.
    /// @return True while the capture thread is active.
    bool is_input_running() const override { return in_running_.load(); }

    /// @brief Opens the default ALSA playback stream and starts the writer thread.
    /// @param sample_rate Requested sample rate in Hz (clamped to >= 8000).
    /// @param cb Invoked on the playback thread to fill mono float PCM frames.
    /// @return True if the stream opened and the thread started.
    bool start_output(int sample_rate, OutputCallback cb) override;

    /// @brief Stops and joins the playback thread.
    void stop_output() override;

    /// @brief Returns whether playback is running.
    /// @return True while the playback thread is active.
    bool is_output_running() const override { return out_running_.load(); }

private:
    std::atomic<bool> in_running_{false};
    std::atomic<bool> out_running_{false};
    std::string output_device_id_{"default"};
    std::thread in_thread_;
    std::thread out_thread_;
};

}  // namespace kilocw::linux_hal
