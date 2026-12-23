//---------------------------------------------
// @file: core/include/kilocw/kilocw_bridge.h
// @author: John Durham (KD8UFZ)
// @date: 2026-12-06
// @description: Flat C99/C11 FFI bridge exposing the KiloCW C++ core engine to SwiftUI (macOS), GTK4, and external language bindings.
// @license: SPDX-License-Identifier: GPL-3.0-or-later
//---------------------------------------------

#ifndef KILOCW_BRIDGE_H
#define KILOCW_BRIDGE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/// @brief Number of discrete frequency bins per waterfall row (matches `kilocw::kWaterfallBins`).
#define KILOCW_WATERFALL_BINS 256
/// @brief Lower frequency bound of the RX CW waterfall in Hertz.
#define KILOCW_WATERFALL_MIN_HZ 200.0f
/// @brief Upper frequency bound of the RX CW waterfall in Hertz.
#define KILOCW_WATERFALL_MAX_HZ 1200.0f

/// @brief Opaque handle encapsulating an allocated `kilocw::KiloCWEngine` C++ instance.
typedef struct KiloCWEngineHandle KiloCWEngineHandle;

/// @brief C-compatible mirror of `kilocw::AudioMetrics` carrying RX level and clipping telemetry.
typedef struct KiloCWAudioMetrics {
    /// @brief Linear root-mean-square (RMS) input amplitude in `[0.0, 1.0]`.
    float rms;
    /// @brief Linear peak-hold input amplitude in `[0.0, 1.0]`.
    float peak;
    /// @brief RMS level in dBFS (floored at -96.0 dBFS).
    float rms_db;
    /// @brief Peak level in dBFS (floored at -96.0 dBFS).
    float peak_db;
    /// @brief True while recent input samples have clipped at full scale.
    bool clipping;
} KiloCWAudioMetrics;

/// @brief C-compatible mirror of `kilocw::DecoderTelemetry` carrying live CW decoder state.
typedef struct KiloCWDecoderTelemetry {
    /// @brief Current Goertzel / bandpass lock frequency in Hertz.
    float locked_freq_hz;
    /// @brief Continuously estimated remote sender speed in words per minute (WPM).
    float estimated_wpm;
    /// @brief Estimated signal-to-noise ratio in decibels.
    float snr_db;
    /// @brief Smoothed envelope magnitude at the locked pitch.
    float signal_level;
    /// @brief Adaptive lower-percentile noise floor estimate.
    float noise_floor;
    /// @brief Active upper Schmitt-trigger key-down threshold.
    float threshold;
    /// @brief True when the debounced CW detector currently senses mark (key-down).
    bool key_down;
    /// @brief True when signal SNR exceeds squelch and tracking is locked.
    bool signal_locked;
} KiloCWDecoderTelemetry;

/// @brief C-compatible mirror of `kilocw::TxQueueItem` representing one entry in the TX FIFO queue.
typedef struct KiloCWTxItem {
    /// @brief Monotonically increasing unique queue item identifier.
    uint64_t id;
    /// @brief Item lifecycle state: `0=Queued`, `1=Sending`, `2=Sent`, `3=Aborted`.
    int32_t state;
    /// @brief Count of characters from `text` already keyed out.
    uint32_t chars_sent;
    /// @brief Null-terminated UTF-8/ASCII text payload (truncated to 255 bytes if longer).
    char text[256];
} KiloCWTxItem;

/// @brief C-compatible mirror of `kilocw::ChatMessage` representing one RX/TX session chat bubble.
typedef struct KiloCWChatMessage {
    /// @brief Monotonically increasing session message identifier.
    uint64_t id;
    /// @brief Traffic direction: `0=RX`, `1=TX`.
    int32_t direction;
    /// @brief Null-terminated UTC timestamp string formatted as `"HH:MMZ"`.
    char utc_time[16];
    /// @brief Null-terminated operating frequency string in MHz (e.g., `"7.030"`).
    char freq_mhz[24];
    /// @brief Null-terminated amateur band designation (e.g., `"40m"`).
    char band[16];
    /// @brief Null-terminated accumulated Morse text for this chat turn.
    char text[512];
} KiloCWChatMessage;

/// @brief C-compatible mirror of `kilocw::keyer::KeyerProfile` describing a supported USB keyer.
typedef struct KiloCWKeyerProfile {
    /// @brief Null-terminated unique profile identifier (e.g., `"kilocw_native"`).
    char id[48];
    /// @brief Null-terminated human-readable display name.
    char display_name[96];
    /// @brief Protocol enum: `0=None`, `1=KiloCwNative`, `2=WinKeyer`, `3=SerialDtrRts`, `4=SimulatedKiloCw`.
    int32_t protocol;
    /// @brief Serial port baud rate in bps.
    int32_t baud_rate;
    /// @brief USB Vendor ID (`0` = wildcard).
    uint16_t usb_vid;
    /// @brief USB Product ID (`0` = wildcard).
    uint16_t usb_pid;
    /// @brief True if the hardware keyer integrates a paired TRS-to-USB audio codec.
    bool has_integrated_trs_audio;
    /// @brief Null-terminated substring hint for auto-pairing the matching USB audio device.
    char paired_audio_hint[64];
} KiloCWKeyerProfile;

