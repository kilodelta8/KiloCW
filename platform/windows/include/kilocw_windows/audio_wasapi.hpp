//---------------------------------------------
// @file: platform/windows/include/kilocw_windows/audio_wasapi.hpp
// @author: John Durham (KD8UFZ)
// @date: 2026-12-06
// @description: Native Windows WASAPI AudioHAL implementing shared-mode input capture, speaker monitor output, 5-tier device priority routing, and IMMNotificationClient hot-plug recovery.
// @license: SPDX-License-Identifier: GPL-3.0-or-later
//---------------------------------------------
// Copyright (c) 2026 John Durham (KD8UFZ)

#pragma once

#include <atomic>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "kilocw/keyer/keyer_hal.hpp"

namespace kilocw::windows_hal {

/// @brief Extended Windows CoreAudio/WASAPI capture endpoint metadata including 5-tier priority routing fields.
struct WasapiDeviceDescriptor {
    /// @brief Standard cross-platform `AudioDeviceInfo` descriptor (`id` is the WASAPI endpoint ID string).
    hal::AudioDeviceInfo info;
    /// @brief Numeric 5-tier routing rank (`1` = KiloCW Hub .. `5` = Built-in Mic, `6` = Unknown).
    int priority_rank = 6;
    /// @brief True when the endpoint represents a 3.5mm external line-in or TRRS headset jack (Priority 4).
    bool is_external_line_in = false;
    /// @brief True when the endpoint is the laptop/PC built-in internal microphone (Priority 5, monitor defaults OFF).
    bool is_internal_mic = false;
    /// @brief Compact uppercase badge string displayed beside the audio selector in the Win32 top bar.
    std::string badge_label;
};

/// @brief Native Windows WASAPI `AudioHAL` implementation using `IMMDeviceEnumerator` and shared-mode `IAudioClient`.
/// @details
/// - Input capture runs on a dedicated MMCSS Pro Audio worker thread (`IAudioCaptureClient`) supporting
///   both IEEE Float32 and 16/24/32-bit PCM mix formats with real-time multi-channel mono downmix.
/// - Output playback runs on an independent shared-mode `IAudioRenderClient` worker thread for click-free
///   TX sidetone and live RX Speaker Monitor pass-through.
/// - Registers an `IMMNotificationClient` callback to detect USB/3.5mm audio plug/unplug and default endpoint
///   changes so the UI can immediately re-evaluate the 5-tier priority auto-start chain.
class WasapiAudioHAL final : public hal::AudioHAL {
public:
    /// @brief Constructs the WASAPI HAL (COM endpoint notifications start when `start_device_change_monitoring` is called).
    WasapiAudioHAL();

    /// @brief Stops active capture/render streams and unregisters any active `IMMNotificationClient`.
    ~WasapiAudioHAL() override;

    WasapiAudioHAL(const WasapiAudioHAL&) = delete;
    WasapiAudioHAL& operator=(const WasapiAudioHAL&) = delete;

    /// @brief Enumerates active WASAPI capture endpoints as standard `hal::AudioDeviceInfo` records.
    /// @return Vector of discovered input endpoints.
    std::vector<hal::AudioDeviceInfo> list_input_devices() const override;

    /// @brief Enumerates active WASAPI capture endpoints with full 5-tier priority classification metadata.
    /// @return Vector of classified `WasapiDeviceDescriptor` entries sorted by discovery order.
    std::vector<WasapiDeviceDescriptor> list_classified_input_devices() const;

    /// @brief Selects the highest-priority capture endpoint following the strict 5-tier KiloCW chain:
    ///        1. KiloCW Audio Hub -> 2. 3rd-party radio interface -> 3. USB Audio -> 4. 3.5mm Line-In -> 5. Built-In Mic.
    /// @param devices Candidate endpoints from `list_classified_input_devices()`.
    /// @return Index into @p devices of the preferred endpoint, or `-1` if @p devices is empty.
    static int preferred_device_index(const std::vector<WasapiDeviceDescriptor>& devices);

