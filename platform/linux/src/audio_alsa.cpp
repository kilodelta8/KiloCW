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

/// @brief Stops and joins capture and playback threads before teardown.
AlsaAudioHAL::~AlsaAudioHAL() {
    stop_input();
    stop_output();
}

/// @brief Enumerates ALSA PCM capture devices and classifies their transport type.
///
/// Prepends the logical "default" PCM, then queries snd_device_name_hint(-1, "pcm", ...)
/// when KILOCW_HAS_ALSA is set.
///
/// @return Discovered AudioDeviceInfo entries.
std::vector<hal::AudioDeviceInfo> AlsaAudioHAL::list_input_devices() const {
    std::vector<hal::AudioDeviceInfo> devices;
    devices.push_back({"default", "ALSA Default Capture", kDefaultSampleRate, true,
                       AudioSourceType::BuiltInTrrs, 0, 0, "Type A — Onboard 3.5mm TRRS"});

#if defined(KILOCW_HAS_ALSA)
    void** hints = nullptr;
    // card = -1 queries PCM hints across all sound cards.
    if (snd_device_name_hint(-1, "pcm", &hints) == 0 && hints != nullptr) {
        for (void** n = hints; *n != nullptr; ++n) {
            char* name = snd_device_name_get_hint(*n, "NAME");
            char* desc = snd_device_name_get_hint(*n, "DESC");
            char* ioid = snd_device_name_get_hint(*n, "IOID");
            // NULL IOID means duplex (both capture and playback).
            const bool is_input = (ioid == nullptr || std::string(ioid) == "Input");

            if (name != nullptr && is_input && std::string(name) != "null" && std::string(name) != "default") {
                std::string label = name;
                if (desc != nullptr) {
                    // ALSA DESC can span multiple lines; keep only the first line.
                    std::string d(desc);
                    const auto nl = d.find('\n');
                    if (nl != std::string::npos) d = d.substr(0, nl);
                    label += " — " + d;
                }

                AudioSourceType src_type = AudioSourceType::BuiltInTrrs;
                std::string transport = "Type A — 3.5mm TRRS";
                if (label.find("KiloCW") != std::string::npos || label.find("kilocw") != std::string::npos) {
                    src_type = AudioSourceType::KiloCwHardware;
                    transport = "Type C — KiloCW TRS-USB";
                } else if (label.find("USB") != std::string::npos || label.find("usb") != std::string::npos) {
                    src_type = AudioSourceType::UsbAudio;
                    transport = "Type B — USB Rig Audio";
                }
                devices.push_back({name, label, kDefaultSampleRate, false, src_type, 0, 0, transport});
            }

            if (name) std::free(name);
            if (desc) std::free(desc);
            if (ioid) std::free(ioid);
        }
        snd_device_name_free_hint(hints);
    }
#endif
    return devices;
}

/// @brief Opens an ALSA PCM capture stream and starts the RX reader thread.
///
/// Uses mono float32 PCM (SND_PCM_FORMAT_FLOAT_LE), 20 ms latency, soft resampling,
/// and 512-frame reads with -EPIPE XRUN recovery via snd_pcm_prepare().
///
/// @param device_id ALSA PCM name ("default" if empty).
/// @param sample_rate Requested sample rate in Hz (clamped to >= 8000).
/// @param cb Invoked with captured mono float samples.
/// @return True if the stream opened and the thread started.
bool AlsaAudioHAL::start_input(const std::string& device_id, int sample_rate, InputCallback cb) {
    stop_input();
#if defined(KILOCW_HAS_ALSA)
    const std::string dev = device_id.empty() ? "default" : device_id;
    snd_pcm_t* pcm = nullptr;
    // mode = 0 opens in blocking mode.
    if (snd_pcm_open(&pcm, dev.c_str(), SND_PCM_STREAM_CAPTURE, 0) < 0) {
        return false;
    }

    // Mono float32, soft resampling enabled, 20 ms target latency.
    unsigned int rate = static_cast<unsigned int>(std::max(sample_rate, 8000));
    if (snd_pcm_set_params(pcm, SND_PCM_FORMAT_FLOAT_LE, SND_PCM_ACCESS_RW_INTERLEAVED,
                           1, rate, 1, 20000) < 0) {
        snd_pcm_close(pcm);
        return false;
    }

    // Worker thread owns pcm and closes it on exit.
    in_running_.store(true);
    in_thread_ = std::thread([this, pcm, rate, cb = std::move(cb)]() {
        constexpr size_t kFrames = 512;
        std::vector<float> buf(kFrames);
        while (in_running_.load()) {
            const snd_pcm_sframes_t got = snd_pcm_readi(pcm, buf.data(), kFrames);
            if (got == -EPIPE) {
                // Capture overrun (XRUN): PCM stays in XRUN state until re-prepared.
                snd_pcm_prepare(pcm);
                continue;
            }
            if (got > 0 && cb) {
                cb(buf.data(), static_cast<size_t>(got), static_cast<int>(rate));
            }
        }
        snd_pcm_close(pcm);
    });
    return true;
#else
    (void)device_id;
    (void)sample_rate;
    (void)cb;
    return false;
#endif
}