/// @brief C-compatible mirror of `kilocw::KeyerStatus` summarizing hardware keyer and TX gate state.
typedef struct KiloCWKeyerStatus {
    /// @brief True when a physical serial keyer or simulated keyer is connected.
    bool connected;
    /// @brief True when the offline simulated KiloCW hardware keyer is active.
    bool simulated;
    /// @brief True when the Keyer Presence Gate is enforcing hardware presence for text TX.
    bool presence_gate_enabled;
    /// @brief True when text TX is currently allowed.
    bool text_tx_unlocked;
    /// @brief True when the connected keyer provides integrated TRS-to-USB audio.
    bool has_integrated_trs_audio;
    /// @brief Active `KeyerProtocol` integer value.
    int32_t protocol;
    /// @brief Null-terminated active profile ID.
    char profile_id[48];
    /// @brief Null-terminated active profile display name.
    char profile_name[96];
    /// @brief Null-terminated OS serial device path (or `"SIMULATED"`).
    char device_path[128];
    /// @brief Null-terminated firmware identification banner returned by handshake.
    char firmware_banner[128];
    /// @brief Null-terminated substring hint for paired USB audio routing.
    char paired_audio_hint[64];
    /// @brief Null-terminated most recent serial/handshake error description.
    char last_error[160];
} KiloCWKeyerStatus;

/// @brief C-compatible mirror of `kilocw::QsoRecord` for ADIF 3.1.4 QSO logging and inspection.
typedef struct KiloCWQsoRecord {
    /// @brief Null-terminated contacted station callsign (`<CALL>`).
    char callsign[32];
    /// @brief Null-terminated UTC QSO date in `YYYYMMDD` format (`<QSO_DATE>`).
    char qso_date[16];
    /// @brief Null-terminated UTC QSO start time in `HHMMSS` format (`<TIME_ON>`).
    char time_on[16];
    /// @brief Null-terminated UTC QSO end time in `HHMMSS` format (`<TIME_OFF>`).
    char time_off[16];
    /// @brief Null-terminated frequency string in MHz, e.g. `"7.030"` (`<FREQ>`).
    char freq_mhz[24];
    /// @brief Null-terminated amateur band designation, e.g. `"40m"` (`<BAND>`).
    char band[16];
    /// @brief Null-terminated mode string, typically `"CW"` (`<MODE>`).
    char mode[16];
    /// @brief Null-terminated sent signal report, e.g. `"599"` (`<RST_SENT>`).
    char rst_sent[16];
    /// @brief Null-terminated received signal report, e.g. `"599"` (`<RST_RCVD>`).
    char rst_rcvd[16];
    /// @brief Null-terminated optional ADIF `<CONTEST_ID>` (e.g., `"POTA"`, `"CWT"`).
    char contest_id[64];
    /// @brief Null-terminated contacted operator name (`<NAME>`).
    char name[64];
    /// @brief Null-terminated contacted station QTH / location (`<QTH>`).
    char qth[96];
    /// @brief Null-terminated short single-line QSO comment (`<COMMENT>`).
    char comment[256];
    /// @brief Null-terminated multi-line QSO notes / auto-attached chat transcript (`<NOTES>`).
    char notes[1024];
} KiloCWQsoRecord;

/// @brief C-compatible mirror of `kilocw::StationProfile` for ADIF 3.1.4 auto-population.
typedef struct KiloCWStationProfile {
    char station_callsign[32];
    char operator_name[64];
    char my_gridsquare[16];
    char my_qth[96];
    char my_rig[96];
    char my_antenna[96];
    char tx_pwr[16];
    char my_cq_zone[8];
    char my_itu_zone[8];
    char timezone_mode[16];
} KiloCWStationProfile;

/// @brief C-compatible mirror of `kilocw::net::OrdnanceSyncConfig` for team sync configuration.
typedef struct KiloCWOrdnanceConfig {
    /// @brief Master enable flag for OrdnanceOS team sync.
    bool enabled;
    /// @brief Null-terminated OrdnanceOS HTTPS endpoint URL.
    char endpoint_url[256];
    /// @brief Null-terminated local node station callsign.
    char node_callsign[32];
    /// @brief Null-terminated team channel / tactical net identifier.
    char team_channel[64];
} KiloCWOrdnanceConfig;

// Lifecycle

/// @brief Allocates and initializes a new KiloCW engine instance.
/// @param sample_rate Initial audio sample rate in Hertz (defaults to 48000 if non-positive).
/// @return Newly allocated opaque engine handle; release with `kilocw_destroy()`.
KiloCWEngineHandle* kilocw_create(int32_t sample_rate);

/// @brief Destroys a KiloCW engine instance and frees all owned resources.
/// @param handle Engine handle previously returned by `kilocw_create()` (safe if `NULL`).
void kilocw_destroy(KiloCWEngineHandle* handle);

// RX Audio & DSP (200-1200 Hz)

