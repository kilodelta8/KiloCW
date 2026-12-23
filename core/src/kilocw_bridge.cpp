//---------------------------------------------
// @file: core/src/kilocw_bridge.cpp
// @author: John Durham (KD8UFZ)
// @date: 2026-12-06
// @description: C ABI bridge exposing KiloCWEngine to Swift/macOS, Windows, and other foreign-language UI frontends.
// @license: SPDX-License-Identifier: GPL-3.0-or-later
//---------------------------------------------

#include "kilocw/kilocw_bridge.h"

#include <algorithm>
#include <cstring>
#include <memory>

#include "kilocw/adif/adif_logger.hpp"
#include "kilocw/engine.hpp"

/// @brief Opaque C handle wrapper owning a heap-allocated C++ KiloCWEngine instance.
struct KiloCWEngineHandle {
    std::unique_ptr<kilocw::KiloCWEngine> engine;
};

namespace {

/// @brief Safely copies a `std::string` into a fixed-size C buffer with guaranteed NUL termination.
/// @param src Source C++ string.
/// @param dst Destination C character buffer (ignored if null or `dst_size == 0`).
/// @param dst_size Total capacity of @p dst in bytes including the terminating NUL byte.
void copy_str(const std::string& src, char* dst, size_t dst_size) {
    if (dst == nullptr || dst_size == 0) {
        return;
    }
    // Truncate cleanly to dst_size - 1 bytes so dst[n] = '\0' never overflows.
    const size_t n = std::min(src.size(), dst_size - 1);
    if (n > 0) {
        std::memcpy(dst, src.data(), n);
    }
    dst[n] = '\0';
}

/// @brief Converts a nullable C string pointer into a `std::string`.
/// @param s Possibly-null NUL-terminated C string.
/// @return Constructed `std::string`, or empty string when @p s is null.
std::string safe_str(const char* s) {
    return (s != nullptr) ? std::string(s) : std::string();
}

}  // namespace

