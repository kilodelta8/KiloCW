// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 John Durham (KD8UFZ)

#ifndef KILOCW_BRIDGE_H
#define KILOCW_BRIDGE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define KILOCW_WATERFALL_BINS 256
#define KILOCW_WATERFALL_MIN_HZ 200.0f
#define KILOCW_WATERFALL_MAX_HZ 1200.0f

typedef struct KiloCWEngineHandle KiloCWEngineHandle;

typedef struct KiloCWAudioMetrics {
    float rms;
    float peak;
    float rms_db;
    float peak_db;
    bool clipping;
} KiloCWAudioMetrics;

typedef struct KiloCWDecoderTelemetry {
    float locked_freq_hz;
    float estimated_wpm;
    float snr_db;
    float signal_level;
    float noise_floor;
    float threshold;
    bool key_down;
    bool signal_locked;
} KiloCWDecoderTelemetry;

typedef struct KiloCWTxItem {
    uint64_t id;
    int32_t state;  // 0=Queued, 1=Sending, 2=Sent, 3=Aborted
    uint32_t chars_sent;
    char text[256];
} KiloCWTxItem;

typedef struct KiloCWChatMessage {
    uint64_t id;
    int32_t direction;  // 0=RX, 1=TX
    char utc_time[16];  // "HH:MMZ"
    char freq_mhz[24];
    char band[16];
    char text[512];
} KiloCWChatMessage;

typedef struct KiloCWKeyerProfile {
    char id[48];
    char display_name[96];
    int32_t protocol;  // 0=None, 1=KiloCwNative, 2=WinKeyer, 3=SerialDtrRts, 4=SimulatedKiloCw
    int32_t baud_rate;
    uint16_t usb_vid;
    uint16_t usb_pid;
    bool has_integrated_trs_audio;
    char paired_audio_hint[64];
} KiloCWKeyerProfile;

typedef struct KiloCWKeyerStatus {
    bool connected;
    bool simulated;
    bool presence_gate_enabled;
    bool text_tx_unlocked;
    bool has_integrated_trs_audio;
    int32_t protocol;
    char profile_id[48];
    char profile_name[96];
    char device_path[128];
    char firmware_banner[128];
    char paired_audio_hint[64];
    char last_error[160];
} KiloCWKeyerStatus;

typedef struct KiloCWQsoRecord {
    char callsign[32];
    char qso_date[16];  // YYYYMMDD
    char time_on[16];   // HHMMSS
    char time_off[16];  // HHMMSS
    char freq_mhz[24];  // e.g. "7.030"
    char band[16];      // e.g. "40m"
    char mode[16];      // "CW"
    char rst_sent[16];  // "599"
    char rst_rcvd[16];  // "599"
    char contest_id[64]; // Optional ADIF <CONTEST_ID> (e.g. "POTA", "CWT")
    char comment[256];
    char notes[1024];   // ADIF 3.1.4 <NOTES> chat transcript
} KiloCWQsoRecord;

typedef struct KiloCWOrdnanceConfig {
    bool enabled;
    char endpoint_url[256];
    char node_callsign[32];
    char team_channel[64];
} KiloCWOrdnanceConfig;

// Lifecycle
KiloCWEngineHandle* kilocw_create(int32_t sample_rate);
void kilocw_destroy(KiloCWEngineHandle* handle);

// RX Audio & DSP (200-1200 Hz)
void kilocw_set_sample_rate(KiloCWEngineHandle* handle, int32_t sample_rate);
void kilocw_process_rx_audio(KiloCWEngineHandle* handle, const float* samples, size_t count);

void kilocw_set_test_signal_enabled(KiloCWEngineHandle* handle, bool enabled);
bool kilocw_is_test_signal_enabled(const KiloCWEngineHandle* handle);
void kilocw_configure_test_signal(KiloCWEngineHandle* handle,
                                  float freq_hz,
                                  float wpm,
                                  const char* message);