/// @brief Updates the RX DSP pipeline and test generator sample rate.
/// @param handle Valid engine handle.
/// @param sample_rate New audio sample rate in Hertz.
void kilocw_set_sample_rate(KiloCWEngineHandle* handle, int32_t sample_rate);

/// @brief Feeds captured mono float RX audio samples into the DSP pipeline and speaker monitor ring.
/// @param handle Valid engine handle.
/// @param samples Pointer to contiguous mono float PCM samples in `[-1.0, 1.0]`.
/// @param count Number of audio samples in `samples`.
void kilocw_process_rx_audio(KiloCWEngineHandle* handle, const float* samples, size_t count);

/// @brief Enables or disables the built-in synthetic CW test signal generator.
/// @param handle Valid engine handle.
/// @param enabled `true` to activate synthetic loopback CW; `false` for live audio input.
void kilocw_set_test_signal_enabled(KiloCWEngineHandle* handle, bool enabled);

/// @brief Queries whether the synthetic CW test signal generator is enabled.
/// @param handle Valid engine handle.
/// @return `true` if test signal mode is active; `false` otherwise.
bool kilocw_is_test_signal_enabled(const KiloCWEngineHandle* handle);

/// @brief Configures the synthetic CW test signal pitch, speed, and repeating message.
/// @param handle Valid engine handle.
/// @param freq_hz Test carrier pitch in Hertz.
/// @param wpm Test Morse keying speed in words per minute.
/// @param message Null-terminated ASCII message payload (or `NULL` to keep default).
void kilocw_configure_test_signal(KiloCWEngineHandle* handle,
                                  float freq_hz,
                                  float wpm,
                                  const char* message);

/// @brief Drains queued 256-bin waterfall rows into a caller-provided flat float buffer.
/// @param handle Valid engine handle.
/// @param out_bins Output buffer with capacity for at least `max_rows * KILOCW_WATERFALL_BINS` floats.
/// @param max_rows Maximum number of rows to copy.
/// @return Number of waterfall rows written to `out_bins`.
size_t kilocw_drain_waterfall_rows(KiloCWEngineHandle* handle, float* out_bins, size_t max_rows);

/// @brief Drains newly decoded RX Morse text into a caller-provided null-terminated buffer.
/// @param handle Valid engine handle.
/// @param out_buf Destination character buffer.
/// @param buf_size Total byte capacity of `out_buf` (including null terminator).
/// @return Number of text bytes copied (excluding the trailing null terminator).
size_t kilocw_drain_rx_text(KiloCWEngineHandle* handle, char* out_buf, size_t buf_size);

/// @brief Clears buffered RX text, resets the CW decoder, and flushes queued waterfall rows.
/// @param handle Valid engine handle.
void kilocw_clear_rx(KiloCWEngineHandle* handle);

/// @brief Sets the RX bandpass and Goertzel decoder lock frequency in Hertz.
/// @param handle Valid engine handle.
/// @param freq_hz Target CW pitch in Hertz.
void kilocw_set_lock_frequency(KiloCWEngineHandle* handle, float freq_hz);

/// @brief Returns the active RX decoder lock frequency in Hertz.
/// @param handle Valid engine handle.
/// @return Current lock pitch in Hz.
float kilocw_get_lock_frequency(const KiloCWEngineHandle* handle);

/// @brief Adjusts the active RX decoder lock frequency by a signed delta in Hertz.
/// @param handle Valid engine handle.
/// @param delta_hz Frequency adjustment in Hz.
void kilocw_nudge_lock_frequency(KiloCWEngineHandle* handle, float delta_hz);

/// @brief Sets the narrowband CW filter passband width in Hertz (`50..750 Hz`).
void kilocw_set_filter_bandwidth_hz(KiloCWEngineHandle* handle, float bw_hz);

/// @brief Returns the active narrowband CW filter passband width in Hertz.
float kilocw_get_filter_bandwidth_hz(const KiloCWEngineHandle* handle);

/// @brief Snaps the RX lock frequency dead-on to the nearest identifiable CW signal peak relative to the cursor.
/// @param handle Valid engine handle.
/// @param out_snapped_hz Optional output pointer receiving the snapped frequency in Hz.
/// @return `true` if a signal peak was found and locked; `false` otherwise.
bool kilocw_snap_to_nearest_signal(KiloCWEngineHandle* handle, float* out_snapped_hz);

/// @brief Sets the RX CW decoder SNR squelch threshold in decibels.
/// @param handle Valid engine handle.
/// @param snr_db Minimum SNR above noise floor in dB.
void kilocw_set_squelch_db(KiloCWEngineHandle* handle, float snr_db);

/// @brief Returns the active RX CW decoder SNR squelch threshold in decibels.
/// @param handle Valid engine handle.
/// @return Active squelch threshold in dB.
float kilocw_get_squelch_db(const KiloCWEngineHandle* handle);

/// @brief Updates the active transceiver operating frequency string (e.g., `"7.030"`) and derives the band.
/// @param handle Valid engine handle.
/// @param freq_mhz Null-terminated frequency string in megahertz.
void kilocw_set_operating_freq_mhz(KiloCWEngineHandle* handle, const char* freq_mhz);