/// @brief Stops and joins the ALSA capture thread.
void AlsaAudioHAL::stop_input() {
    in_running_.store(false);
    if (in_thread_.joinable()) {
        in_thread_.join();
    }
}

/// @brief Enumerates ALSA PCM playback devices for Monitor Output selection.
std::vector<hal::AudioDeviceInfo> AlsaAudioHAL::list_output_devices() const {
    std::vector<hal::AudioDeviceInfo> devs;
    hal::AudioDeviceInfo def{};
    def.id = "default";
    def.name = "Default Speakers (ALSA)";
    def.default_sample_rate = kDefaultSampleRate;
    def.is_default = true;
    devs.push_back(def);

#if defined(KILOCW_HAS_ALSA)
    void** hints = nullptr;
    if (snd_device_name_hint(-1, "pcm", &hints) == 0 && hints != nullptr) {
        for (void** n = hints; *n != nullptr; ++n) {
            char* name = snd_device_name_get_hint(*n, "NAME");
            char* desc = snd_device_name_get_hint(*n, "DESC");
            char* ioid = snd_device_name_get_hint(*n, "IOID");
            const bool is_playback = (ioid == nullptr || std::string(ioid) == "Output");
            if (name != nullptr && is_playback && std::string(name) != "default" && std::string(name) != "null") {
                hal::AudioDeviceInfo info{};
                info.id = name;
                info.name = desc ? std::string(name) + " — " + desc : std::string(name);
                for (char& c : info.name) {
                    if (c == '\n') c = ' ';
                }
                info.default_sample_rate = kDefaultSampleRate;
                devs.push_back(std::move(info));
            }
            if (name) std::free(name);
            if (desc) std::free(desc);
            if (ioid) std::free(ioid);
        }
        snd_device_name_free_hint(hints);
    }
#endif
    return devs;
}

/// @brief Opens the selected ALSA PCM playback stream and starts the sidetone/TX thread.
///
/// Uses mono float32 PCM, 20 ms latency, and 256-frame writes with -EPIPE XRUN recovery.
///
/// @param sample_rate Requested sample rate in Hz (clamped to >= 8000).
/// @param cb Fills the mono float output buffer.
/// @return True if playback started.
bool AlsaAudioHAL::start_output(int sample_rate, OutputCallback cb) {
    stop_output();
#if defined(KILOCW_HAS_ALSA)
    snd_pcm_t* pcm = nullptr;
    const std::string dev = output_device_id_.empty() ? "default" : output_device_id_;
    if (snd_pcm_open(&pcm, dev.c_str(), SND_PCM_STREAM_PLAYBACK, 0) < 0) {
        if (dev == "default" || snd_pcm_open(&pcm, "default", SND_PCM_STREAM_PLAYBACK, 0) < 0) {
            return false;
        }
    }

    // Mono float32, soft resampling enabled, 20 ms target latency.
    unsigned int rate = static_cast<unsigned int>(std::max(sample_rate, 8000));
    if (snd_pcm_set_params(pcm, SND_PCM_FORMAT_FLOAT_LE, SND_PCM_ACCESS_RW_INTERLEAVED,
                           1, rate, 1, 20000) < 0) {
        snd_pcm_close(pcm);
        return false;
    }

    // Worker thread owns pcm and closes it on exit.
    out_running_.store(true);
    out_thread_ = std::thread([this, pcm, rate, cb = std::move(cb)]() {
        constexpr size_t kFrames = 256;
        std::vector<float> buf(kFrames, 0.0f);
        while (out_running_.load()) {
            if (cb) {
                cb(buf.data(), kFrames, static_cast<int>(rate));
            }
            const snd_pcm_sframes_t wrote = snd_pcm_writei(pcm, buf.data(), kFrames);
            if (wrote == -EPIPE) {
                // Playback underrun (XRUN): re-prepare PCM before the next write.
                snd_pcm_prepare(pcm);
            }
        }
        snd_pcm_close(pcm);
    });
    return true;
#else
    (void)sample_rate;
    (void)cb;
    return false;
#endif
}

/// @brief Stops and joins the ALSA playback thread.
void AlsaAudioHAL::stop_output() {
    out_running_.store(false);
    if (out_thread_.joinable()) {
        out_thread_.join();
    }
}

}  // namespace kilocw::linux_hal