size_t kilocw_drain_waterfall_rows(KiloCWEngineHandle* handle, float* out_bins, size_t max_rows);
size_t kilocw_drain_rx_text(KiloCWEngineHandle* handle, char* out_buf, size_t buf_size);
void kilocw_clear_rx(KiloCWEngineHandle* handle);

void kilocw_set_lock_frequency(KiloCWEngineHandle* handle, float freq_hz);
float kilocw_get_lock_frequency(const KiloCWEngineHandle* handle);
void kilocw_nudge_lock_frequency(KiloCWEngineHandle* handle, float delta_hz);

void kilocw_set_squelch_db(KiloCWEngineHandle* handle, float snr_db);
float kilocw_get_squelch_db(const KiloCWEngineHandle* handle);

void kilocw_set_operating_freq_mhz(KiloCWEngineHandle* handle, const char* freq_mhz);

KiloCWAudioMetrics kilocw_get_audio_metrics(const KiloCWEngineHandle* handle);
KiloCWDecoderTelemetry kilocw_get_telemetry(const KiloCWEngineHandle* handle);

// Ephemeral RAM-Only Chat-Room Transcript
size_t kilocw_get_chat_messages(const KiloCWEngineHandle* handle,
                                KiloCWChatMessage* out_msgs,
                                size_t max_msgs);
void kilocw_clear_chat(KiloCWEngineHandle* handle);
size_t kilocw_get_active_qso_notes(const KiloCWEngineHandle* handle,
                                   char* out_buf,
                                   size_t buf_size);

// TX & Keyer Registry + Presence Gate
void kilocw_set_tx_mode(KiloCWEngineHandle* handle, int32_t mode);  // 0=SendOnEnter, 1=SendAsYouType
int32_t kilocw_get_tx_mode(const KiloCWEngineHandle* handle);

void kilocw_set_tx_wpm(KiloCWEngineHandle* handle, float wpm);
float kilocw_get_tx_wpm(const KiloCWEngineHandle* handle);

void kilocw_set_farnsworth_wpm(KiloCWEngineHandle* handle, float eff_wpm);
float kilocw_get_farnsworth_wpm(const KiloCWEngineHandle* handle);

void kilocw_set_tx_sync_to_rx(KiloCWEngineHandle* handle, bool sync);
bool kilocw_get_tx_sync_to_rx(const KiloCWEngineHandle* handle);

void kilocw_set_sidetone_frequency(KiloCWEngineHandle* handle, float freq_hz);
float kilocw_get_sidetone_frequency(const KiloCWEngineHandle* handle);
void kilocw_set_sidetone_volume(KiloCWEngineHandle* handle, float volume);
float kilocw_get_sidetone_volume(const KiloCWEngineHandle* handle);

// Live Incoming Audio -> Computer Speaker Pass-Through Monitor (auto-mutes during active TX)
void kilocw_set_speaker_monitor_enabled(KiloCWEngineHandle* handle, bool enabled);
bool kilocw_is_speaker_monitor_enabled(const KiloCWEngineHandle* handle);
void kilocw_set_speaker_monitor_volume(KiloCWEngineHandle* handle, float volume);
float kilocw_get_speaker_monitor_volume(const KiloCWEngineHandle* handle);
bool kilocw_is_speaker_monitor_muted_by_tx(const KiloCWEngineHandle* handle);

void kilocw_set_keyer_presence_gate(KiloCWEngineHandle* handle, bool enabled);
bool kilocw_get_keyer_presence_gate(const KiloCWEngineHandle* handle);
bool kilocw_is_text_tx_unlocked(const KiloCWEngineHandle* handle);

void kilocw_set_simulated_kilocw_keyer(KiloCWEngineHandle* handle, bool enabled);
bool kilocw_is_simulated_kilocw_keyer(const KiloCWEngineHandle* handle);

size_t kilocw_get_keyer_profiles(const KiloCWEngineHandle* handle,
                                 KiloCWKeyerProfile* out_profiles,
                                 size_t max_profiles);