/// @brief Retrieves the latest RX audio level and clipping metrics snapshot.
/// @param handle Valid engine handle.
/// @return Populated `KiloCWAudioMetrics` struct (zeroed if `handle` is `NULL`).
KiloCWAudioMetrics kilocw_get_audio_metrics(const KiloCWEngineHandle* handle);

/// @brief Retrieves the latest CW decoder telemetry snapshot (WPM, SNR, levels, lock state).
/// @param handle Valid engine handle.
/// @return Populated `KiloCWDecoderTelemetry` struct (zeroed if `handle` is `NULL`).
KiloCWDecoderTelemetry kilocw_get_telemetry(const KiloCWEngineHandle* handle);

// Ephemeral RAM-Only Chat-Room Transcript

/// @brief Copies up to `max_msgs` session chat bubbles from the ephemeral RAM-only transcript.
/// @param handle Valid engine handle.
/// @param out_msgs Destination array of `KiloCWChatMessage` structs.
/// @param max_msgs Maximum number of messages to copy.
/// @return Number of messages copied into `out_msgs`.
size_t kilocw_get_chat_messages(const KiloCWEngineHandle* handle,
                                KiloCWChatMessage* out_msgs,
                                size_t max_msgs);

/// @brief Copies up to `max_msgs` currently visible chat bubbles (excluding messages hidden by viewport-only clear).
size_t kilocw_get_visible_chat_messages(const KiloCWEngineHandle* handle,
                                        KiloCWChatMessage* out_msgs,
                                        size_t max_msgs);

/// @brief Hides all currently visible chat messages from the display while keeping session history in RAM.
void kilocw_clear_visible_chat(KiloCWEngineHandle* handle);

/// @brief Permanently clears all messages from the ephemeral session chat transcript.
/// @param handle Valid engine handle.
void kilocw_clear_chat(KiloCWEngineHandle* handle);

/// @brief Formats the active unlogged QSO chat transcript snippet for ADIF 3.1.4 `<NOTES>`.
/// @param handle Valid engine handle.
/// @param out_buf Destination character buffer.
/// @param buf_size Total capacity of `out_buf` including null terminator.
/// @return Number of bytes written (excluding null terminator).
size_t kilocw_get_active_qso_notes(const KiloCWEngineHandle* handle,
                                   char* out_buf,
                                   size_t buf_size);

// TX & Keyer Registry + Presence Gate

/// @brief Sets the TX text entry mode (`0=SendOnEnter`, `1=SendAsYouType`).
/// @param handle Valid engine handle.
/// @param mode Integer representation of `kilocw::TxSendMode`.
void kilocw_set_tx_mode(KiloCWEngineHandle* handle, int32_t mode);

/// @brief Returns the active TX text entry mode (`0=SendOnEnter`, `1=SendAsYouType`).
/// @param handle Valid engine handle.
/// @return Integer representation of `kilocw::TxSendMode`.
int32_t kilocw_get_tx_mode(const KiloCWEngineHandle* handle);

/// @brief Sets the transmit Morse keying speed in words per minute.
/// @param handle Valid engine handle.
/// @param wpm Transmit speed in WPM.
void kilocw_set_tx_wpm(KiloCWEngineHandle* handle, float wpm);

/// @brief Returns the configured transmit Morse keying speed in words per minute.
/// @param handle Valid engine handle.
/// @return Active TX WPM.
float kilocw_get_tx_wpm(const KiloCWEngineHandle* handle);

/// @brief Sets the optional Farnsworth effective transmit speed (`0.0f` disables Farnsworth spacing).
/// @param handle Valid engine handle.
/// @param eff_wpm Effective spacing speed in WPM.
void kilocw_set_farnsworth_wpm(KiloCWEngineHandle* handle, float eff_wpm);

/// @brief Returns the active Farnsworth effective transmit speed (`0.0f` when disabled).
/// @param handle Valid engine handle.
/// @return Farnsworth effective WPM.
float kilocw_get_farnsworth_wpm(const KiloCWEngineHandle* handle);

/// @brief Enables or disables automatic syncing of TX sidetone frequency to the RX lock frequency.
/// @param handle Valid engine handle.
/// @param sync `true` to sync sidetone pitch with RX pitch; `false` for independent pitch.
void kilocw_set_tx_sync_to_rx(KiloCWEngineHandle* handle, bool sync);

/// @brief Queries whether TX sidetone frequency is synced to the RX lock frequency.
/// @param handle Valid engine handle.
/// @return `true` if synced; `false` otherwise.
bool kilocw_get_tx_sync_to_rx(const KiloCWEngineHandle* handle);

/// @brief Sets the TX sidetone oscillator pitch in Hertz.
/// @param handle Valid engine handle.
/// @param freq_hz Sidetone frequency in Hz.
void kilocw_set_sidetone_frequency(KiloCWEngineHandle* handle, float freq_hz);

/// @brief Returns the active TX sidetone pitch in Hertz.
/// @param handle Valid engine handle.
/// @return Sidetone frequency in Hz.
float kilocw_get_sidetone_frequency(const KiloCWEngineHandle* handle);

