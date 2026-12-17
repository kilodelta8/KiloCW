//---------------------------------------------
// @file: core/include/kilocw/keyer/keyer_hal.hpp
// @author: John Durham (KD8UFZ)
// @date: 2026-12-06
// @description: Abstract Hardware Abstraction Layer (HAL) interfaces for platform audio I/O, CW keyer drivers, and future CAT radio polling.
// @license: SPDX-License-Identifier: GPL-3.0-or-later
//---------------------------------------------

#pragma once

#include <cstddef>
#include <functional>
#include <string>
#include <vector>

#include "kilocw/types.hpp"

namespace kilocw::hal {

/// @brief Metadata descriptor for a platform audio input capture device.
/// @details Populated by OS-specific `AudioHAL` implementations (CoreAudio on macOS,
/// ALSA / PulseAudio / PipeWire on Linux) to support smart source classification and
/// automatic pairing with USB hardware keyers.
struct AudioDeviceInfo {
    /// @brief Platform-unique device identifier used to open the capture stream.
    std::string id;
    /// @brief Human-readable device name presented in the audio input picker.
    std::string name;
    /// @brief Nominal hardware sample rate reported by the OS audio subsystem in Hertz.
    int default_sample_rate = kDefaultSampleRate;
    /// @brief True if this device is currently the OS default audio capture source.
    bool is_default = false;
    /// @brief Priority routing classification (TRRS, generic USB, KiloCW hub, third-party radio).
    AudioSourceType source_type = AudioSourceType::Unknown;
    /// @brief USB Vendor ID if the capture device is USB-attached (0 otherwise).
    uint16_t usb_vid = 0;
    /// @brief USB Product ID if the capture device is USB-attached (0 otherwise).
    uint16_t usb_pid = 0;
    /// @brief Descriptive transport label (e.g. `"USB"`, `"Built-in"`, `"Aggregate"`).
    std::string transport_label;
};

/// @brief Abstract Audio Hardware Abstraction Layer implemented per operating system.
/// @details Provides uniform enumeration and callback-driven full-duplex PCM float streaming
/// across macOS CoreAudio and Linux ALSA / PulseAudio / PipeWire backends.
class AudioHAL {
public:
    /// @brief Real-time audio capture callback invoked with mono float RX samples.
    using InputCallback = std::function<void(const float* samples, size_t count, int sample_rate)>;

    /// @brief Real-time audio playback callback invoked to render mono float TX sidetone / monitor samples.
    using OutputCallback = std::function<void(float* samples, size_t count, int sample_rate)>;

    /// @brief Virtual destructor for polymorphic cleanup of platform audio backends.
    virtual ~AudioHAL() = default;

    /// @brief Enumerates all available audio capture devices with transport and priority classification.
    /// @return Vector of discovered `AudioDeviceInfo` descriptors.
    virtual std::vector<AudioDeviceInfo> list_input_devices() const = 0;

    /// @brief Enumerates available audio output devices for Monitor Output selection (defaults to `"default"`).
    virtual std::vector<AudioDeviceInfo> list_output_devices() const {
        AudioDeviceInfo def{};
        def.id = "default";
        def.name = "Default Speakers";
        def.is_default = true;
        return {def};
    }

    /// @brief Sets the target output device ID used by subsequent `start_output()` calls (empty or `"default"` uses OS default).
    virtual void set_output_device(const std::string& /*device_id*/) {}

    /// @brief Starts audio capture on the specified input device.
    /// @param device_id Platform device identifier from `list_input_devices()` (or empty for system default).
    /// @param sample_rate Requested capture sample rate in Hertz.
    /// @param cb Real-time callback invoked with captured mono float buffers.
    /// @return `true` if capture started successfully; `false` on device or driver error.
    virtual bool start_input(const std::string& device_id, int sample_rate, InputCallback cb) = 0;

    /// @brief Stops the active audio capture stream if running.
    virtual void stop_input() = 0;

