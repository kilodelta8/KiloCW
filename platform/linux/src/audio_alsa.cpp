//---------------------------------------------
// @file: platform/linux/src/audio_alsa.cpp
// @author: John Durham (KD8UFZ)
// @date: 2026-12-06
// @description: Linux ALSA (libasound2) audio capture and playback implementation for KiloCW.
// @license: SPDX-License-Identifier: GPL-3.0-or-later
//---------------------------------------------
// Copyright (c) 2026 John Durham (KD8UFZ)

#include "kilocw_linux/audio_alsa.hpp"

#include <algorithm>
#include <iostream>
#include <vector>

#if defined(KILOCW_HAS_ALSA)
#include <alsa/asoundlib.h>
#endif

namespace kilocw::linux_hal {

/// @brief Destructor ensuring both ALSA capture and playback threads are stopped and joined
///        before member destruction.
AlsaAudioHAL::~AlsaAudioHAL() {
    stop_input();
    stop_output();
}

/// @brief Enumerates ALSA PCM capture devices and classifies their physical transport type.
///
/// Always prepends the logical `"default"` ALSA capture endpoint. When compiled with
/// `KILOCW_HAS_ALSA`, queries `snd_device_name_hint(-1, "pcm", ...)` to discover additional
/// hardware/virtual capture PCMs, strips multi-line descriptions to their first line, and
/// classifies devices into Type A (3.5mm TRRS), Type B (USB Rig Audio), or Type C (KiloCW
/// TRS-USB hardware).
///
/// @return Vector of discovered AudioDeviceInfo entries.
std::vector<hal::AudioDeviceInfo> AlsaAudioHAL::list_input_devices() const {
    std::vector<hal::AudioDeviceInfo> devices;
    // Always expose ALSA's logical default capture endpoint as the primary entry
    devices.push_back({"default", "ALSA Default Capture", kDefaultSampleRate, true,
                       AudioSourceType::BuiltInTrrs, 0, 0, "Type A — Onboard 3.5mm TRRS"});

#if defined(KILOCW_HAS_ALSA)
    void** hints = nullptr;
    // Query ALSA PCM hints across all sound cards (-1)
    if (snd_device_name_hint(-1, "pcm", &hints) == 0 && hints != nullptr) {
        for (void** n = hints; *n != nullptr; ++n) {
            // Retrieve PCM identifier, human-readable description, and direction filter ("Input"/"Output"/NULL)
            char* name = snd_device_name_get_hint(*n, "NAME");
            char* desc = snd_device_name_get_hint(*n, "DESC");
            char* ioid = snd_device_name_get_hint(*n, "IOID");
            // NULL ioid indicates a duplex device supporting both capture and playback
            const bool is_input = (ioid == nullptr || std::string(ioid) == "Input");

            // Exclude non-input streams, the dummy "null" PCM, and duplicate "default" entries
            if (name != nullptr && is_input && std::string(name) != "null" && std::string(name) != "default") {
                std::string label = name;
                if (desc != nullptr) {
                    // Keep only the first line of ALSA's potentially multi-line description
                    std::string d(desc);
                    const auto nl = d.find('\n');
                    if (nl != std::string::npos) d = d.substr(0, nl);
                    label += " — " + d;
                }

                // Heuristically classify transport tier from PCM name/description strings
                AudioSourceType src_type = AudioSourceType::BuiltInTrrs;
                std::string transport = "Type A — 3.5mm TRRS";
                if (label.find("KiloCW") != std::string::npos || label.find("kilocw") != std::string::npos) {
                    // Proprietary KiloCW TRS-USB audio/keyer hub interface
                    src_type = AudioSourceType::KiloCwHardware;
                    transport = "Type C — KiloCW TRS-USB";
                } else if (label.find("USB") != std::string::npos || label.find("usb") != std::string::npos) {
                    // External USB transceiver sound card (e.g., Digirig, IC-7300, Signalink)
                    src_type = AudioSourceType::UsbAudio;
                    transport = "Type B — USB Rig Audio";
                }
                devices.push_back({name, label, kDefaultSampleRate, false, src_type, 0, 0, transport});
            }

            // Release heap strings allocated by snd_device_name_get_hint()
            if (name) std::free(name);
            if (desc) std::free(desc);
            if (ioid) std::free(ioid);
        }
        // Release the top-level hint array allocated by ALSA
        snd_device_name_free_hint(hints);
    }
#endif
    return devices;
}

/// @brief Opens an ALSA PCM capture stream and launches the real-time RX audio reader thread.
///
/// Configures mono 32-bit little-endian float PCM (`SND_PCM_FORMAT_FLOAT_LE`) with a 20 ms
/// target latency and soft resampling enabled. On the worker thread, reads 512-frame blocks
/// and automatically recovers from buffer overruns (`-EPIPE`) via `snd_pcm_prepare()`.
///
/// @param device_id ALSA PCM device name; falls back to `"default"` if empty.
/// @param sample_rate Requested sample rate in Hz (clamped to >= 8000 Hz).
/// @param cb Consumer callback receiving captured mono float samples.
/// @return True if the capture stream opened and the thread launched; false on failure or if
///         built without `KILOCW_HAS_ALSA`.
bool AlsaAudioHAL::start_input(const std::string& device_id, int sample_rate, InputCallback cb) {
    // Ensure any previous capture stream and thread are cleanly torn down first
    stop_input();
#if defined(KILOCW_HAS_ALSA)
    const std::string dev = device_id.empty() ? "default" : device_id;
    snd_pcm_t* pcm = nullptr;
    // Open ALSA capture handle in blocking mode (mode = 0)
    if (snd_pcm_open(&pcm, dev.c_str(), SND_PCM_STREAM_CAPTURE, 0) < 0) {
        return false;
    }

    // Clamp sample rate to a sane lower bound and configure 1-ch float32, 20 ms latency
    unsigned int rate = static_cast<unsigned int>(std::max(sample_rate, 8000));
    if (snd_pcm_set_params(pcm, SND_PCM_FORMAT_FLOAT_LE, SND_PCM_ACCESS_RW_INTERLEAVED,
                           1, rate, 1, 20000) < 0) {
        snd_pcm_close(pcm);
        return false;
    }

    // Spawn the dedicated ALSA capture loop; owns and closes `pcm` upon exit
    in_running_.store(true);
    in_thread_ = std::thread([this, pcm, rate, cb = std::move(cb)]() {
        constexpr size_t kFrames = 512;
        std::vector<float> buf(kFrames);
        while (in_running_.load()) {
            const snd_pcm_sframes_t got = snd_pcm_readi(pcm, buf.data(), kFrames);
            if (got == -EPIPE) {
                // Capture buffer overrun (XRUN): re-prepare the PCM state machine and retry
                snd_pcm_prepare(pcm);
                continue;
            }
            if (got > 0 && cb) {
                // Deliver valid captured frames to the DSP RX pipeline callback
                cb(buf.data(), static_cast<size_t>(got), static_cast<int>(rate));
            }
        }
        snd_pcm_close(pcm);
    });
    return true;
#else
    // Stub path when libasound2 was not detected at CMake configure time
    (void)device_id;
    (void)sample_rate;
    (void)cb;
    return false;
#endif
}

/// @brief Stops the ALSA capture loop and joins the capture worker thread if running.
void AlsaAudioHAL::stop_input() {
    in_running_.store(false);
    if (in_thread_.joinable()) {
        in_thread_.join();
    }
}

/// @brief Opens the default ALSA PCM playback stream and launches the CW sidetone/TX writer thread.
///
/// Configures mono 32-bit float PCM (`SND_PCM_FORMAT_FLOAT_LE`) with a 20 ms latency target
/// and writes 256-frame buffers for responsive low-latency sidetone rendering. Automatically
/// recovers from playback underruns (`-EPIPE`) using `snd_pcm_prepare()`.
///
/// @param sample_rate Requested playback sample rate in Hz (clamped to >= 8000 Hz).
/// @param cb Producer callback that fills the mono float output buffer.
/// @return True if playback started successfully; false on error or when `KILOCW_HAS_ALSA` is unset.
bool AlsaAudioHAL::start_output(int sample_rate, OutputCallback cb) {
    // Tear down any active playback stream before re-opening
    stop_output();
#if defined(KILOCW_HAS_ALSA)
    snd_pcm_t* pcm = nullptr;
    // Open the system default ALSA playback device in blocking mode
    if (snd_pcm_open(&pcm, "default", SND_PCM_STREAM_PLAYBACK, 0) < 0) {
        return false;
    }

    // Configure 1-channel 32-bit float interleaved playback with soft resampling and 20 ms latency
    unsigned int rate = static_cast<unsigned int>(std::max(sample_rate, 8000));
    if (snd_pcm_set_params(pcm, SND_PCM_FORMAT_FLOAT_LE, SND_PCM_ACCESS_RW_INTERLEAVED,
                           1, rate, 1, 20000) < 0) {
        snd_pcm_close(pcm);
        return false;
    }

    // Launch playback thread; owns and closes `pcm` when out_running_ becomes false
    out_running_.store(true);
    out_thread_ = std::thread([this, pcm, rate, cb = std::move(cb)]() {
        constexpr size_t kFrames = 256;
        std::vector<float> buf(kFrames, 0.0f);
        while (out_running_.load()) {
            if (cb) {
                // Render the next block of sidetone or test-signal audio into buf
                cb(buf.data(), kFrames, static_cast<int>(rate));
            }
            const snd_pcm_sframes_t wrote = snd_pcm_writei(pcm, buf.data(), kFrames);
            if (wrote == -EPIPE) {
                // Playback buffer underrun (XRUN): reset PCM state so subsequent writes succeed
                snd_pcm_prepare(pcm);
            }
        }
        snd_pcm_close(pcm);
    });
    return true;
#else
    // Stub path when libasound2 was not linked
    (void)sample_rate;
    (void)cb;
    return false;
#endif
}

/// @brief Stops the ALSA playback loop and joins the playback worker thread if running.
void AlsaAudioHAL::stop_output() {
    out_running_.store(false);
    if (out_thread_.joinable()) {
        out_thread_.join();
    }
}

}  // namespace kilocw::linux_hal