/// @brief Sets the built-in TX sidetone linear output volume in `[0.0, 1.0]`.
/// @param handle Valid engine handle.
/// @param volume Linear output gain factor.
void kilocw_set_sidetone_volume(KiloCWEngineHandle* handle, float volume);

/// @brief Returns the active built-in TX sidetone linear output volume in `[0.0, 1.0]`.
/// @param handle Valid engine handle.
/// @return Linear output gain factor.
float kilocw_get_sidetone_volume(const KiloCWEngineHandle* handle);

// Live Incoming Audio -> Computer Speaker Pass-Through Monitor (auto-mutes during active TX)

/// @brief Enables or disables live RX-to-speaker audio pass-through monitoring.
/// @param handle Valid engine handle.
/// @param enabled `true` to enable pass-through monitoring; `false` to mute/disable.
void kilocw_set_speaker_monitor_enabled(KiloCWEngineHandle* handle, bool enabled);

/// @brief Queries whether live RX speaker pass-through monitoring is enabled.
/// @param handle Valid engine handle.
/// @return `true` if enabled; `false` otherwise.
bool kilocw_is_speaker_monitor_enabled(const KiloCWEngineHandle* handle);

/// @brief Sets the live RX speaker monitor linear output volume in `[0.0, 1.0]`.
/// @param handle Valid engine handle.
/// @param volume Linear gain factor.
void kilocw_set_speaker_monitor_volume(KiloCWEngineHandle* handle, float volume);

/// @brief Returns the configured live RX speaker monitor linear output volume.
/// @param handle Valid engine handle.
/// @return Linear gain factor in `[0.0, 1.0]`.
float kilocw_get_speaker_monitor_volume(const KiloCWEngineHandle* handle);

/// @brief Queries whether the speaker monitor is currently auto-muted due to active TX.
/// @param handle Valid engine handle.
/// @return `true` when speaker monitor is enabled and TX is actively transmitting.
bool kilocw_is_speaker_monitor_muted_by_tx(const KiloCWEngineHandle* handle);

/// @brief Enables or disables the Keyer Presence Gate interlock for text transmission.
/// @param handle Valid engine handle.
/// @param enabled `true` to require a connected hardware/simulated keyer for text TX.
void kilocw_set_keyer_presence_gate(KiloCWEngineHandle* handle, bool enabled);

/// @brief Queries whether the Keyer Presence Gate is enabled.
/// @param handle Valid engine handle.
/// @return `true` if enabled; `false` if bypassed.
bool kilocw_get_keyer_presence_gate(const KiloCWEngineHandle* handle);

/// @brief Queries whether text transmission is currently unlocked by the Keyer Presence Gate.
/// @param handle Valid engine handle.
/// @return `true` if text TX is permitted; `false` if locked.
bool kilocw_is_text_tx_unlocked(const KiloCWEngineHandle* handle);

/// @brief Enables or disables the offline simulated KiloCW Hardware Keyer for testing.
/// @param handle Valid engine handle.
/// @param enabled `true` to simulate a connected KiloCW USB Keyer Hub; `false` to disable.
void kilocw_set_simulated_kilocw_keyer(KiloCWEngineHandle* handle, bool enabled);

/// @brief Queries whether the offline simulated KiloCW Hardware Keyer is enabled.
/// @param handle Valid engine handle.
/// @return `true` if active; `false` otherwise.
bool kilocw_is_simulated_kilocw_keyer(const KiloCWEngineHandle* handle);

/// @brief Copies up to `max_profiles` registered hardware keyer profiles from the registry.
/// @param handle Valid engine handle.
/// @param out_profiles Destination array of `KiloCWKeyerProfile` structs.
/// @param max_profiles Maximum number of profiles to copy.
/// @return Number of profiles written to `out_profiles`.
size_t kilocw_get_keyer_profiles(const KiloCWEngineHandle* handle,
                                 KiloCWKeyerProfile* out_profiles,
                                 size_t max_profiles);

/// @brief Connects the serial keyer to `device_path` using the specified registry profile ID.
/// @param handle Valid engine handle.
/// @param device_path Null-terminated OS serial port path.
/// @param profile_id Null-terminated registry profile ID (e.g., `"kilocw_native"`).
/// @return `true` if connection and protocol initialization succeeded; `false` otherwise.
bool kilocw_connect_keyer_profile(KiloCWEngineHandle* handle,
                                  const char* device_path,
                                  const char* profile_id);

/// @brief Auto-matches an attached USB serial device by VID/PID/product name and opens it.
/// @param handle Valid engine handle.
/// @param device_path Null-terminated OS serial port path.
/// @param vid USB Vendor ID.
/// @param pid USB Product ID.
/// @param product_name Null-terminated USB product descriptor string (may be `NULL`).
/// @return `true` if a profile matched and connected cleanly; `false` otherwise.
bool kilocw_auto_connect_usb_keyer(KiloCWEngineHandle* handle,
                                   const char* device_path,
                                   uint16_t vid,
                                   uint16_t pid,
                                   const char* product_name);

