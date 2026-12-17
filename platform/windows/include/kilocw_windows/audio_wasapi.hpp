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

/// @brief Windows CoreAudio/WASAPI capture endpoint metadata with 5-tier priority routing fields.
struct WasapiDeviceDescriptor {
    /// @brief Cross-platform AudioDeviceInfo (id holds the WASAPI endpoint ID).
    hal::AudioDeviceInfo info;
    /// @brief 5-tier routing rank (1 = KiloCW Hub .. 5 = Built-in Mic, 6 = Unknown).
    int priority_rank = 6;
    /// @brief True for 3.5mm external line-in or TRRS headset jacks (Priority 4).
    bool is_external_line_in = false;
    /// @brief True for built-in internal microphones (Priority 5; speaker monitor defaults off).
    bool is_internal_mic = false;
    /// @brief Short uppercase badge shown beside the audio selector.
    std::string badge_label;
};

/// @brief Windows WASAPI AudioHAL using IMMDeviceEnumerator and shared-mode IAudioClient.
/// @details
/// - Capture runs on an MMCSS Pro Audio thread (IAudioCaptureClient), handling Float32 and
///   16/24/32-bit PCM mix formats with mono downmix.
/// - Playback runs on a separate shared-mode IAudioRenderClient thread for sidetone and RX monitor.
/// - An IMMNotificationClient listener reports plug/unplug and default endpoint changes.
class WasapiAudioHAL final : public hal::AudioHAL {
public:
    /// @brief Constructs an idle WASAPI HAL (endpoint notifications start via start_device_change_monitoring).
    WasapiAudioHAL();

    /// @brief Stops active streams and unregisters any active IMMNotificationClient.
    ~WasapiAudioHAL() override;

    WasapiAudioHAL(const WasapiAudioHAL&) = delete;
    WasapiAudioHAL& operator=(const WasapiAudioHAL&) = delete;

    /// @brief Enumerates active WASAPI capture endpoints.
    /// @return Discovered input endpoints.
    std::vector<hal::AudioDeviceInfo> list_input_devices() const override;

    /// @brief Enumerates active WASAPI capture endpoints with 5-tier priority metadata.
    /// @return Classified WasapiDeviceDescriptor entries in discovery order.
    std::vector<WasapiDeviceDescriptor> list_classified_input_devices() const;

    /// @brief Enumerates active WASAPI playback (render) endpoints for Monitor Output selection (speakers first).
    std::vector<hal::AudioDeviceInfo> list_output_devices() const override;

    /// @brief Sets the target WASAPI render endpoint ID used by subsequent `start_output()` calls.
    void set_output_device(const std::string& device_id) override;

    /// @brief Picks the highest-priority capture endpoint:
    ///        1. KiloCW Hub -> 2. 3rd-party rig interface -> 3. USB Audio -> 4. 3.5mm Line-In -> 5. Built-In Mic.
    /// @param devices Candidate endpoints from list_classified_input_devices().
    /// @return Index of the preferred endpoint in @p devices, or -1 if empty.
    static int preferred_device_index(const std::vector<WasapiDeviceDescriptor>& devices);

    /// @brief Starts shared-mode WASAPI capture on the given endpoint ID (or default endpoint if empty).
    /// @param device_id UTF-8 WASAPI endpoint ID, or empty / "default" for the default capture device.
    /// @param sample_rate Ignored in shared mode (WASAPI uses the endpoint's native mix rate).
    /// @param cb Real-time callback receiving downmixed mono Float32 samples and actual hardware rate.
    /// @return True if the capture thread initialized and started.
    bool start_input(const std::string& device_id, int sample_rate, InputCallback cb) override;

    /// @brief Stops the capture thread and releases its IAudioClient.
    void stop_input() override;

    /// @brief Returns whether WASAPI capture is running.
    /// @return True while capture is active.
    bool is_input_running() const override;

    /// @brief Starts shared-mode WASAPI playback on the default render endpoint.
    /// @param sample_rate Ignored in shared mode (uses the output device's native mix rate).
    /// @param cb Real-time callback filling mono Float32 samples.
    /// @return True if the playback thread started.
    bool start_output(int sample_rate, OutputCallback cb) override;

    /// @brief Stops the playback thread and releases its IAudioClient.
    void stop_output() override;

    /// @brief Returns whether WASAPI playback is running.
    /// @return True while playback is active.
    bool is_output_running() const override;

    /// @brief Registers an IMMNotificationClient listener for endpoint plug/unplug and default changes.
    /// @param on_change Callback fired on Windows audio endpoint notifications.
    void start_device_change_monitoring(std::function<void()> on_change);

    /// @brief Unregisters the IMMNotificationClient listener if active.
    void stop_device_change_monitoring();

    /// @brief Returns the last WASAPI error message.
    /// @return UTF-8 diagnostic string (empty if none).
    std::string last_error() const;

    /// @brief Returns the active capture stream's hardware mix sample rate in Hz (0 if stopped).
    /// @return Capture sample rate in Hz.
    int active_input_sample_rate() const noexcept {
        return active_input_sr_.load(std::memory_order_relaxed);
    }

private:
    /// @brief Classifies a Windows endpoint into the 5-tier KiloCW priority hierarchy.
    static WasapiDeviceDescriptor classify_endpoint(const std::string& id,
                                                    const std::string& name,
                                                    bool is_default);

    /// @brief Stores the latest WASAPI error under err_mu_.
    void set_error(const std::string& msg);

    /// @brief Capture thread entry point running shared-mode IAudioCaptureClient.
    void capture_thread_main(std::string device_id, InputCallback cb, void* ready_event);

    /// @brief Playback thread entry point running shared-mode IAudioRenderClient.
    void render_thread_main(OutputCallback cb, void* ready_event);

    std::atomic<bool> input_running_{false};
    std::atomic<bool> input_stop_req_{false};
    std::atomic<bool> input_init_ok_{false};
    std::atomic<int> active_input_sr_{0};
    std::thread input_thread_;

    std::atomic<bool> output_running_{false};
    std::atomic<bool> output_stop_req_{false};
    std::atomic<bool> output_init_ok_{false};
    std::string output_device_id_;
    mutable std::mutex output_dev_mu_;
    std::thread output_thread_;

    mutable std::mutex err_mu_;
    std::string last_error_;

    /// @brief Opaque pointer to the COM `IMMNotificationClient` / `IMMDeviceEnumerator` monitor state on Windows.
    struct NotifyState;
    NotifyState* notify_state_ = nullptr;
    std::mutex notify_mu_;
};

}  // namespace kilocw::windows_hal
