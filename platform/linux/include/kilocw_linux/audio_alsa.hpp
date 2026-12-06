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
/// @brief Linux ALSA AudioHAL implementation using libasound2 when KILOCW_HAS_ALSA is defined.
///
/// Manages dedicated background capture and playback worker threads that stream
/// mono 32-bit little-endian floating-point PCM buffers to and from ALSA PCM handles.
/// When compiled without libasound2, start_input() and start_output() return false safely.
class AlsaAudioHAL final : public hal::AudioHAL {
public:
    /// @brief Default-constructs an idle ALSA AudioHAL instance with no active streams.
    AlsaAudioHAL() = default;

    /// @brief Stops both capture and playback worker threads and releases ALSA resources.
    ~AlsaAudioHAL() override;

    /// @brief Enumerates available ALSA PCM capture devices.
    /// @return Vector of AudioDeviceInfo descriptors, always beginning with the ALSA "default" device.
    std::vector<hal::AudioDeviceInfo> list_input_devices() const override;

    /// @brief Opens an ALSA capture PCM stream and spawns a real-time reader thread.
    /// @param device_id ALSA PCM device identifier (defaults to "default" when empty).
    /// @param sample_rate Requested sample rate in Hz (clamped to a minimum of 8000 Hz).
    /// @param cb Callback invoked on the capture thread with each block of float PCM samples.
    /// @return True if the ALSA capture stream opened and the worker thread started; false otherwise.
    bool start_input(const std::string& device_id, int sample_rate, InputCallback cb) override;

    /// @brief Signals the ALSA capture thread to exit and joins it cleanly.
    void stop_input() override;

    /// @brief Queries whether the ALSA capture worker thread is currently active.
    /// @return True if capture is running, false otherwise.
    bool is_input_running() const override { return in_running_.load(); }

    /// @brief Opens the default ALSA playback PCM stream and spawns a sidetone/TX writer thread.
    /// @param sample_rate Requested playback sample rate in Hz (clamped to a minimum of 8000 Hz).
    /// @param cb Callback invoked on the playback thread to render mono float PCM frames.
    /// @return True if the ALSA playback stream opened and the worker thread started; false otherwise.
    bool start_output(int sample_rate, OutputCallback cb) override;

    /// @brief Signals the ALSA playback thread to exit and joins it cleanly.
    void stop_output() override;

    /// @brief Queries whether the ALSA playback worker thread is currently active.
    /// @return True if playback is running, false otherwise.
    bool is_output_running() const override { return out_running_.load(); }

private:
    /// Atomic lifecycle flag governing the ALSA capture loop.
    std::atomic<bool> in_running_{false};
    /// Atomic lifecycle flag governing the ALSA playback loop.
    std::atomic<bool> out_running_{false};
    /// Dedicated background thread reading PCM capture frames from ALSA.
    std::thread in_thread_;
    /// Dedicated background thread writing rendered PCM sidetone/TX frames to ALSA.
    std::thread out_thread_;
};

}  // namespace kilocw::linux_hal