/// @brief Retrieves the consolidated hardware keyer and presence-gate status snapshot.
/// @param handle Valid engine handle.
/// @return Populated `KiloCWKeyerStatus` struct.
KiloCWKeyerStatus kilocw_get_keyer_status(const KiloCWEngineHandle* handle);

/// @brief Polls `\x03<char>` hand-keyed physical paddle characters from a connected KiloCW Keyer Hub and routes them to the TX chat bubble.
/// @param handle Valid engine handle.
/// @param out_buf Optional destination buffer for copied echoed characters (may be `NULL`).
/// @param buf_size Capacity of `out_buf` including null terminator.
/// @return Number of hand-keyed paddle characters echoed during this poll.
size_t kilocw_poll_keyer_paddle_echo(KiloCWEngineHandle* handle,
                                     char* out_buf,
                                     size_t buf_size);

/// @brief Sends persistent NVS configuration frames to a connected ESP32-S3 KiloCW Keyer Hub.
/// @param handle Valid engine handle.
/// @param usb_mode `"KILOCW"`, `"HID"`, or `"WINKEY"`.
/// @param hid_profile `"VBAND_CTRL"`, `"VBAND_BRACKET"`, `"VAIL_RAW"`, `"VAIL_IAMBIC"`, `"SINGLE_SPACE"`, `"SINGLE_PERIOD"`, or `"SINGLE_ENTER"`.
/// @param paddle_mode `"STRAIGHT"`, `"IAMBIC_A"`, `"IAMBIC_B"`, or `"ULTIMATIC"`.
/// @param swap_paddles `true` to swap Dit/Dah paddle polarity (`Reverse`), `false` for `Normal`.
/// @param buzzer_enabled `true` to enable local piezo sidetone buzzer (`GPIO9`).
/// @return `true` if applied to a connected (or simulated) KiloCW Keyer Hub; `false` otherwise.
bool kilocw_configure_keyer_hub(KiloCWEngineHandle* handle,
                                const char* usb_mode,
                                const char* hid_profile,
                                const char* paddle_mode,
                                bool swap_paddles,
                                bool buzzer_enabled);

/// @brief Enqueues a complete text line into the TX FIFO (respects Keyer Presence Gate).
/// @param handle Valid engine handle.
/// @param text Null-terminated ASCII text line to key.
/// @return Assigned `TxQueueItem` ID, or `0` if empty or blocked by the presence gate.
uint64_t kilocw_tx_enqueue_line(KiloCWEngineHandle* handle, const char* text);

/// @brief Appends a live character in `SendAsYouType` mode (respects Keyer Presence Gate).
/// @param handle Valid engine handle.
/// @param ch ASCII character to key immediately.
/// @return Active `TxQueueItem` ID, or `0` if ignored or blocked by the presence gate.
uint64_t kilocw_tx_append_live_char(KiloCWEngineHandle* handle, char ch);

/// @brief Immediately aborts active TX, clears queued items, and releases key-down on sidetone and hardware.
/// @param handle Valid engine handle.
void kilocw_tx_abort(KiloCWEngineHandle* handle);

/// @brief Clears completed `Sent` and `Aborted` items from the TX queue history.
/// @param handle Valid engine handle.
void kilocw_tx_clear_history(KiloCWEngineHandle* handle);

/// @brief Queries whether the TX queue is currently transmitting.
/// @param handle Valid engine handle.
/// @return `true` if transmitting; `false` when idle.
bool kilocw_tx_is_transmitting(const KiloCWEngineHandle* handle);

/// @brief Queries whether the TX key line is currently down (mark).
/// @param handle Valid engine handle.
/// @return `true` if key-down; `false` if key-up.
bool kilocw_tx_is_key_down(const KiloCWEngineHandle* handle);

/// @brief Copies up to `max_items` TX queue history, active, and pending items into `out_items`.
/// @param handle Valid engine handle.
/// @param out_items Destination array of `KiloCWTxItem` structs.
/// @param max_items Maximum number of items to copy.
/// @return Number of items written to `out_items`.
size_t kilocw_tx_get_queue(const KiloCWEngineHandle* handle,
                           KiloCWTxItem* out_items,
                           size_t max_items);

// Legacy serial keyer helpers

/// @brief Opens a serial hardware keyer using a legacy `kilocw::KeyerBackend` integer mode.
/// @param handle Valid engine handle.
/// @param device_path Null-terminated OS serial port path.
/// @param backend Integer representation of `kilocw::KeyerBackend`.
/// @return `true` if opened successfully; `false` otherwise.
bool kilocw_open_serial_keyer(KiloCWEngineHandle* handle,
                              const char* device_path,
                              int32_t backend);

/// @brief Closes any currently open serial hardware keyer cleanly.
/// @param handle Valid engine handle.
void kilocw_close_serial_keyer(KiloCWEngineHandle* handle);

/// @brief Queries whether a physical serial hardware keyer port is currently open.
/// @param handle Valid engine handle.
/// @return `true` if open; `false` otherwise.
bool kilocw_is_serial_keyer_open(const KiloCWEngineHandle* handle);