bool kilocw_connect_keyer_profile(KiloCWEngineHandle* handle,
                                  const char* device_path,
                                  const char* profile_id);
bool kilocw_auto_connect_usb_keyer(KiloCWEngineHandle* handle,
                                   const char* device_path,
                                   uint16_t vid,
                                   uint16_t pid,
                                   const char* product_name);
KiloCWKeyerStatus kilocw_get_keyer_status(const KiloCWEngineHandle* handle);

uint64_t kilocw_tx_enqueue_line(KiloCWEngineHandle* handle, const char* text);
uint64_t kilocw_tx_append_live_char(KiloCWEngineHandle* handle, char ch);
void kilocw_tx_abort(KiloCWEngineHandle* handle);
void kilocw_tx_clear_history(KiloCWEngineHandle* handle);
bool kilocw_tx_is_transmitting(const KiloCWEngineHandle* handle);
bool kilocw_tx_is_key_down(const KiloCWEngineHandle* handle);

size_t kilocw_tx_get_queue(const KiloCWEngineHandle* handle,
                           KiloCWTxItem* out_items,
                           size_t max_items);

// Legacy serial keyer helpers
bool kilocw_open_serial_keyer(KiloCWEngineHandle* handle,
                              const char* device_path,
                              int32_t backend);
void kilocw_close_serial_keyer(KiloCWEngineHandle* handle);
bool kilocw_is_serial_keyer_open(const KiloCWEngineHandle* handle);
size_t kilocw_get_serial_keyer_error(const KiloCWEngineHandle* handle,
                                     char* out_buf,
                                     size_t buf_size);

// Real-time TX sidetone audio renderer
void kilocw_render_tx_audio(KiloCWEngineHandle* handle,
                            float* out_samples,
                            size_t count,
                            int32_t sample_rate);

// ADIF 3.1.4 QSO Logger
bool kilocw_set_log_path(KiloCWEngineHandle* handle, const char* path);
bool kilocw_log_qso(KiloCWEngineHandle* handle, const KiloCWQsoRecord* record);
bool kilocw_export_adif(const KiloCWEngineHandle* handle, const char* dest_path);
bool kilocw_export_adif_by_contest(const KiloCWEngineHandle* handle,
                                   const char* dest_path,
                                   const char* contest_id);
bool kilocw_export_adif_by_date_range(const KiloCWEngineHandle* handle,
                                      const char* dest_path,
                                      const char* start_date_yyyymmdd,
                                      const char* end_date_yyyymmdd);
size_t kilocw_get_qso_count(const KiloCWEngineHandle* handle);

// Runtime Self-Healing Watchdogs
bool kilocw_check_audio_stall(const KiloCWEngineHandle* handle, int64_t timeout_ms);
void kilocw_mark_audio_stream_started(KiloCWEngineHandle* handle);
void kilocw_record_audio_recovery(KiloCWEngineHandle* handle);
uint64_t kilocw_get_watchdog_recoveries(const KiloCWEngineHandle* handle);
bool kilocw_serial_health_check(KiloCWEngineHandle* handle);
size_t kilocw_get_recent_qsos(const KiloCWEngineHandle* handle,
                              KiloCWQsoRecord* out_records,
                              size_t max_records);

// OrdnanceOS Team Sync Scaffold
void kilocw_configure_ordnance_sync(KiloCWEngineHandle* handle,
                                    const KiloCWOrdnanceConfig* cfg);
int32_t kilocw_get_ordnance_sync_state(const KiloCWEngineHandle* handle);
size_t kilocw_get_ordnance_sync_status(const KiloCWEngineHandle* handle,
                                       char* out_buf,
                                       size_t buf_size);
bool kilocw_test_ordnance_sync(KiloCWEngineHandle* handle);

// Pure utilities
void kilocw_derive_band(const char* freq_mhz, char* out_band, size_t out_size);
void kilocw_current_utc(char* out_date, size_t date_size, char* out_time, size_t time_size);

#ifdef __cplusplus
}
#endif

#endif  // KILOCW_BRIDGE_H