    /// @brief Starts shared-mode WASAPI audio capture on the specified endpoint ID (or default capture endpoint if empty).
    /// @param device_id UTF-8 WASAPI endpoint ID from `list_input_devices()`, or empty / `"default"` for default mic.
    /// @param sample_rate Preferred sample rate hint (WASAPI shared mode uses the device's native mix sample rate).
    /// @param cb Real-time callback receiving downmixed mono Float32 RX samples and actual hardware sample rate.
    /// @return `true` if the capture thread initialized and started cleanly; `false` otherwise.
    bool start_input(const std::string& device_id, int sample_rate, InputCallback cb) override;

    /// @brief Cleanly stops the WASAPI capture thread and releases its `IAudioClient`.
    void stop_input() override;

    /// @brief Returns whether WASAPI shared-mode input capture is currently running.
    /// @return `true` while capture is active.
    bool is_input_running() const override;

    /// @brief Starts shared-mode WASAPI audio playback on the default render endpoint for sidetone & speaker monitoring.
    /// @param sample_rate Preferred sample rate hint (WASAPI shared mode uses the output device's native mix rate).
    /// @param cb Real-time render callback filling mono Float32 samples.
    /// @return `true` if the playback thread started cleanly; `false` otherwise.
    bool start_output(int sample_rate, OutputCallback cb) override;

    /// @brief Cleanly stops the WASAPI playback thread and releases its `IAudioClient`.
    void stop_output() override;

    /// @brief Returns whether WASAPI shared-mode output playback is currently running.
    /// @return `true` while output is active.
    bool is_output_running() const override;

    /// @brief Registers an `IMMNotificationClient` listener for live audio endpoint plug/unplug and default changes.
    /// @param on_change Callback invoked whenever Windows reports an audio endpoint state/addition/removal/default change.
    void start_device_change_monitoring(std::function<void()> on_change);

    /// @brief Unregisters the active `IMMNotificationClient` listener if registered.
    void stop_device_change_monitoring();

    /// @brief Returns the last diagnostic error string recorded by WASAPI initialization or streaming.
    /// @return Human-readable UTF-8 error message (empty if none).
    std::string last_error() const;

    /// @brief Returns the active capture stream's hardware mix sample rate in Hz (or 0 if stopped).
    /// @return Hardware capture sample rate in Hz.
    int active_input_sample_rate() const noexcept {
        return active_input_sr_.load(std::memory_order_relaxed);
    }

private:
    /// @brief Classifies a Windows audio endpoint friendly name into the 5-tier KiloCW priority hierarchy.
    static WasapiDeviceDescriptor classify_endpoint(const std::string& id,
                                                    const std::string& name,
                                                    bool is_default);

    /// @brief Records the latest WASAPI error message under `err_mu_`.
    void set_error(const std::string& msg);

    /// @brief Dedicated capture thread entry point running shared-mode `IAudioCaptureClient`.
    void capture_thread_main(std::string device_id, InputCallback cb, void* ready_event);

    /// @brief Dedicated playback thread entry point running shared-mode `IAudioRenderClient`.
    void render_thread_main(OutputCallback cb, void* ready_event);

    std::atomic<bool> input_running_{false};
    std::atomic<bool> input_stop_req_{false};
    std::atomic<bool> input_init_ok_{false};
    std::atomic<int> active_input_sr_{0};
    std::thread input_thread_;

    std::atomic<bool> output_running_{false};
    std::atomic<bool> output_stop_req_{false};
    std::atomic<bool> output_init_ok_{false};
    std::thread output_thread_;

    mutable std::mutex err_mu_;
    std::string last_error_;

    /// @brief Opaque pointer to the COM `IMMNotificationClient` / `IMMDeviceEnumerator` monitor state on Windows.
    struct NotifyState;
    NotifyState* notify_state_ = nullptr;
    std::mutex notify_mu_;
};

}  // namespace kilocw::windows_hal