/// @brief Copies the last serial keyer error string into `out_buf`.
/// @param handle Valid engine handle.
/// @param out_buf Destination character buffer.
/// @param buf_size Capacity of `out_buf` including null terminator.
/// @return Number of error bytes written (excluding null terminator).
size_t kilocw_get_serial_keyer_error(const KiloCWEngineHandle* handle,
                                     char* out_buf,
                                     size_t buf_size);

// Real-time TX sidetone audio renderer

/// @brief Renders real-time TX sidetone and speaker-monitor audio while advancing Morse keying and hardware edges.
/// @param handle Valid engine handle.
/// @param out_samples Destination mono float output buffer.
/// @param count Number of output samples to generate.
/// @param sample_rate Active audio output sample rate in Hertz.
void kilocw_render_tx_audio(KiloCWEngineHandle* handle,
                            float* out_samples,
                            size_t count,
                            int32_t sample_rate);

// ADIF 3.1.4 QSO Logger

/// @brief Configures the persistent ADIF 3.1.4 logbook path and loads existing QSO records.
/// @param handle Valid engine handle.
/// @param path Null-terminated target `.adi` file path.
/// @return `true` if initialized and loaded cleanly; `false` on I/O error.
bool kilocw_set_log_path(KiloCWEngineHandle* handle, const char* path);

/// @brief Logs a QSO record to the persistent ADIF 3.1.4 logbook and auto-embeds active chat notes if empty.
/// @param handle Valid engine handle.
/// @param record Pointer to populated `KiloCWQsoRecord` struct.
/// @return `true` on success; `false` if `handle`/`record` is `NULL` or disk write fails.
bool kilocw_log_qso(KiloCWEngineHandle* handle, const KiloCWQsoRecord* record);

/// @brief Exports all logged QSOs to a standalone ADIF 3.1.4 file at `dest_path`.
/// @param handle Valid engine handle.
/// @param dest_path Null-terminated output `.adi` file path.
/// @return `true` on success; `false` on error.
bool kilocw_export_adif(const KiloCWEngineHandle* handle, const char* dest_path);

/// @brief Exports QSOs matching `contest_id` (case-insensitive) to a standalone ADIF 3.1.4 file.
/// @param handle Valid engine handle.
/// @param dest_path Null-terminated output `.adi` file path.
/// @param contest_id Null-terminated contest identifier filter (e.g., `"POTA"`).
/// @return `true` on success; `false` on error.
bool kilocw_export_adif_by_contest(const KiloCWEngineHandle* handle,
                                   const char* dest_path,
                                   const char* contest_id);

/// @brief Exports QSOs with `QSO_DATE` within `[start_date_yyyymmdd, end_date_yyyymmdd]` inclusive.
/// @param handle Valid engine handle.
/// @param dest_path Null-terminated output `.adi` file path.
/// @param start_date_yyyymmdd Null-terminated inclusive start date (`YYYYMMDD`), or `NULL`/empty for unbounded.
/// @param end_date_yyyymmdd Null-terminated inclusive end date (`YYYYMMDD`), or `NULL`/empty for unbounded.
/// @return `true` on success; `false` on error.
bool kilocw_export_adif_by_date_range(const KiloCWEngineHandle* handle,
                                      const char* dest_path,
                                      const char* start_date_yyyymmdd,
                                      const char* end_date_yyyymmdd);

/// @brief Returns the total number of QSOs stored in the persistent ADIF logbook.
/// @param handle Valid engine handle.
/// @return QSO count.
size_t kilocw_get_qso_count(const KiloCWEngineHandle* handle);

// Runtime Self-Healing Watchdogs

/// @brief Checks whether the RX audio capture stream has stalled beyond `timeout_ms`.
/// @param handle Valid engine handle.
/// @param timeout_ms Maximum allowed elapsed time in milliseconds without an RX audio callback.
/// @return `true` if an audio stall is detected; `false` otherwise.
bool kilocw_check_audio_stall(const KiloCWEngineHandle* handle, int64_t timeout_ms);

/// @brief Marks the RX audio stream as started/restarted, resetting the stall watchdog baseline.
/// @param handle Valid engine handle.
void kilocw_mark_audio_stream_started(KiloCWEngineHandle* handle);

/// @brief Increments the audio watchdog recovery count and refreshes the stream heartbeat.
/// @param handle Valid engine handle.
void kilocw_record_audio_recovery(KiloCWEngineHandle* handle);

/// @brief Returns the cumulative count of watchdog recoveries performed in this session.
/// @param handle Valid engine handle.
/// @return Recovery counter value.
uint64_t kilocw_get_watchdog_recoveries(const KiloCWEngineHandle* handle);

/// @brief Executes a health check and self-healing reconnect attempt on the serial hardware keyer.
/// @param handle Valid engine handle.
/// @return `true` if the serial keyer link is healthy or recovered; `false` otherwise.
bool kilocw_serial_health_check(KiloCWEngineHandle* handle);

/// @brief Copies up to `max_records` logged QSO records into `out_records`.
/// @param handle Valid engine handle.
/// @param out_records Destination array of `KiloCWQsoRecord` structs.
/// @param max_records Maximum number of records to copy.
/// @return Number of QSO records written to `out_records`.
size_t kilocw_get_recent_qsos(const KiloCWEngineHandle* handle,
                              KiloCWQsoRecord* out_records,
                              size_t max_records);

