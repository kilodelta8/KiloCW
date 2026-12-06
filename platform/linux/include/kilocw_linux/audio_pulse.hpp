//---------------------------------------------
// @file: platform/linux/include/kilocw_linux/audio_pulse.hpp
// @author: John Durham (KD8UFZ)
// @date: 2026-12-06
// @description: Linux PulseAudio / PipeWire-Pulse (libpulse-simple) implementation of the KiloCW AudioHAL interface.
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

/// @class PulseAudioHAL
/// @brief Linux PulseAudio / PipeWire-Pulse AudioHAL implementation using libpulse-simple
///        when KILOCW_HAS_PULSE is defined.
///
/// Opens mono 32-bit float PulseAudio simple streams for CW RX audio capture and
/// CW sidetone/TX playback on dedicated background threads. Falls back gracefully
/// (returning false on start) when built without libpulse-simple.
class PulseAudioHAL final : public hal::AudioHAL {
public:
    /// @brief Default-constructs an idle PulseAudioHAL instance with no active streams.
    PulseAudioHAL() = default;

    /// @brief Stops active capture and playback worker threads and releases PulseAudio streams.
    ~PulseAudioHAL() override;

    /// @brief Returns the available PulseAudio / PipeWire input device descriptors.
    /// @return Vector containing the default PulseAudio / PipeWire input endpoint.
    std::vector<hal::AudioDeviceInfo> list_input_devices() const override;

    /// @brief Opens a PulseAudio record stream and starts the RX capture worker thread.
    /// @param device_id PulseAudio source name (empty or "default" selects the server default).
    /// @param sample_rate Requested sample rate in Hz (clamped to a minimum of 8000 Hz).
    /// @param cb Callback invoked on the capture thread for each received block of float samples.
    /// @return True if the PulseAudio record stream opened and the thread started; false otherwise.
    bool start_input(const std::string& device_id, int sample_rate, InputCallback cb) override;

    /// @brief Signals the PulseAudio capture worker thread to stop and joins it.
    void stop_input() override;

    /// @brief Queries whether the PulseAudio capture worker thread is currently active.
    /// @return True if capture is running, false otherwise.
    bool is_input_running() const override { return in_running_.load(); }

    /// @brief Opens a PulseAudio playback stream and starts the CW sidetone/TX worker thread.
    /// @param sample_rate Requested playback sample rate in Hz (clamped to a minimum of 8000 Hz).
    /// @param cb Callback invoked on the playback thread to render mono float PCM samples.
    /// @return True if the PulseAudio playback stream opened and the thread started; false otherwise.
    bool start_output(int sample_rate, OutputCallback cb) override;

    /// @brief Signals the PulseAudio playback worker thread to stop, drain, and join.
    void stop_output() override;

    /// @brief Queries whether the PulseAudio playback worker thread is currently active.
    /// @return True if playback is running, false otherwise.
    bool is_output_running() const override { return out_running_.load(); }

private:
    /// Atomic lifecycle flag controlling the PulseAudio record worker loop.
    std::atomic<bool> in_running_{false};
    /// Atomic lifecycle flag controlling the PulseAudio playback worker loop.
    std::atomic<bool> out_running_{false};
    /// Dedicated background thread reading mono float frames from PulseAudio.
    std::thread in_thread_;
    /// Dedicated background thread writing mono float sidetone frames to PulseAudio.
    std::thread out_thread_;
};

}  // namespace kilocw::linux_hal
