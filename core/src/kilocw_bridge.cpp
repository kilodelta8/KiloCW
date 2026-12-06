// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 John Durham (KD8UFZ)

#include "kilocw/kilocw_bridge.h"

#include <algorithm>
#include <cstring>
#include <memory>

#include "kilocw/adif/adif_logger.hpp"
#include "kilocw/engine.hpp"

struct KiloCWEngineHandle {
    std::unique_ptr<kilocw::KiloCWEngine> engine;
};

namespace {

void copy_str(const std::string& src, char* dst, size_t dst_size) {
    if (dst == nullptr || dst_size == 0) {
        return;
    }
    const size_t n = std::min(src.size(), dst_size - 1);
    if (n > 0) {
        std::memcpy(dst, src.data(), n);
    }
    dst[n] = '\0';
}

std::string safe_str(const char* s) {
    return (s != nullptr) ? std::string(s) : std::string();
}

}  // namespace

extern "C" {

KiloCWEngineHandle* kilocw_create(int32_t sample_rate) {
    auto* handle = new KiloCWEngineHandle();
    handle->engine = std::make_unique<kilocw::KiloCWEngine>(sample_rate > 0 ? sample_rate : kilocw::kDefaultSampleRate);
    return handle;
}

void kilocw_destroy(KiloCWEngineHandle* handle) {
    delete handle;
}

void kilocw_set_sample_rate(KiloCWEngineHandle* handle, int32_t sample_rate) {
    if (handle && handle->engine) {
        handle->engine->set_sample_rate(sample_rate);
    }
}

void kilocw_process_rx_audio(KiloCWEngineHandle* handle, const float* samples, size_t count) {
    if (handle && handle->engine && samples && count > 0) {
        handle->engine->process_rx_audio(samples, count);
    }
}

void kilocw_set_test_signal_enabled(KiloCWEngineHandle* handle, bool enabled) {
    if (handle && handle->engine) {
        handle->engine->set_test_signal_enabled(enabled);
    }
}

bool kilocw_is_test_signal_enabled(const KiloCWEngineHandle* handle) {
    return (handle && handle->engine) ? handle->engine->is_test_signal_enabled() : false;
}

void kilocw_configure_test_signal(KiloCWEngineHandle* handle,
                                  float freq_hz,
                                  float wpm,
                                  const char* message) {
    if (handle && handle->engine) {
        handle->engine->configure_test_signal(freq_hz, wpm, safe_str(message));
    }
}

size_t kilocw_drain_waterfall_rows(KiloCWEngineHandle* handle, float* out_bins, size_t max_rows) {
    if (!handle || !handle->engine || !out_bins || max_rows == 0) {
        return 0;
    }
    const auto rows = handle->engine->drain_waterfall_rows();
    const size_t n = std::min(rows.size(), max_rows);
    const size_t start = rows.size() - n;
    for (size_t i = 0; i < n; ++i) {
        std::memcpy(out_bins + i * KILOCW_WATERFALL_BINS,
                    rows[start + i].data(),
                    KILOCW_WATERFALL_BINS * sizeof(float));
    }
    return n;
}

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

void kilocw_clear_rx(KiloCWEngineHandle* handle) {
    if (handle && handle->engine) {
        handle->engine->clear_rx();
    }
}

void kilocw_set_lock_frequency(KiloCWEngineHandle* handle, float freq_hz) {
    if (handle && handle->engine) {
        handle->engine->set_lock_frequency(freq_hz);
    }
}

float kilocw_get_lock_frequency(const KiloCWEngineHandle* handle) {
    return (handle && handle->engine) ? handle->engine->lock_frequency() : kilocw::kDefaultSidetoneHz;
}

void kilocw_nudge_lock_frequency(KiloCWEngineHandle* handle, float delta_hz) {
    if (handle && handle->engine) {
        handle->engine->nudge_lock_frequency(delta_hz);
    }
}

void kilocw_set_squelch_db(KiloCWEngineHandle* handle, float snr_db) {
    if (handle && handle->engine) {
        handle->engine->set_squelch_db(snr_db);
    }
}

float kilocw_get_squelch_db(const KiloCWEngineHandle* handle) {
    return (handle && handle->engine) ? handle->engine->squelch_db() : 14.5f;
}

void kilocw_set_operating_freq_mhz(KiloCWEngineHandle* handle, const char* freq_mhz) {
    if (handle && handle->engine && freq_mhz) {
        handle->engine->set_operating_freq_mhz(freq_mhz);
    }
}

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

size_t kilocw_get_chat_messages(const KiloCWEngineHandle* handle,
                                KiloCWChatMessage* out_msgs,
                                size_t max_msgs) {
    if (!handle || !handle->engine || !out_msgs || max_msgs == 0) {
        return 0;
    }
    const auto msgs = handle->engine->chat_snapshot();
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

void kilocw_clear_chat(KiloCWEngineHandle* handle) {
    if (handle && handle->engine) {
        handle->engine->clear_chat();
    }
}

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

void kilocw_set_tx_mode(KiloCWEngineHandle* handle, int32_t mode) {
    if (handle && handle->engine) {
        handle->engine->set_tx_mode(mode == 1 ? kilocw::TxSendMode::SendAsYouType
                                              : kilocw::TxSendMode::SendOnEnter);
    }
}

int32_t kilocw_get_tx_mode(const KiloCWEngineHandle* handle) {
    if (!handle || !handle->engine) {
        return 0;
    }
    return static_cast<int32_t>(handle->engine->tx_mode());
}

void kilocw_set_tx_wpm(KiloCWEngineHandle* handle, float wpm) {
    if (handle && handle->engine) {
        handle->engine->set_tx_wpm(wpm);
    }
}

float kilocw_get_tx_wpm(const KiloCWEngineHandle* handle) {
    return (handle && handle->engine) ? handle->engine->tx_wpm() : kilocw::kDefaultTxWpm;
}

void kilocw_set_farnsworth_wpm(KiloCWEngineHandle* handle, float eff_wpm) {
    if (handle && handle->engine) {
        handle->engine->set_farnsworth_wpm(eff_wpm);
    }
}

float kilocw_get_farnsworth_wpm(const KiloCWEngineHandle* handle) {
    return (handle && handle->engine) ? handle->engine->farnsworth_wpm() : 0.0f;
}

void kilocw_set_tx_sync_to_rx(KiloCWEngineHandle* handle, bool sync) {
    if (handle && handle->engine) {
        handle->engine->set_tx_sync_to_rx(sync);
    }
}

bool kilocw_get_tx_sync_to_rx(const KiloCWEngineHandle* handle) {
    return (handle && handle->engine) ? handle->engine->tx_sync_to_rx() : true;
}

void kilocw_set_sidetone_frequency(KiloCWEngineHandle* handle, float freq_hz) {
    if (handle && handle->engine) {
        handle->engine->set_sidetone_frequency(freq_hz);
    }
}

float kilocw_get_sidetone_frequency(const KiloCWEngineHandle* handle) {
    return (handle && handle->engine) ? handle->engine->sidetone_frequency() : kilocw::kDefaultSidetoneHz;
}

void kilocw_set_sidetone_volume(KiloCWEngineHandle* handle, float volume) {
    if (handle && handle->engine) {
        handle->engine->set_sidetone_volume(volume);
    }
}

float kilocw_get_sidetone_volume(const KiloCWEngineHandle* handle) {
    return (handle && handle->engine) ? handle->engine->sidetone_volume() : 0.28f;
}

void kilocw_set_speaker_monitor_enabled(KiloCWEngineHandle* handle, bool enabled) {
    if (handle && handle->engine) {
        handle->engine->set_speaker_monitor_enabled(enabled);
    }
}

bool kilocw_is_speaker_monitor_enabled(const KiloCWEngineHandle* handle) {
    return (handle && handle->engine) ? handle->engine->is_speaker_monitor_enabled() : false;
}

void kilocw_set_speaker_monitor_volume(KiloCWEngineHandle* handle, float volume) {
    if (handle && handle->engine) {
        handle->engine->set_speaker_monitor_volume(volume);
    }
}

float kilocw_get_speaker_monitor_volume(const KiloCWEngineHandle* handle) {
    return (handle && handle->engine) ? handle->engine->speaker_monitor_volume() : 0.65f;
}

bool kilocw_is_speaker_monitor_muted_by_tx(const KiloCWEngineHandle* handle) {
    return (handle && handle->engine) ? handle->engine->is_speaker_monitor_muted_by_tx() : false;
}

void kilocw_set_keyer_presence_gate(KiloCWEngineHandle* handle, bool enabled) {
    if (handle && handle->engine) {
        handle->engine->set_keyer_presence_gate_enabled(enabled);
    }
}

bool kilocw_get_keyer_presence_gate(const KiloCWEngineHandle* handle) {
    return (handle && handle->engine) ? handle->engine->keyer_presence_gate_enabled() : true;
}

bool kilocw_is_text_tx_unlocked(const KiloCWEngineHandle* handle) {
    return (handle && handle->engine) ? handle->engine->is_text_tx_unlocked() : false;
}

void kilocw_set_simulated_kilocw_keyer(KiloCWEngineHandle* handle, bool enabled) {
    if (handle && handle->engine) {
        handle->engine->set_simulated_kilocw_keyer(enabled);
    }
}

bool kilocw_is_simulated_kilocw_keyer(const KiloCWEngineHandle* handle) {
    return (handle && handle->engine) ? handle->engine->is_simulated_kilocw_keyer() : false;
}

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

bool kilocw_connect_keyer_profile(KiloCWEngineHandle* handle,
                                  const char* device_path,
                                  const char* profile_id) {
    if (!handle || !handle->engine || !device_path || !profile_id) {
        return false;
    }
    return handle->engine->connect_keyer_with_profile(device_path, profile_id);
}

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

uint64_t kilocw_tx_enqueue_line(KiloCWEngineHandle* handle, const char* text) {
    if (!handle || !handle->engine || !text) {
        return 0;
    }
    return handle->engine->tx_enqueue_line(text);
}

uint64_t kilocw_tx_append_live_char(KiloCWEngineHandle* handle, char ch) {
    if (!handle || !handle->engine) {
        return 0;
    }
    return handle->engine->tx_append_live_char(ch);
}

void kilocw_tx_abort(KiloCWEngineHandle* handle) {
    if (handle && handle->engine) {
        handle->engine->tx_abort();
    }
}

void kilocw_tx_clear_history(KiloCWEngineHandle* handle) {
    if (handle && handle->engine) {
        handle->engine->tx_clear_history();
    }
}

bool kilocw_tx_is_transmitting(const KiloCWEngineHandle* handle) {
    return (handle && handle->engine) ? handle->engine->tx_is_transmitting() : false;
}

bool kilocw_tx_is_key_down(const KiloCWEngineHandle* handle) {
    return (handle && handle->engine) ? handle->engine->tx_is_key_down() : false;
}

size_t kilocw_tx_get_queue(const KiloCWEngineHandle* handle,
                           KiloCWTxItem* out_items,
                           size_t max_items) {
    if (!handle || !handle->engine || !out_items || max_items == 0) {
        return 0;
    }
    const auto items = handle->engine->tx_queue_snapshot();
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

void kilocw_close_serial_keyer(KiloCWEngineHandle* handle) {
    if (handle && handle->engine) {
        handle->engine->close_serial_keyer();
    }
}

bool kilocw_is_serial_keyer_open(const KiloCWEngineHandle* handle) {
    return (handle && handle->engine) ? handle->engine->is_serial_keyer_open() : false;
}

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

void kilocw_render_tx_audio(KiloCWEngineHandle* handle,
                            float* out_samples,
                            size_t count,
                            int32_t sample_rate) {
    if (handle && handle->engine && out_samples && count > 0) {
        handle->engine->render_tx_audio(out_samples, count, sample_rate);
    }
}

bool kilocw_set_log_path(KiloCWEngineHandle* handle, const char* path) {
    if (!handle || !handle->engine || !path) {
        return false;
    }
    return handle->engine->set_log_path(path);
}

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
    rec.comment = safe_str(record->comment);
    rec.notes = safe_str(record->notes);
    return handle->engine->log_qso(rec);
}

bool kilocw_export_adif(const KiloCWEngineHandle* handle, const char* dest_path) {
    if (!handle || !handle->engine || !dest_path) {
        return false;
    }
    return handle->engine->export_adif(dest_path);
}

bool kilocw_export_adif_by_contest(const KiloCWEngineHandle* handle,
                                   const char* dest_path,
                                   const char* contest_id) {
    if (!handle || !handle->engine || !dest_path) {
        return false;
    }
    return handle->engine->export_adif_by_contest(dest_path, safe_str(contest_id));
}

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

bool kilocw_check_audio_stall(const KiloCWEngineHandle* handle, int64_t timeout_ms) {
    return (handle && handle->engine) ? handle->engine->check_audio_stall_ms(timeout_ms) : false;
}

void kilocw_mark_audio_stream_started(KiloCWEngineHandle* handle) {
    if (handle && handle->engine) {
        handle->engine->mark_audio_stream_started();
    }
}

void kilocw_record_audio_recovery(KiloCWEngineHandle* handle) {
    if (handle && handle->engine) {
        handle->engine->record_audio_watchdog_recovery();
    }
}

uint64_t kilocw_get_watchdog_recoveries(const KiloCWEngineHandle* handle) {
    return (handle && handle->engine) ? handle->engine->watchdog_recovery_count() : 0;
}

bool kilocw_serial_health_check(KiloCWEngineHandle* handle) {
    return (handle && handle->engine) ? handle->engine->check_serial_keyer_health() : false;
}

size_t kilocw_get_qso_count(const KiloCWEngineHandle* handle) {
    return (handle && handle->engine) ? handle->engine->qso_count() : 0;
}

size_t kilocw_get_recent_qsos(const KiloCWEngineHandle* handle,
                              KiloCWQsoRecord* out_records,
                              size_t max_records) {
    if (!handle || !handle->engine || !out_records || max_records == 0) {
        return 0;
    }
    const auto recs = handle->engine->recent_qsos();
    const size_t n = std::min(recs.size(), max_records);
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
        copy_str(src.comment, out_records[i].comment, sizeof(out_records[i].comment));
        copy_str(src.notes, out_records[i].notes, sizeof(out_records[i].notes));
    }
    return n;
}

// --- OrdnanceOS Team Sync Scaffold ---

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

int32_t kilocw_get_ordnance_sync_state(const KiloCWEngineHandle* handle) {
    return (handle && handle->engine) ? static_cast<int32_t>(handle->engine->ordnance_sync_state()) : 0;
}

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

bool kilocw_test_ordnance_sync(KiloCWEngineHandle* handle) {
    return (handle && handle->engine) ? handle->engine->test_ordnance_sync_connection() : false;
}

void kilocw_derive_band(const char* freq_mhz, char* out_band, size_t out_size) {
    const std::string band = kilocw::adif::AdifLogger::derive_band_from_freq_str(safe_str(freq_mhz));
    copy_str(band, out_band, out_size);
}

void kilocw_current_utc(char* out_date, size_t date_size, char* out_time, size_t time_size) {
    copy_str(kilocw::adif::AdifLogger::current_utc_date(), out_date, date_size);
    copy_str(kilocw::adif::AdifLogger::current_utc_time(), out_time, time_size);
}

}  // extern "C"