// OrdnanceOS Team Sync Scaffold

/// @brief Applies a new OrdnanceOS team synchronization configuration.
/// @param handle Valid engine handle.
/// @param cfg Pointer to populated `KiloCWOrdnanceConfig` struct.
void kilocw_configure_ordnance_sync(KiloCWEngineHandle* handle,
                                    const KiloCWOrdnanceConfig* cfg);

/// @brief Returns the active OrdnanceOS team synchronization state (`0=Disabled`, `1=ReadyStub`, `2=Connected`, `3=Error`).
/// @param handle Valid engine handle.
/// @return Integer representation of `kilocw::net::OrdnanceSyncState`.
int32_t kilocw_get_ordnance_sync_state(const KiloCWEngineHandle* handle);

/// @brief Copies the human-readable OrdnanceOS sync status message into `out_buf`.
/// @param handle Valid engine handle.
/// @param out_buf Destination character buffer.
/// @param buf_size Capacity of `out_buf` including null terminator.
/// @return Number of status bytes written (excluding null terminator).
size_t kilocw_get_ordnance_sync_status(const KiloCWEngineHandle* handle,
                                       char* out_buf,
                                       size_t buf_size);

/// @brief Validates OrdnanceOS sync configuration and tests/prepares transport readiness.
/// @param handle Valid engine handle.
/// @return `true` if ready or connected; `false` on error.
bool kilocw_test_ordnance_sync(KiloCWEngineHandle* handle);

/// @brief Updates operator/station profile defaults auto-populated into ADIF 3.1.4 QSO records.
void kilocw_set_station_profile(KiloCWEngineHandle* handle, const KiloCWStationProfile* profile);

/// @brief Sets comma-separated uppercase End-of-Turn ProSign tokens (e.g. `"K,KN,AR,SK,EE"`) for multi-line RX bubbles.
void kilocw_set_end_of_turn_prosigns(KiloCWEngineHandle* handle, const char* csv_markers);

// Diagnostic Error Reporting (GitHub Issues & Maintainer Email)

/// @brief Records a subsystem error for structured GitHub Issues / email reporting.
/// @param handle Valid engine handle.
/// @param component Subsystem identifier (e.g., `"CoreAudio"`, `"SerialKeyer"`, `"ADIF"`).
/// @param summary Short error summary.
/// @param details Technical details or exception stack/reason (may be `NULL`).
/// @param platform_info Host OS and architecture info (may be `NULL`).
void kilocw_report_error(KiloCWEngineHandle* handle,
                         const char* component,
                         const char* summary,
                         const char* details,
                         const char* platform_info);

/// @brief Clears any active recorded error report.
void kilocw_clear_error_report(KiloCWEngineHandle* handle);

/// @brief Checks whether an active error report is present.
bool kilocw_has_error_report(const KiloCWEngineHandle* handle);

/// @brief Copies a pre-filled GitHub New Issue URL for the latest error report into `out_buf`.
size_t kilocw_get_error_github_url(const KiloCWEngineHandle* handle, char* out_buf, size_t buf_size);

/// @brief Copies a pre-filled mailto: URL targeting `kilo.kilo.delta8@gmail.com` into `out_buf`.
size_t kilocw_get_error_mailto_url(const KiloCWEngineHandle* handle, char* out_buf, size_t buf_size);

/// @brief Copies the plain-text diagnostic error report into `out_buf`.
size_t kilocw_get_error_plain_text(const KiloCWEngineHandle* handle, char* out_buf, size_t buf_size);

// Pure utilities

/// @brief Derives the standard ADIF amateur radio band string from a frequency string in MHz or kHz.
/// @param freq_mhz Null-terminated frequency string in MHz (e.g., `"7.030"`) or kHz (e.g., `"7040"`).
/// @param out_band Destination buffer receiving the null-terminated band string (e.g., `"40m"`).
/// @param out_size Capacity of `out_band` including null terminator.
void kilocw_derive_band(const char* freq_mhz, char* out_band, size_t out_size);

/// @brief Validates whether a decoded token matches an ITU amateur radio callsign (including portable `/P`, `/M`, `/QRP`, `/MM`).
/// @param token Null-terminated token string.
/// @return `true` if the token is a valid callsign and not a CW ProSign/abbreviation.
bool kilocw_is_valid_callsign(const char* token);

/// @brief Retrieves the current UTC date (`YYYYMMDD`) and time (`HHMMSS`) formatted for ADIF logging.
/// @param out_date Destination buffer for null-terminated UTC date (may be `NULL`).
/// @param date_size Capacity of `out_date` including null terminator.
/// @param out_time Destination buffer for null-terminated UTC time (may be `NULL`).
/// @param time_size Capacity of `out_time` including null terminator.
void kilocw_current_utc(char* out_date, size_t date_size, char* out_time, size_t time_size);

#ifdef __cplusplus
}
#endif

#endif  // KILOCW_BRIDGE_H