    /// @brief Returns whether the audio input capture stream is currently active.
    /// @return `true` if input streaming is running; `false` otherwise.
    virtual bool is_input_running() const = 0;

    /// @brief Starts audio playback on the default output device for TX sidetone and speaker monitoring.
    /// @param sample_rate Requested output sample rate in Hertz.
    /// @param cb Real-time callback invoked to fill mono float output buffers.
    /// @return `true` if output playback started successfully; `false` on driver error.
    virtual bool start_output(int sample_rate, OutputCallback cb) = 0;

    /// @brief Stops the active audio output stream if running.
    virtual void stop_output() = 0;

    /// @brief Returns whether the audio output playback stream is currently active.
    /// @return `true` if output streaming is running; `false` otherwise.
    virtual bool is_output_running() const = 0;
};

/// @brief Abstract CW Keyer Hardware Abstraction Layer.
/// @details Unifies built-in software sidetone generation (`SidetoneKeyer`) and external USB
/// hardware keying drivers (`SerialKeyer` supporting KiloCW Native, K1EL WinKeyer, and DTR/RTS)
/// behind a minimal low-latency straight-key edge interface.
class KeyerDriver {
public:
    /// @brief Virtual destructor for polymorphic cleanup and key-up teardown.
    virtual ~KeyerDriver() = default;

    /// @brief Returns a human-readable driver name for diagnostics and UI status display.
    /// @return Null-terminated static driver name string.
    virtual const char* name() const noexcept = 0;

    /// @brief Opens and initializes the underlying keyer target (e.g., serial device path).
    /// @param target Device path or driver-specific target identifier.
    /// @return `true` if the keyer opened successfully; `false` on error.
    virtual bool open(const std::string& target) = 0;

    /// @brief Safely releases key-down and closes the keyer device handle.
    virtual void close() = 0;

    /// @brief Returns whether the keyer driver is currently open and ready to key.
    /// @return `true` if open; `false` otherwise.
    virtual bool is_open() const noexcept = 0;

    /// @brief Asserts key-down (`true`) or key-up (`false`).
    /// @note Must be low-latency and idempotent / safe to call repeatedly from real-time paths.
    /// @param down Desired straight-key state (`true` = key closed / transmitting, `false` = key open).
    virtual void set_key_down(bool down) = 0;

    /// @brief Optional speed notification forwarded to intelligent microcontroller keyers (e.g. WinKeyer, KiloCW Hub).
    /// @param wpm Active transmit speed in words per minute.
    virtual void set_wpm(float wpm) {
        (void)wpm;
    }

    /// @brief Immediately forces a safe key-up abort and clears any hardware transmit buffers.
    virtual void abort() {
        set_key_down(false);
    }
};

/// @brief Clean HAL hook prepared for future CAT serial transceiver frequency and mode polling.
/// @details Decouples core engine logging and band tracking from vendor-specific rig control
/// protocols (e.g., CI-V, Kenwood/Elecraft, Yaesu, Hamlib).
class CatRadioHAL {
public:
    /// @brief Virtual destructor for polymorphic CAT transceiver implementations.
    virtual ~CatRadioHAL() = default;

    /// @brief Returns whether a CAT control link to the transceiver is currently established.
    /// @return `true` if connected; `false` otherwise.
    virtual bool is_connected() const noexcept = 0;

    /// @brief Polls the transceiver's active VFO operating frequency in megahertz.
    /// @param[out] out_freq_mhz Receives the polled frequency in MHz upon success.
    /// @return `true` if frequency polling succeeded; `false` otherwise.
    virtual bool poll_frequency_mhz(double& out_freq_mhz) = 0;

    /// @brief Polls the transceiver's active operating mode (e.g., `"CW"`, `"CW-R"`).
    /// @param[out] out_mode Receives the polled mode string upon success.
    /// @return `true` if mode polling succeeded; `false` otherwise.
    virtual bool poll_mode(std::string& out_mode) = 0;
};

}  // namespace kilocw::hal