extern "C" {

/// @brief Allocates and initializes a new KiloCWEngine instance behind an opaque C handle.
/// @param sample_rate Initial audio sample rate in Hz (falls back to `kDefaultSampleRate` if `<= 0`).
/// @return Newly allocated handle that must be released with `kilocw_destroy()`.
KiloCWEngineHandle* kilocw_create(int32_t sample_rate) {
    auto* handle = new KiloCWEngineHandle();
    handle->engine = std::make_unique<kilocw::KiloCWEngine>(sample_rate > 0 ? sample_rate : kilocw::kDefaultSampleRate);
    return handle;
}

/// @brief Destroys a KiloCWEngineHandle and frees its underlying C++ engine.
/// @param handle Engine handle previously returned by `kilocw_create()` (safe to pass nullptr).
void kilocw_destroy(KiloCWEngineHandle* handle) {
    delete handle;
}

/// @brief Updates the RX audio sample rate of the engine.
/// @param handle Engine handle.
/// @param sample_rate New audio sample rate in Hz.
void kilocw_set_sample_rate(KiloCWEngineHandle* handle, int32_t sample_rate) {
    if (handle && handle->engine) {
        handle->engine->set_sample_rate(sample_rate);
    }
}

/// @brief Feeds live RX float32 PCM samples from the host audio input callback into the engine.
/// @param handle Engine handle.
/// @param samples Pointer to mono float32 sample array.
/// @param count Number of samples in @p samples.
void kilocw_process_rx_audio(KiloCWEngineHandle* handle, const float* samples, size_t count) {
    if (handle && handle->engine && samples && count > 0) {
        handle->engine->process_rx_audio(samples, count);
    }
}

/// @brief Enables or disables the built-in synthetic CW test signal generator.
/// @param handle Engine handle.
/// @param enabled True to enable internal test CW; false for live audio input.
void kilocw_set_test_signal_enabled(KiloCWEngineHandle* handle, bool enabled) {
    if (handle && handle->engine) {
        handle->engine->set_test_signal_enabled(enabled);
    }
}

/// @brief Queries whether the synthetic CW test signal generator is currently enabled.
/// @param handle Engine handle.
/// @return True if test signal mode is active; false otherwise or on null handle.
bool kilocw_is_test_signal_enabled(const KiloCWEngineHandle* handle) {
    return (handle && handle->engine) ? handle->engine->is_test_signal_enabled() : false;
}

/// @brief Configures the synthetic CW test signal pitch, speed, and looping message text.
/// @param handle Engine handle.
/// @param freq_hz CW tone pitch in Hz.
/// @param wpm Morse speed in WPM.
/// @param message NUL-terminated message string (null uses default CQ message).
void kilocw_configure_test_signal(KiloCWEngineHandle* handle,
                                  float freq_hz,
                                  float wpm,
                                  const char* message) {
    if (handle && handle->engine) {
        handle->engine->configure_test_signal(freq_hz, wpm, safe_str(message));
    }
}

/// @brief Drains up to @p max_rows pending waterfall rows into a contiguous flat float buffer.
/// @param handle Engine handle.
/// @param out_bins Destination buffer sized at least `max_rows * KILOCW_WATERFALL_BINS` floats.
/// @param max_rows Maximum number of rows to copy (copies the most recent rows if more are queued).
/// @return Number of waterfall rows written to @p out_bins.
size_t kilocw_drain_waterfall_rows(KiloCWEngineHandle* handle, float* out_bins, size_t max_rows) {
    if (!handle || !handle->engine || !out_bins || max_rows == 0) {
        return 0;
    }
    const auto rows = handle->engine->drain_waterfall_rows();
    // If more rows accumulated than caller capacity, copy the newest tail rows so the waterfall stays current.
    const size_t n = std::min(rows.size(), max_rows);
    const size_t start = rows.size() - n;
    for (size_t i = 0; i < n; ++i) {
        std::memcpy(out_bins + i * KILOCW_WATERFALL_BINS,
                    rows[start + i].data(),
                    KILOCW_WATERFALL_BINS * sizeof(float));
    }
    return n;
}

/// @brief Drains newly decoded RX text into a caller-provided NUL-terminated buffer.
/// @param handle Engine handle.
/// @param out_buf Destination C string buffer.
/// @param buf_size Capacity of @p out_buf in bytes.
/// @return Number of text bytes written (excluding the terminating NUL).
size_t kilocw_drain_rx_text(KiloCWEngineHandle* handle, char* out_buf, size_t buf_size) {
    if (!handle || !handle->engine || !out_buf || buf_size == 0) {
        return 0;
    }
    const std::string text = handle->engine->drain_rx_text();
    const size_t n = std::min(text.size(), buf_size - 1);
    if (n > 0) {
        std::memcpy(out_buf, text.data(), n);
    }
    out_buf[n] = '\0';
    return n;
}

/// @brief Clears any buffered unread decoded RX text.
/// @param handle Engine handle.
void kilocw_clear_rx(KiloCWEngineHandle* handle) {
    if (handle && handle->engine) {
        handle->engine->clear_rx();
    }
}

/// @brief Sets the RX CW decoder lock pitch frequency in Hz.
/// @param handle Engine handle.
/// @param freq_hz Desired audio tone pitch in Hz.
void kilocw_set_lock_frequency(KiloCWEngineHandle* handle, float freq_hz) {
    if (handle && handle->engine) {
        handle->engine->set_lock_frequency(freq_hz);
    }
}

/// @brief Returns the current RX CW decoder lock pitch frequency in Hz.
/// @param handle Engine handle.
/// @return Locked tone pitch in Hz (or default sidetone Hz on null handle).
float kilocw_get_lock_frequency(const KiloCWEngineHandle* handle) {
    return (handle && handle->engine) ? handle->engine->lock_frequency() : kilocw::kDefaultSidetoneHz;
}

/// @brief Nudges the RX CW decoder lock pitch by a signed delta in Hz.
/// @param handle Engine handle.
/// @param delta_hz Frequency offset in Hz.
void kilocw_nudge_lock_frequency(KiloCWEngineHandle* handle, float delta_hz) {
    if (handle && handle->engine) {
        handle->engine->nudge_lock_frequency(delta_hz);
    }
}

/// @brief Sets the narrowband CW filter passband width in Hz (`50..750 Hz`).
void kilocw_set_filter_bandwidth_hz(KiloCWEngineHandle* handle, float bw_hz) {
    if (handle && handle->engine) {
        handle->engine->set_filter_bandwidth_hz(bw_hz);
    }
}

/// @brief Returns the active narrowband CW filter passband width in Hz.
float kilocw_get_filter_bandwidth_hz(const KiloCWEngineHandle* handle) {
    return (handle && handle->engine) ? handle->engine->filter_bandwidth_hz() : 200.0f;
}

/// @brief Snaps the RX lock pitch dead-on to the nearest identifiable CW signal peak relative to the cursor.
bool kilocw_snap_to_nearest_signal(KiloCWEngineHandle* handle, float* out_snapped_hz) {
    if (!handle || !handle->engine) {
        return false;
    }
    float snapped = 0.0f;
    const bool ok = handle->engine->snap_to_nearest_signal(snapped);
    if (ok && out_snapped_hz) {
        *out_snapped_hz = snapped;
    }
    return ok;
}

/// @brief Sets the RX CW decoder squelch SNR threshold in dB.
/// @param handle Engine handle.
/// @param snr_db Minimum SNR in dB.
void kilocw_set_squelch_db(KiloCWEngineHandle* handle, float snr_db) {
    if (handle && handle->engine) {
        handle->engine->set_squelch_db(snr_db);
    }
}

/// @brief Returns the active RX CW decoder squelch SNR threshold in dB.
/// @param handle Engine handle.
/// @return Squelch threshold in dB (defaults to `14.5f` on null handle).
float kilocw_get_squelch_db(const KiloCWEngineHandle* handle) {
    return (handle && handle->engine) ? handle->engine->squelch_db() : 14.5f;
}

/// @brief Sets the active transceiver operating frequency string in MHz for chat/QSO tagging.
/// @param handle Engine handle.
/// @param freq_mhz NUL-terminated frequency string in MHz.
void kilocw_set_operating_freq_mhz(KiloCWEngineHandle* handle, const char* freq_mhz) {
    if (handle && handle->engine && freq_mhz) {
        handle->engine->set_operating_freq_mhz(freq_mhz);
    }
}

/// @brief Marshals the latest RX AudioMetrics snapshot into a C-compatible POD struct.
/// @param handle Engine handle.
/// @return Populated KiloCWAudioMetrics struct (zeroed on null handle).
KiloCWAudioMetrics kilocw_get_audio_metrics(const KiloCWEngineHandle* handle) {
    KiloCWAudioMetrics out{};
    if (handle && handle->engine) {
        const auto m = handle->engine->audio_metrics();
        out.rms = m.rms;
        out.peak = m.peak;
        out.rms_db = m.rms_db;
        out.peak_db = m.peak_db;
        out.clipping = m.clipping;
    }
    return out;
}

/// @brief Marshals the latest RX DecoderTelemetry snapshot into a C-compatible POD struct.
/// @param handle Engine handle.
/// @return Populated KiloCWDecoderTelemetry struct (zeroed on null handle).
KiloCWDecoderTelemetry kilocw_get_telemetry(const KiloCWEngineHandle* handle) {
    KiloCWDecoderTelemetry out{};
    if (handle && handle->engine) {
        const auto t = handle->engine->telemetry();
        out.locked_freq_hz = t.locked_freq_hz;
        out.estimated_wpm = t.estimated_wpm;
        out.snr_db = t.snr_db;
        out.signal_level = t.signal_level;
        out.noise_floor = t.noise_floor;
        out.threshold = t.threshold;
        out.key_down = t.key_down;
        out.signal_locked = t.signal_locked;
    }
    return out;
}

// --- Ephemeral Chat Transcript ---

/// @brief Copies up to @p max_msgs most-recent session chat bubbles into a C array.
/// @param handle Engine handle.
/// @param out_msgs Destination array of KiloCWChatMessage structs.
/// @param max_msgs Capacity of @p out_msgs.
/// @return Number of chat bubbles written.
size_t kilocw_get_chat_messages(const KiloCWEngineHandle* handle,
                                KiloCWChatMessage* out_msgs,
                                size_t max_msgs) {
    if (!handle || !handle->engine || !out_msgs || max_msgs == 0) {
        return 0;
    }
    const auto msgs = handle->engine->chat_snapshot();
    // Copy the newest tail window when the transcript exceeds caller buffer capacity.
    const size_t n = std::min(msgs.size(), max_msgs);
    const size_t start = msgs.size() - n;
    for (size_t i = 0; i < n; ++i) {
        const auto& src = msgs[start + i];
        out_msgs[i].id = src.id;
        out_msgs[i].direction = static_cast<int32_t>(src.direction);
        copy_str(src.utc_time, out_msgs[i].utc_time, sizeof(out_msgs[i].utc_time));
        copy_str(src.freq_mhz, out_msgs[i].freq_mhz, sizeof(out_msgs[i].freq_mhz));
        copy_str(src.band, out_msgs[i].band, sizeof(out_msgs[i].band));
        copy_str(src.text, out_msgs[i].text, sizeof(out_msgs[i].text));
    }
    return n;
}

/// @brief Copies up to @p max_msgs visible session chat bubbles into a C array.
size_t kilocw_get_visible_chat_messages(const KiloCWEngineHandle* handle,
                                        KiloCWChatMessage* out_msgs,
                                        size_t max_msgs) {
    if (!handle || !handle->engine || !out_msgs || max_msgs == 0) {
        return 0;
    }
    const auto msgs = handle->engine->visible_chat_snapshot();
    const size_t n = std::min(msgs.size(), max_msgs);
    const size_t start = msgs.size() - n;
    for (size_t i = 0; i < n; ++i) {
        const auto& src = msgs[start + i];
        out_msgs[i].id = src.id;
        out_msgs[i].direction = static_cast<int32_t>(src.direction);
        copy_str(src.utc_time, out_msgs[i].utc_time, sizeof(out_msgs[i].utc_time));
        copy_str(src.freq_mhz, out_msgs[i].freq_mhz, sizeof(out_msgs[i].freq_mhz));
        copy_str(src.band, out_msgs[i].band, sizeof(out_msgs[i].band));
        copy_str(src.text, out_msgs[i].text, sizeof(out_msgs[i].text));
    }
    return n;
}

/// @brief Clears only the visible chat viewport while keeping underlying session history in RAM.
void kilocw_clear_visible_chat(KiloCWEngineHandle* handle) {
    if (handle && handle->engine) {
        handle->engine->clear_visible_chat();
    }
}

/// @brief Permanently clears the ephemeral session chat transcript and raw RX text buffer.
/// @param handle Engine handle.
void kilocw_clear_chat(KiloCWEngineHandle* handle) {
    if (handle && handle->engine) {
        handle->engine->clear_chat();
    }
}

/// @brief Copies formatted ADIF `<NOTES>` text for the active QSO into a caller buffer.
/// @param handle Engine handle.
/// @param out_buf Destination C string buffer.
/// @param buf_size Capacity of @p out_buf in bytes.
/// @return Number of bytes written excluding the NUL terminator.
size_t kilocw_get_active_qso_notes(const KiloCWEngineHandle* handle,
                                   char* out_buf,
                                   size_t buf_size) {
    if (!handle || !handle->engine || !out_buf || buf_size == 0) {
        return 0;
    }
    const std::string notes = handle->engine->active_qso_chat_notes();
    copy_str(notes, out_buf, buf_size);
    return std::min(notes.size(), buf_size - 1);
}

// --- TX & Keyer Registry + Presence Gate ---

/// @brief Sets the TX send mode (`0` = SendOnEnter, `1` = SendAsYouType).
/// @param handle Engine handle.
/// @param mode Integer mode code mapped to `kilocw::TxSendMode`.
void kilocw_set_tx_mode(KiloCWEngineHandle* handle, int32_t mode) {
    if (handle && handle->engine) {
        handle->engine->set_tx_mode(mode == 1 ? kilocw::TxSendMode::SendAsYouType
                                              : kilocw::TxSendMode::SendOnEnter);
    }
}

/// @brief Returns the active TX send mode as an integer code (`0` = SendOnEnter, `1` = SendAsYouType).
/// @param handle Engine handle.
/// @return Integer mode value (0 on null handle).
int32_t kilocw_get_tx_mode(const KiloCWEngineHandle* handle) {
    if (!handle || !handle->engine) {
        return 0;
    }
    return static_cast<int32_t>(handle->engine->tx_mode());
}

/// @brief Sets the transmit Morse speed in WPM.
/// @param handle Engine handle.
/// @param wpm Desired transmit speed in WPM.
void kilocw_set_tx_wpm(KiloCWEngineHandle* handle, float wpm) {
    if (handle && handle->engine) {
        handle->engine->set_tx_wpm(wpm);
    }
}

/// @brief Returns the current transmit Morse speed in WPM.
/// @param handle Engine handle.
/// @return Transmit speed in WPM (or `kDefaultTxWpm` on null handle).
float kilocw_get_tx_wpm(const KiloCWEngineHandle* handle) {
    return (handle && handle->engine) ? handle->engine->tx_wpm() : kilocw::kDefaultTxWpm;
}

/// @brief Sets the Farnsworth effective transmit speed in WPM (`0` disables Farnsworth spacing).
/// @param handle Engine handle.
/// @param eff_wpm Effective Farnsworth speed in WPM.
void kilocw_set_farnsworth_wpm(KiloCWEngineHandle* handle, float eff_wpm) {
    if (handle && handle->engine) {
        handle->engine->set_farnsworth_wpm(eff_wpm);
    }
}

/// @brief Returns the active Farnsworth effective speed in WPM.
/// @param handle Engine handle.
/// @return Farnsworth WPM (`0.0f` if disabled or on null handle).
float kilocw_get_farnsworth_wpm(const KiloCWEngineHandle* handle) {
    return (handle && handle->engine) ? handle->engine->farnsworth_wpm() : 0.0f;
}

/// @brief Enables or disables automatic TX-to-RX WPM synchronization.
/// @param handle Engine handle.
/// @param sync True to mirror decoded RX WPM onto TX speed.
void kilocw_set_tx_sync_to_rx(KiloCWEngineHandle* handle, bool sync) {
    if (handle && handle->engine) {
        handle->engine->set_tx_sync_to_rx(sync);
    }
}

/// @brief Returns whether TX WPM is synced automatically to RX WPM.
/// @param handle Engine handle.
/// @return True if synced (defaults to true on null handle).
bool kilocw_get_tx_sync_to_rx(const KiloCWEngineHandle* handle) {
    return (handle && handle->engine) ? handle->engine->tx_sync_to_rx() : true;
}

/// @brief Sets the sidetone pitch frequency in Hz for both software audio and hardware keyers.
/// @param handle Engine handle.
/// @param freq_hz Sidetone frequency in Hz.
void kilocw_set_sidetone_frequency(KiloCWEngineHandle* handle, float freq_hz) {
    if (handle && handle->engine) {
        handle->engine->set_sidetone_frequency(freq_hz);
    }
}

/// @brief Returns the configured sidetone pitch frequency in Hz.
/// @param handle Engine handle.
/// @return Sidetone frequency in Hz (or `kDefaultSidetoneHz` on null handle).
float kilocw_get_sidetone_frequency(const KiloCWEngineHandle* handle) {
    return (handle && handle->engine) ? handle->engine->sidetone_frequency() : kilocw::kDefaultSidetoneHz;
}

/// @brief Sets the software sidetone linear volume gain `[0.0, 1.0]`.
/// @param handle Engine handle.
/// @param volume Linear gain value.
void kilocw_set_sidetone_volume(KiloCWEngineHandle* handle, float volume) {
    if (handle && handle->engine) {
        handle->engine->set_sidetone_volume(volume);
    }
}

/// @brief Returns the configured software sidetone linear volume gain.
/// @param handle Engine handle.
/// @return Linear volume gain (defaults to `0.28f` on null handle).
float kilocw_get_sidetone_volume(const KiloCWEngineHandle* handle) {
    return (handle && handle->engine) ? handle->engine->sidetone_volume() : 0.28f;
}

/// @brief Enables or disables live RX-to-speaker pass-through monitoring.
/// @param handle Engine handle.
/// @param enabled True to enable speaker monitor; false to mute.
void kilocw_set_speaker_monitor_enabled(KiloCWEngineHandle* handle, bool enabled) {
    if (handle && handle->engine) {
        handle->engine->set_speaker_monitor_enabled(enabled);
    }
}

/// @brief Queries whether live RX-to-speaker monitoring is enabled.
/// @param handle Engine handle.
/// @return True if speaker monitoring is enabled.
bool kilocw_is_speaker_monitor_enabled(const KiloCWEngineHandle* handle) {
    return (handle && handle->engine) ? handle->engine->is_speaker_monitor_enabled() : false;
}

/// @brief Sets the linear gain `[0.0, 1.0]` of the speaker monitor pass-through mix.
/// @param handle Engine handle.
/// @param volume Linear volume gain.
void kilocw_set_speaker_monitor_volume(KiloCWEngineHandle* handle, float volume) {
    if (handle && handle->engine) {
        handle->engine->set_speaker_monitor_volume(volume);
    }
}

/// @brief Returns the linear gain of the speaker monitor pass-through mix.
/// @param handle Engine handle.
/// @return Linear volume gain (defaults to `0.65f` on null handle).
float kilocw_get_speaker_monitor_volume(const KiloCWEngineHandle* handle) {
    return (handle && handle->engine) ? handle->engine->speaker_monitor_volume() : 0.65f;
}

/// @brief Checks whether the speaker monitor is currently auto-muted due to active CW transmission.
/// @param handle Engine handle.
/// @return True if monitoring is enabled but muted during TX.
bool kilocw_is_speaker_monitor_muted_by_tx(const KiloCWEngineHandle* handle) {
    return (handle && handle->engine) ? handle->engine->is_speaker_monitor_muted_by_tx() : false;
}

/// @brief Enables or disables the hardware keyer presence gate for text transmission.
/// @param handle Engine handle.
/// @param enabled True to require a connected/simulated keyer before text TX.
void kilocw_set_keyer_presence_gate(KiloCWEngineHandle* handle, bool enabled) {
    if (handle && handle->engine) {
        handle->engine->set_keyer_presence_gate_enabled(enabled);
    }
}

/// @brief Returns whether the keyer presence gate is currently enabled.
/// @param handle Engine handle.
/// @return True if enabled (defaults to true on null handle).
bool kilocw_get_keyer_presence_gate(const KiloCWEngineHandle* handle) {
    return (handle && handle->engine) ? handle->engine->keyer_presence_gate_enabled() : true;
}

/// @brief Reports whether keyboard/macro CW transmission is currently allowed.
/// @param handle Engine handle.
/// @return True if text TX is unlocked.
bool kilocw_is_text_tx_unlocked(const KiloCWEngineHandle* handle) {
    return (handle && handle->engine) ? handle->engine->is_text_tx_unlocked() : false;
}

/// @brief Enables or disables the simulated KiloCW USB keyer device.
/// @param handle Engine handle.
/// @param enabled True to enable simulated keyer mode.
void kilocw_set_simulated_kilocw_keyer(KiloCWEngineHandle* handle, bool enabled) {
    if (handle && handle->engine) {
        handle->engine->set_simulated_kilocw_keyer(enabled);
    }
}

/// @brief Reports whether simulated KiloCW USB keyer mode is active.
/// @param handle Engine handle.
/// @return True if simulated keyer is enabled.
bool kilocw_is_simulated_kilocw_keyer(const KiloCWEngineHandle* handle) {
    return (handle && handle->engine) ? handle->engine->is_simulated_kilocw_keyer() : false;
}

/// @brief Copies registered hardware keyer profiles from the registry into a caller-provided C array.
/// @param handle Engine handle.
/// @param out_profiles Destination array of KiloCWKeyerProfile structs.
/// @param max_profiles Capacity of @p out_profiles.
/// @return Number of profiles written.
size_t kilocw_get_keyer_profiles(const KiloCWEngineHandle* handle,
                                 KiloCWKeyerProfile* out_profiles,
                                 size_t max_profiles) {
    if (!handle || !handle->engine || !out_profiles || max_profiles == 0) {
        return 0;
    }
    const auto& profiles = handle->engine->keyer_registry().profiles();
    const size_t n = std::min(profiles.size(), max_profiles);
    for (size_t i = 0; i < n; ++i) {
        const auto& src = profiles[i];
        copy_str(src.id, out_profiles[i].id, sizeof(out_profiles[i].id));
        copy_str(src.display_name, out_profiles[i].display_name, sizeof(out_profiles[i].display_name));
        out_profiles[i].protocol = static_cast<int32_t>(src.protocol);
        out_profiles[i].baud_rate = src.baud_rate;
        out_profiles[i].usb_vid = src.usb_vid;
        out_profiles[i].usb_pid = src.usb_pid;
        out_profiles[i].has_integrated_trs_audio = src.has_integrated_trs_audio;
        copy_str(src.paired_audio_hint, out_profiles[i].paired_audio_hint, sizeof(out_profiles[i].paired_audio_hint));
    }
    return n;
}

/// @brief Connects to a serial keyer device using an explicit profile ID from the registry.
/// @param handle Engine handle.
/// @param device_path NUL-terminated OS serial port path.
/// @param profile_id NUL-terminated profile identifier string.
/// @return True on successful connection and handshake; false otherwise.
bool kilocw_connect_keyer_profile(KiloCWEngineHandle* handle,
                                  const char* device_path,
                                  const char* profile_id) {
    if (!handle || !handle->engine || !device_path || !profile_id) {
        return false;
    }
    return handle->engine->connect_keyer_with_profile(device_path, profile_id);
}

/// @brief Auto-detects a matching keyer profile from USB metadata and connects to the serial port.
/// @param handle Engine handle.
/// @param device_path NUL-terminated serial device path.
/// @param vid USB Vendor ID.
/// @param pid USB Product ID.
/// @param product_name Optional USB product descriptor string.
/// @return True if matched and connected; false otherwise.
bool kilocw_auto_connect_usb_keyer(KiloCWEngineHandle* handle,
                                   const char* device_path,
                                   uint16_t vid,
                                   uint16_t pid,
                                   const char* product_name) {
    if (!handle || !handle->engine || !device_path) {
        return false;
    }
    return handle->engine->auto_connect_usb_keyer(device_path, vid, pid, safe_str(product_name));
}

/// @brief Marshals the engine's current KeyerStatus into a C-compatible POD struct.
/// @param handle Engine handle.
/// @return Populated KiloCWKeyerStatus struct (zeroed on null handle).
KiloCWKeyerStatus kilocw_get_keyer_status(const KiloCWEngineHandle* handle) {
    KiloCWKeyerStatus out{};
    if (handle && handle->engine) {
        const auto s = handle->engine->keyer_status();
        out.connected = s.connected;
        out.simulated = s.simulated;
        out.presence_gate_enabled = s.presence_gate_enabled;
        out.text_tx_unlocked = s.text_tx_unlocked;
        out.has_integrated_trs_audio = s.has_integrated_trs_audio;
        out.protocol = static_cast<int32_t>(s.protocol);
        copy_str(s.profile_id, out.profile_id, sizeof(out.profile_id));
        copy_str(s.profile_name, out.profile_name, sizeof(out.profile_name));
        copy_str(s.device_path, out.device_path, sizeof(out.device_path));
        copy_str(s.firmware_banner, out.firmware_banner, sizeof(out.firmware_banner));
        copy_str(s.paired_audio_hint, out.paired_audio_hint, sizeof(out.paired_audio_hint));
        copy_str(s.last_error, out.last_error, sizeof(out.last_error));
    }
    return out;
}

/// @brief Polls `\x03<char>` hand-keyed physical paddle characters from a connected KiloCW Keyer Hub.
size_t kilocw_poll_keyer_paddle_echo(KiloCWEngineHandle* handle,
                                     char* out_buf,
                                     size_t buf_size) {
    if (!handle || !handle->engine) {
        if (out_buf && buf_size > 0) out_buf[0] = '\0';
        return 0;
    }
    const std::string echoed = handle->engine->poll_keyer_paddle_echo();
    if (out_buf && buf_size > 0) {
        const size_t n = std::min(echoed.size(), buf_size - 1);
        std::memcpy(out_buf, echoed.data(), n);
        out_buf[n] = '\0';
    }
    return echoed.size();
}

/// @brief Pushes USB mode, HID profile, paddle mode, polarity swap, and buzzer config to a connected KiloCW Keyer Hub.
bool kilocw_configure_keyer_hub(KiloCWEngineHandle* handle,
                                const char* usb_mode,
                                const char* hid_profile,
                                const char* paddle_mode,
                                bool swap_paddles,
                                bool buzzer_enabled) {
    if (!handle || !handle->engine) {
        return false;
    }
    return handle->engine->configure_keyer_hub(
        safe_str(usb_mode),
        safe_str(hid_profile),
        safe_str(paddle_mode),
        swap_paddles,
        buzzer_enabled);
}

/// @brief Enqueues a NUL-terminated text line into the CW TX queue.
/// @param handle Engine handle.
/// @param text ASCII message line to send.
/// @return Queue item ID, or 0 if gated/empty/null.
uint64_t kilocw_tx_enqueue_line(KiloCWEngineHandle* handle, const char* text) {
    if (!handle || !handle->engine || !text) {
        return 0;
    }
    return handle->engine->tx_enqueue_line(text);
}

/// @brief Appends a single live-typed character to the CW TX queue.
/// @param handle Engine handle.
/// @param ch Typed ASCII character.
/// @return Active live queue item ID, or 0 if gated/unsupported.
uint64_t kilocw_tx_append_live_char(KiloCWEngineHandle* handle, char ch) {
    if (!handle || !handle->engine) {
        return 0;
    }
    return handle->engine->tx_append_live_char(ch);
}

/// @brief Immediately aborts all CW transmission and releases key-down/PTT.
/// @param handle Engine handle.
void kilocw_tx_abort(KiloCWEngineHandle* handle) {
    if (handle && handle->engine) {
        handle->engine->tx_abort();
    }
}

/// @brief Clears completed and aborted historical items from the TX queue.
/// @param handle Engine handle.
void kilocw_tx_clear_history(KiloCWEngineHandle* handle) {
    if (handle && handle->engine) {
        handle->engine->tx_clear_history();
    }
}

/// @brief Reports whether CW transmission is actively in progress.
/// @param handle Engine handle.
/// @return True while transmitting.
bool kilocw_tx_is_transmitting(const KiloCWEngineHandle* handle) {
    return (handle && handle->engine) ? handle->engine->tx_is_transmitting() : false;
}

/// @brief Reports whether the TX Morse key is currently asserted (key-down).
/// @param handle Engine handle.
/// @return True when key-down is active.
bool kilocw_tx_is_key_down(const KiloCWEngineHandle* handle) {
    return (handle && handle->engine) ? handle->engine->tx_is_key_down() : false;
}

/// @brief Copies up to @p max_items most-recent TX queue items into a C array.
/// @param handle Engine handle.
/// @param out_items Destination array of KiloCWTxItem structs.
/// @param max_items Capacity of @p out_items.
/// @return Number of TX items written.
size_t kilocw_tx_get_queue(const KiloCWEngineHandle* handle,
                           KiloCWTxItem* out_items,
                           size_t max_items) {
    if (!handle || !handle->engine || !out_items || max_items == 0) {
        return 0;
    }
    const auto items = handle->engine->tx_queue_snapshot();
    // Copy the newest tail window if total items exceed caller capacity.
    const size_t n = std::min(items.size(), max_items);
    const size_t start = items.size() - n;
    for (size_t i = 0; i < n; ++i) {
        const auto& src = items[start + i];
        out_items[i].id = src.id;
        out_items[i].state = static_cast<int32_t>(src.state);
        out_items[i].chars_sent = static_cast<uint32_t>(src.chars_sent);
        copy_str(src.text, out_items[i].text, sizeof(out_items[i].text));
    }
    return n;
}

/// @brief Opens a hardware serial keyer using a legacy integer KeyerBackend selector.
/// @param handle Engine handle.
/// @param device_path NUL-terminated OS serial port path.
/// @param backend Integer backend code (1=DTR, 2=RTS, 3=Protocol, 4=Combined, 5=WinKeyer, 6=KiloCwNative).
/// @return True if the serial port opened successfully; false otherwise.
bool kilocw_open_serial_keyer(KiloCWEngineHandle* handle,
                              const char* device_path,
                              int32_t backend) {
    if (!handle || !handle->engine || !device_path) {
        return false;
    }
    kilocw::KeyerBackend b = kilocw::KeyerBackend::SerialCombined;
    switch (backend) {
        case 1: b = kilocw::KeyerBackend::SerialDtr; break;
        case 2: b = kilocw::KeyerBackend::SerialRts; break;
        case 3: b = kilocw::KeyerBackend::SerialProtocol; break;
        case 4: b = kilocw::KeyerBackend::SerialCombined; break;
        case 5: b = kilocw::KeyerBackend::WinKeyer; break;
        case 6: b = kilocw::KeyerBackend::KiloCwNative; break;
        default: b = kilocw::KeyerBackend::SerialCombined; break;
    }
    return handle->engine->open_serial_keyer(device_path, b);
}

/// @brief Closes the active hardware serial keyer port.
/// @param handle Engine handle.
void kilocw_close_serial_keyer(KiloCWEngineHandle* handle) {
    if (handle && handle->engine) {
        handle->engine->close_serial_keyer();
    }
}

/// @brief Checks whether a hardware serial keyer is currently open.
/// @param handle Engine handle.
/// @return True if open; false otherwise.
bool kilocw_is_serial_keyer_open(const KiloCWEngineHandle* handle) {
    return (handle && handle->engine) ? handle->engine->is_serial_keyer_open() : false;
}

/// @brief Copies the last serial keyer error message into a caller-provided buffer.
/// @param handle Engine handle.
/// @param out_buf Destination C string buffer.
/// @param buf_size Capacity of @p out_buf in bytes.
/// @return Number of bytes written excluding NUL terminator.
size_t kilocw_get_serial_keyer_error(const KiloCWEngineHandle* handle,
                                     char* out_buf,
                                     size_t buf_size) {
    if (!handle || !handle->engine || !out_buf || buf_size == 0) {
        return 0;
    }
    const std::string err = handle->engine->serial_keyer_error();
    copy_str(err, out_buf, buf_size);
    return std::min(err.size(), buf_size - 1);
}

/// @brief Renders TX sidetone and RX speaker monitor audio into the host output audio buffer.
/// @param handle Engine handle.
/// @param out_samples Destination mono float32 sample buffer.
/// @param count Number of output frames to render.
/// @param sample_rate Hardware output sample rate in Hz.
void kilocw_render_tx_audio(KiloCWEngineHandle* handle,
                            float* out_samples,
                            size_t count,
                            int32_t sample_rate) {
    if (handle && handle->engine && out_samples && count > 0) {
        handle->engine->render_tx_audio(out_samples, count, sample_rate);
    }
}

/// @brief Sets the persistent ADIF `.adi` log file path and loads existing QSOs.
/// @param handle Engine handle.
/// @param path NUL-terminated filesystem path.
/// @return True on success; false on invalid path or I/O error.
bool kilocw_set_log_path(KiloCWEngineHandle* handle, const char* path) {
    if (!handle || !handle->engine || !path) {
        return false;
    }
    return handle->engine->set_log_path(path);
}

/// @brief Marshals a C KiloCWQsoRecord and logs it to the persistent ADIF file.
/// @param handle Engine handle.
/// @param record Pointer to populated KiloCWQsoRecord struct.
/// @return True if logged and persisted successfully; false otherwise.
bool kilocw_log_qso(KiloCWEngineHandle* handle, const KiloCWQsoRecord* record) {
    if (!handle || !handle->engine || !record) {
        return false;
    }
    kilocw::QsoRecord rec{};
    rec.callsign = safe_str(record->callsign);
    rec.qso_date = safe_str(record->qso_date);
    rec.time_on = safe_str(record->time_on);
    rec.time_off = safe_str(record->time_off);
    rec.freq_mhz = safe_str(record->freq_mhz);
    rec.band = safe_str(record->band);
    rec.mode = safe_str(record->mode);
    rec.rst_sent = safe_str(record->rst_sent);
    rec.rst_rcvd = safe_str(record->rst_rcvd);
    rec.contest_id = safe_str(record->contest_id);
    rec.name = safe_str(record->name);
    rec.qth = safe_str(record->qth);
    rec.comment = safe_str(record->comment);
    rec.notes = safe_str(record->notes);
    return handle->engine->log_qso(rec);
}

/// @brief Exports all logged QSOs to the specified destination ADIF path.
/// @param handle Engine handle.
/// @param dest_path NUL-terminated destination `.adi` file path.
/// @return True on success; false on error.
bool kilocw_export_adif(const KiloCWEngineHandle* handle, const char* dest_path) {
    if (!handle || !handle->engine || !dest_path) {
        return false;
    }
    return handle->engine->export_adif(dest_path);
}

/// @brief Exports logged QSOs filtered by a contest identifier to a destination ADIF file.
/// @param handle Engine handle.
/// @param dest_path NUL-terminated destination `.adi` file path.
/// @param contest_id NUL-terminated contest ID filter string.
/// @return True on success; false on error.
bool kilocw_export_adif_by_contest(const KiloCWEngineHandle* handle,
                                   const char* dest_path,
                                   const char* contest_id) {
    if (!handle || !handle->engine || !dest_path) {
        return false;
    }
    return handle->engine->export_adif_by_contest(dest_path, safe_str(contest_id));
}

/// @brief Exports logged QSOs falling within an inclusive `YYYYMMDD` UTC date range.
/// @param handle Engine handle.
/// @param dest_path NUL-terminated destination `.adi` file path.
/// @param start_date_yyyymmdd Inclusive start date (`YYYYMMDD`), or null/empty for open start.
/// @param end_date_yyyymmdd Inclusive end date (`YYYYMMDD`), or null/empty for open end.
/// @return True on success; false on error.
bool kilocw_export_adif_by_date_range(const KiloCWEngineHandle* handle,
                                      const char* dest_path,
                                      const char* start_date_yyyymmdd,
                                      const char* end_date_yyyymmdd) {
    if (!handle || !handle->engine || !dest_path) {
        return false;
    }
    return handle->engine->export_adif_by_date_range(dest_path,
                                                     safe_str(start_date_yyyymmdd),
                                                     safe_str(end_date_yyyymmdd));
}

/// @brief Checks whether the live RX audio stream has stalled for at least @p timeout_ms milliseconds.
/// @param handle Engine handle.
/// @param timeout_ms Stall threshold in milliseconds.
/// @return True if stalled; false otherwise.
bool kilocw_check_audio_stall(const KiloCWEngineHandle* handle, int64_t timeout_ms) {
    return (handle && handle->engine) ? handle->engine->check_audio_stall_ms(timeout_ms) : false;
}

/// @brief Marks the platform RX audio stream as started to arm the stall watchdog.
/// @param handle Engine handle.
void kilocw_mark_audio_stream_started(KiloCWEngineHandle* handle) {
    if (handle && handle->engine) {
        handle->engine->mark_audio_stream_started();
    }
}

/// @brief Records a watchdog-initiated audio stream restart and resets watchdog/monitor state.
/// @param handle Engine handle.
void kilocw_record_audio_recovery(KiloCWEngineHandle* handle) {
    if (handle && handle->engine) {
        handle->engine->record_audio_watchdog_recovery();
    }
}

/// @brief Returns the cumulative count of audio watchdog recoveries performed this session.
/// @param handle Engine handle.
/// @return Recovery count (0 on null handle).
uint64_t kilocw_get_watchdog_recoveries(const KiloCWEngineHandle* handle) {
    return (handle && handle->engine) ? handle->engine->watchdog_recovery_count() : 0;
}

/// @brief Checks hardware serial keyer liveness and triggers automatic reconnection if needed.
/// @param handle Engine handle.
/// @return True if keyer is healthy or reconnected; false otherwise.
bool kilocw_serial_health_check(KiloCWEngineHandle* handle) {
    return (handle && handle->engine) ? handle->engine->check_serial_keyer_health() : false;
}

/// @brief Returns the total number of QSOs stored in the active ADIF log.
/// @param handle Engine handle.
/// @return Logged QSO count (0 on null handle).
size_t kilocw_get_qso_count(const KiloCWEngineHandle* handle) {
    return (handle && handle->engine) ? handle->engine->qso_count() : 0;
}

/// @brief Copies up to @p max_records most-recent QSOs in reverse chronological order (newest first).
/// @param handle Engine handle.
/// @param out_records Destination array of KiloCWQsoRecord structs.
/// @param max_records Capacity of @p out_records.
/// @return Number of QSO records written.
size_t kilocw_get_recent_qsos(const KiloCWEngineHandle* handle,
                              KiloCWQsoRecord* out_records,
                              size_t max_records) {
    if (!handle || !handle->engine || !out_records || max_records == 0) {
        return 0;
    }
    const auto recs = handle->engine->recent_qsos();
    const size_t n = std::min(recs.size(), max_records);
    // Iterate backwards from the newest QSO so index 0 is the most recently logged contact.
    for (size_t i = 0; i < n; ++i) {
        const auto& src = recs[recs.size() - 1 - i];
        copy_str(src.callsign, out_records[i].callsign, sizeof(out_records[i].callsign));
        copy_str(src.qso_date, out_records[i].qso_date, sizeof(out_records[i].qso_date));
        copy_str(src.time_on, out_records[i].time_on, sizeof(out_records[i].time_on));
        copy_str(src.time_off, out_records[i].time_off, sizeof(out_records[i].time_off));
        copy_str(src.freq_mhz, out_records[i].freq_mhz, sizeof(out_records[i].freq_mhz));
        copy_str(src.band, out_records[i].band, sizeof(out_records[i].band));
        copy_str(src.mode, out_records[i].mode, sizeof(out_records[i].mode));
        copy_str(src.rst_sent, out_records[i].rst_sent, sizeof(out_records[i].rst_sent));
        copy_str(src.rst_rcvd, out_records[i].rst_rcvd, sizeof(out_records[i].rst_rcvd));
        copy_str(src.contest_id, out_records[i].contest_id, sizeof(out_records[i].contest_id));
        copy_str(src.name, out_records[i].name, sizeof(out_records[i].name));
        copy_str(src.qth, out_records[i].qth, sizeof(out_records[i].qth));
        copy_str(src.comment, out_records[i].comment, sizeof(out_records[i].comment));
        copy_str(src.notes, out_records[i].notes, sizeof(out_records[i].notes));
    }
    return n;
}

// --- OrdnanceOS Team Sync Scaffold ---

/// @brief Applies OrdnanceOS team sync configuration from a C POD struct.
/// @param handle Engine handle.
/// @param cfg Pointer to KiloCWOrdnanceConfig struct.
void kilocw_configure_ordnance_sync(KiloCWEngineHandle* handle,
                                    const KiloCWOrdnanceConfig* cfg) {
    if (!handle || !handle->engine || !cfg) {
        return;
    }
    kilocw::net::OrdnanceSyncConfig c{};
    c.enabled = cfg->enabled;
    c.endpoint_url = safe_str(cfg->endpoint_url);
    c.node_callsign = safe_str(cfg->node_callsign);
    c.team_channel = safe_str(cfg->team_channel);
    handle->engine->configure_ordnance_sync(c);
}

/// @brief Returns the current OrdnanceOS sync state as an integer enum value.
/// @param handle Engine handle.
/// @return Integer OrdnanceSyncState code (0 on null handle).
int32_t kilocw_get_ordnance_sync_state(const KiloCWEngineHandle* handle) {
    return (handle && handle->engine) ? static_cast<int32_t>(handle->engine->ordnance_sync_state()) : 0;
}

/// @brief Copies the current OrdnanceOS sync human-readable status message into @p out_buf.
/// @param handle Engine handle.
/// @param out_buf Destination C string buffer.
/// @param buf_size Capacity of @p out_buf in bytes.
/// @return Number of bytes written excluding the NUL terminator.
size_t kilocw_get_ordnance_sync_status(const KiloCWEngineHandle* handle,
                                       char* out_buf,
                                       size_t buf_size) {
    if (!handle || !handle->engine || !out_buf || buf_size == 0) {
        return 0;
    }
    const std::string s = handle->engine->ordnance_sync_status_message();
    copy_str(s, out_buf, buf_size);
    return std::min(s.size(), buf_size - 1);
}

/// @brief Runs a connectivity/configuration validation test for OrdnanceOS team sync.
/// @param handle Engine handle.
/// @return True if validation succeeded; false otherwise.
bool kilocw_test_ordnance_sync(KiloCWEngineHandle* handle) {
    return (handle && handle->engine) ? handle->engine->test_ordnance_sync_connection() : false;
}

/// @brief Updates operator/station profile defaults auto-populated into ADIF 3.1.4 QSO records.
void kilocw_set_station_profile(KiloCWEngineHandle* handle, const KiloCWStationProfile* profile) {
    if (!handle || !handle->engine || !profile) {
        return;
    }
    kilocw::StationProfile sp{};
    sp.station_callsign = safe_str(profile->station_callsign);
    sp.operator_name = safe_str(profile->operator_name);
    sp.my_gridsquare = safe_str(profile->my_gridsquare);
    sp.my_qth = safe_str(profile->my_qth);
    sp.my_rig = safe_str(profile->my_rig);
    sp.my_antenna = safe_str(profile->my_antenna);
    sp.tx_pwr = safe_str(profile->tx_pwr);
    sp.my_cq_zone = safe_str(profile->my_cq_zone);
    sp.my_itu_zone = safe_str(profile->my_itu_zone);
    sp.timezone_mode = safe_str(profile->timezone_mode);
    handle->engine->set_station_profile(sp);
}

/// @brief Sets comma-separated uppercase End-of-Turn ProSign tokens (e.g. `"K,KN,AR,SK,EE"`).
void kilocw_set_end_of_turn_prosigns(KiloCWEngineHandle* handle, const char* csv_markers) {
    if (!handle || !handle->engine) {
        return;
    }
    std::vector<std::string> markers;
    const std::string csv = safe_str(csv_markers);
    size_t pos = 0;
    while (pos <= csv.size()) {
        const size_t comma = csv.find(',', pos);
        const std::string tok = (comma == std::string::npos) ? csv.substr(pos) : csv.substr(pos, comma - pos);
        if (!tok.empty()) {
            markers.push_back(tok);
        }
        if (comma == std::string::npos) {
            break;
        }
        pos = comma + 1;
    }
    handle->engine->set_end_of_turn_prosigns(markers);
}

/// @brief Records a subsystem diagnostic error for GitHub Issues / email reporting.
void kilocw_report_error(KiloCWEngineHandle* handle,
                         const char* component,
                         const char* summary,
                         const char* details,
                         const char* platform_info) {
    if (handle && handle->engine) {
        handle->engine->report_error(safe_str(component),
                                     safe_str(summary),
                                     safe_str(details),
                                     safe_str(platform_info));
    }
}

/// @brief Clears the latest recorded diagnostic error report.
void kilocw_clear_error_report(KiloCWEngineHandle* handle) {
    if (handle && handle->engine) {
        handle->engine->clear_error_report();
    }
}

/// @brief Returns true if an active diagnostic error report is stored.
bool kilocw_has_error_report(const KiloCWEngineHandle* handle) {
    return (handle && handle->engine) ? handle->engine->has_error_report() : false;
}

/// @brief Copies the pre-filled GitHub New Issue URL for the latest error report into @p out_buf.
size_t kilocw_get_error_github_url(const KiloCWEngineHandle* handle, char* out_buf, size_t buf_size) {
    if (!handle || !handle->engine || !out_buf || buf_size == 0) {
        return 0;
    }
    const std::string url = handle->engine->latest_error_github_url();
    copy_str(url, out_buf, buf_size);
    return std::min(url.size(), buf_size - 1);
}

/// @brief Copies the pre-filled mailto: URL targeting kilo.kilo.delta8@gmail.com into @p out_buf.
size_t kilocw_get_error_mailto_url(const KiloCWEngineHandle* handle, char* out_buf, size_t buf_size) {
    if (!handle || !handle->engine || !out_buf || buf_size == 0) {
        return 0;
    }
    const std::string url = handle->engine->latest_error_mailto_url();
    copy_str(url, out_buf, buf_size);
    return std::min(url.size(), buf_size - 1);
}

/// @brief Copies the formatted plain-text diagnostic report into @p out_buf.
size_t kilocw_get_error_plain_text(const KiloCWEngineHandle* handle, char* out_buf, size_t buf_size) {
    if (!handle || !handle->engine || !out_buf || buf_size == 0) {
        return 0;
    }
    const std::string txt = handle->engine->latest_error_plain_text();
    copy_str(txt, out_buf, buf_size);
    return std::min(txt.size(), buf_size - 1);
}

/// @brief Stateless helper deriving the ADIF band string (e.g. `"40m"`) from a frequency string in MHz.
/// @param freq_mhz NUL-terminated frequency string in MHz.
/// @param out_band Destination C buffer receiving the band name.
/// @param out_size Capacity of @p out_band in bytes.
void kilocw_derive_band(const char* freq_mhz, char* out_band, size_t out_size) {
    const std::string band = kilocw::adif::AdifLogger::derive_band_from_freq_str(safe_str(freq_mhz));
    copy_str(band, out_band, out_size);
}

/// @brief Stateless helper validating whether a decoded token is a valid ITU amateur radio callsign.
bool kilocw_is_valid_callsign(const char* token) {
    return kilocw::chat::ChatTranscript::is_valid_callsign(safe_str(token));
}

/// @brief Stateless helper writing the current UTC date (`YYYYMMDD`) and time (`HHMMSS`) into caller buffers.
/// @param out_date Destination C buffer for UTC date.
/// @param date_size Capacity of @p out_date in bytes.
/// @param out_time Destination C buffer for UTC time.
/// @param time_size Capacity of @p out_time in bytes.
void kilocw_current_utc(char* out_date, size_t date_size, char* out_time, size_t time_size) {
    copy_str(kilocw::adif::AdifLogger::current_utc_date(), out_date, date_size);
    copy_str(kilocw::adif::AdifLogger::current_utc_time(), out_time, time_size);
}

}  // extern "C"
