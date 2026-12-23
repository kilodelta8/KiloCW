//---------------------------------------------
// @file: core/include/kilocw/engine.hpp
// @author: John Durham (KD8UFZ)
// @date: 2026-12-06
// @description: Top-level KiloCW C++ core engine coordinating RX DSP, test signal generation, hardware keyers, TX FIFO, chat transcript, ADIF logging, watchdogs, and OrdnanceOS sync.
// @license: SPDX-License-Identifier: GPL-3.0-or-later
//---------------------------------------------

#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <mutex>
#include <string>
#include <vector>

#include "kilocw/adif/adif_logger.hpp"
#include "kilocw/chat/chat_transcript.hpp"
#include "kilocw/diagnostics/error_reporter.hpp"
#include "kilocw/dsp/monitor_ring.hpp"
#include "kilocw/dsp/rx_pipeline.hpp"
#include "kilocw/dsp/test_signal.hpp"
#include "kilocw/keyer/keyer_registry.hpp"
#include "kilocw/keyer/serial_keyer.hpp"
#include "kilocw/keyer/sidetone_keyer.hpp"
#include "kilocw/keyer/tx_queue.hpp"
#include "kilocw/net/ordnance_sync.hpp"
#include "kilocw/types.hpp"

namespace kilocw {

/// @brief Top-level KiloCW core engine coordinating all RX, TX, hardware, logging, and sync subsystems.
/// @details Acts as the thread-safe facade invoked by both C++ clients and the C ABI bridge (`kilocw_bridge.h`).
/// Integrates:
///   - RX DSP pipeline (200-1200 Hz waterfall FFT + cascaded narrow bandpass + Goertzel + adaptive CW decoder)
///   - Built-in deterministic CW Test Signal generator
///   - Live RX-to-speaker pass-through monitor with automatic TX muting and click-free gain ramping
///   - Profile-driven Hardware Keyer Registry + Keyer Presence Gate + TX FIFO queue + `SidetoneKeyer` + `SerialKeyer`
///   - Ephemeral RAM-only RX/TX Chat-Room Transcript linked to ADIF 3.1.4 `<NOTES>`
///   - Persistent atomic ADIF 3.1.4 QSO logbook
///   - Runtime audio-stall and serial-link self-healing watchdogs
///   - OrdnanceOS Team Sync client scaffold
class KiloCWEngine {
public:
    /// @brief Constructs the engine and wires internal DSP, TX queue, chat transcript, and sidetone callbacks.
    /// @param sample_rate Initial audio sample rate in Hertz (default `kDefaultSampleRate`).
    explicit KiloCWEngine(int sample_rate = kDefaultSampleRate);

    // --- Audio / RX ---

    /// @brief Updates the RX pipeline and test generator sample rate.
    /// @param sample_rate Audio sample rate in Hertz.
    void set_sample_rate(int sample_rate);

    /// @brief Feeds captured mono float RX audio samples into the DSP pipeline and speaker monitor ring buffer.
    /// @details Updates the audio watchdog heartbeat timestamp and pushes audio to `monitor_ring_`
    /// when speaker pass-through monitoring is enabled. When test-signal mode is active, hardware input
    /// is bypassed in favor of `test_gen_`.
    /// @param samples Pointer to mono float PCM input samples in `[-1.0, 1.0]`.
    /// @param count Number of samples in the input buffer.
    void process_rx_audio(const float* samples, size_t count);

    /// @brief Enables or disables the built-in synthetic CW loopback test signal generator.
    /// @param enabled `true` to inject synthetic CW + HF noise instead of live audio input.
    void set_test_signal_enabled(bool enabled);

    /// @brief Returns whether the built-in CW test signal generator is currently active.
    /// @return `true` if test signal mode is enabled; `false` otherwise.
    bool is_test_signal_enabled() const noexcept { return test_signal_enabled_.load(); }

    /// @brief Configures the synthetic CW test signal tone pitch, speed, and looping message.
    /// @param freq_hz Synthetic CW pitch in Hertz.
    /// @param wpm Synthetic keying speed in words per minute.
    /// @param message ASCII text message to loop in Morse code.
    void configure_test_signal(float freq_hz, float wpm, const std::string& message);

    /// @brief Drains all pending 256-bin waterfall spectral rows queued since the previous call.
    /// @return Vector of waterfall rows in chronological order.
    std::vector<std::array<float, kWaterfallBins>> drain_waterfall_rows();

    /// @brief Drains newly decoded RX Morse text accumulated since the previous call.
    /// @return Concatenated decoded text string (empty if nothing new arrived).
    std::string drain_rx_text();

    /// @brief Clears buffered RX text, resets the DSP decoder state, and flushes pending waterfall rows.
    void clear_rx();

    /// @brief Sets the RX bandpass and Goertzel lock frequency in Hertz.
    /// @details When `tx_sync_to_rx_` is enabled, also synchronizes sidetone pitch (and hardware sidetone).
    /// @param freq_hz Desired lock frequency in Hz.
    void set_lock_frequency(float freq_hz);

    /// @brief Returns the current RX decoder lock frequency in Hertz.
    /// @return Active lock pitch in Hz.
    float lock_frequency() const;

    /// @brief Shifts the active RX lock frequency by a signed delta in Hertz (for fine tuning / scroll wheel).
    /// @param delta_hz Frequency offset in Hz (positive or negative).
    void nudge_lock_frequency(float delta_hz);

    /// @brief Sets the narrowband CW filter passband width in Hertz (`50..750 Hz`).
    /// @param bw_hz Filter passband width in Hz.
    void set_filter_bandwidth_hz(float bw_hz);

    /// @brief Returns the active narrowband CW filter passband width in Hertz.
    float filter_bandwidth_hz() const;

    /// @brief Locates the nearest identifiable CW signal peak above noise relative to the current cursor
    ///        and tunes the lock frequency dead-on to that signal peak.
    /// @param out_snapped_hz Receives the locked signal frequency in Hz if a peak was detected.
    /// @return `true` if a signal peak was found and locked; `false` otherwise.
    bool snap_to_nearest_signal(float& out_snapped_hz);

    /// @brief Sets the RX CW decoder SNR squelch threshold in decibels.
    /// @param snr_db Minimum SNR above noise floor in dB.
    void set_squelch_db(float snr_db);

    /// @brief Returns the active RX CW decoder SNR squelch threshold in decibels.
    /// @return Active squelch threshold in dB.
    float squelch_db() const;

    /// @brief Updates the active transceiver operating frequency string and automatically derives the amateur band.
    /// @param freq_mhz Operating frequency in megahertz (e.g., `"7.030"`).
    void set_operating_freq_mhz(const std::string& freq_mhz);

    /// @brief Returns the current operating frequency string in megahertz.
    /// @return Active frequency string (e.g., `"7.030"`).
    std::string operating_freq_mhz() const;

    /// @brief Returns the latest RX audio level and clipping telemetry snapshot.
    /// @return Copy of `AudioMetrics`.
    AudioMetrics audio_metrics() const;

    /// @brief Returns the latest RX CW decoder telemetry snapshot (WPM, SNR, lock state, levels).
    /// @return Copy of `DecoderTelemetry`.
    DecoderTelemetry telemetry() const;

    // --- Ephemeral Session Chat Transcript (RAM-only, never persisted on exit) ---

    /// @brief Returns a thread-safe snapshot of all RX/TX chat bubbles in the current session.
    /// @return Vector of `ChatMessage` entries.
    std::vector<ChatMessage> chat_snapshot() const;

    /// @brief Returns only the currently visible chat bubbles (excluding messages hidden by viewport-only clear).
    std::vector<ChatMessage> visible_chat_snapshot() const;

    /// @brief Hides all currently visible chat messages from the display without deleting session history.
    void clear_visible_chat();

    /// @brief Wipes all messages from the ephemeral session chat transcript (both visible and underlying session history).
    void clear_chat();

    /// @brief Formats the chat transcript accumulated since the last logged QSO for ADIF 3.1.4 `<NOTES>`.
    /// @return Multi-line formatted transcript snippet.
    std::string active_qso_chat_notes() const;

    /// @brief Updates the set of CW ProSign tokens that mark end-of-turn for multi-line RX chat bubbles.
    /// @param markers Uppercase ProSign codes (e.g. `{"K", "KN", "AR", "SK", "EE"}`).
    void set_end_of_turn_prosigns(const std::vector<std::string>& markers);

    // --- TX & Hardware Keyer Registry + Presence Gate ---

    /// @brief Sets the TX queue entry mode (`SendOnEnter` or `SendAsYouType`).
    /// @param mode Desired `TxSendMode`.
    void set_tx_mode(TxSendMode mode);

    /// @brief Returns the active TX queue entry mode.
    /// @return Current `TxSendMode`.
    TxSendMode tx_mode() const;

    /// @brief Sets the transmit keying speed in WPM and forwards it to any connected hardware keyer.
    /// @param wpm Transmit speed in words per minute.
    void set_tx_wpm(float wpm);

    /// @brief Returns the configured transmit keying speed in WPM.
    /// @return Active TX WPM.
    float tx_wpm() const;

    /// @brief Sets the optional Farnsworth effective transmit speed (`0` disables Farnsworth spacing).
    /// @param eff_wpm Effective WPM or `0.0f` for standard timing.
    void set_farnsworth_wpm(float eff_wpm);

    /// @brief Returns the active Farnsworth effective speed (`0.0f` when disabled).
    /// @return Farnsworth effective WPM.
    float farnsworth_wpm() const;

    /// @brief Enables or disables automatic synchronization of TX sidetone pitch to the RX lock frequency.
    /// @param sync `true` to keep sidetone frequency locked to RX pitch; `false` for independent pitch.
    void set_tx_sync_to_rx(bool sync);

    /// @brief Returns whether TX sidetone frequency tracks the RX lock frequency.
    /// @return `true` if synchronized; `false` otherwise.
    bool tx_sync_to_rx() const noexcept { return tx_sync_to_rx_.load(); }

    /// @brief Sets the built-in (and hardware) TX sidetone frequency in Hertz.
    /// @param freq_hz Sidetone pitch in Hz.
    void set_sidetone_frequency(float freq_hz);

    /// @brief Returns the active TX sidetone frequency in Hertz.
    /// @return Sidetone pitch in Hz.
    float sidetone_frequency() const;

    /// @brief Sets the built-in TX sidetone linear output volume in `[0.0, 1.0]`.
    /// @param volume Linear gain factor.
    void set_sidetone_volume(float volume);

    /// @brief Returns the active built-in TX sidetone linear output volume.
    /// @return Linear volume in `[0.0, 1.0]`.
    float sidetone_volume() const;

    // Live Incoming RX -> Computer Speaker Pass-Through Monitor (auto-mutes during active TX)

    /// @brief Enables or disables live pass-through of incoming RX audio to the computer speaker.
    /// @note Automatically mutes with a smooth ramp whenever TX is actively transmitting.
    /// @param enabled `true` to enable speaker monitor pass-through; `false` to disable.
    void set_speaker_monitor_enabled(bool enabled);

    /// @brief Returns whether the user has enabled live RX speaker pass-through monitoring.
    /// @return `true` if enabled; `false` otherwise.
    bool is_speaker_monitor_enabled() const noexcept {
        return speaker_monitor_enabled_.load(std::memory_order_relaxed);
    }

    /// @brief Sets the speaker pass-through monitor gain in `[0.0, 1.0]`.
    /// @param volume Linear monitor output gain (clamped to `[0.0, 1.0]`).
    void set_speaker_monitor_volume(float volume);

    /// @brief Returns the configured speaker pass-through monitor volume in `[0.0, 1.0]`.
    /// @return Linear monitor gain.
    float speaker_monitor_volume() const noexcept {
        return speaker_monitor_volume_.load(std::memory_order_relaxed);
    }

    /// @brief Returns whether the speaker monitor is currently auto-muted because TX is transmitting.
    /// @return `true` if speaker monitoring is enabled AND `tx_is_transmitting()` is currently true.
    bool is_speaker_monitor_muted_by_tx() const noexcept {
        return speaker_monitor_enabled_.load(std::memory_order_relaxed) && tx_is_transmitting();
    }

    // Keyer Presence Gate (locks text TX when no supported USB keyer is connected)

    /// @brief Enables or disables the Keyer Presence Gate safety interlock.
    /// @details When enabled, `tx_enqueue_line()` and `tx_append_live_char()` reject text TX
    /// unless a physical USB hardware keyer or simulated KiloCW keyer is connected.
    /// @param enabled `true` to enforce hardware presence gating; `false` to allow sidetone-only practice TX.
    void set_keyer_presence_gate_enabled(bool enabled);

    /// @brief Returns whether the Keyer Presence Gate is currently enabled.
    /// @return `true` if enabled; `false` if bypassed.
    bool keyer_presence_gate_enabled() const noexcept {
        return keyer_presence_gate_enabled_.load(std::memory_order_relaxed);
    }

    /// @brief Returns whether text transmission is currently permitted by the Keyer Presence Gate.
    /// @return `true` if gate is disabled, a serial keyer is open, or simulated keyer mode is enabled.
    bool is_text_tx_unlocked() const;

    // Simulated KiloCW Hardware Keyer for offline testing of Type C routing & presence gate

    /// @brief Enables or disables the offline simulated KiloCW Hardware Keyer for testing.
    /// @param enabled `true` to simulate a connected KiloCW USB Keyer Hub; `false` to disable.
    void set_simulated_kilocw_keyer(bool enabled);

    /// @brief Returns whether the simulated KiloCW Hardware Keyer is active.
    /// @return `true` if simulated keyer mode is enabled; `false` otherwise.
    bool is_simulated_kilocw_keyer() const noexcept {
        return simulated_keyer_enabled_.load(std::memory_order_relaxed);
    }

    /// @brief Returns a read-only reference to the declarative hardware keyer profile registry.
    /// @return Const reference to `keyer_registry_`.
    const keyer::KeyerProfileRegistry& keyer_registry() const noexcept { return keyer_registry_; }

    // Connect by profile ID or auto-match from USB VID/PID + product name + port path

    /// @brief Connects the serial keyer to `device_path` using the profile identified by `profile_id`.
    /// @param device_path OS serial port path.
    /// @param profile_id Registry profile identifier (e.g., `"kilocw_native"`, `"k1el_winkeyer"`).
    /// @return `true` if profile lookup, serial open, and handshake succeeded; `false` otherwise.
    bool connect_keyer_with_profile(const std::string& device_path, const std::string& profile_id);

    /// @brief Automatically matches an attached USB serial port against `keyer_registry_` and opens it.
    /// @param device_path OS serial port path.
    /// @param vid Attached USB Vendor ID.
    /// @param pid Attached USB Product ID.
    /// @param product_name USB product name string reported by the OS.
    /// @return `true` if a matching profile was found and opened cleanly; `false` otherwise.
    bool auto_connect_usb_keyer(const std::string& device_path,
                                uint16_t vid,
                                uint16_t pid,
                                const std::string& product_name);

    /// @brief Opens the serial keyer using a legacy `KeyerBackend` mode at 115200 baud.
    /// @param device_path OS serial port path.
    /// @param backend Legacy keying backend selection.
    /// @return `true` if opened successfully; `false` otherwise.
    bool open_serial_keyer(const std::string& device_path, KeyerBackend backend);

    /// @brief Closes the active serial hardware keyer cleanly (releasing key/PTT first).
    void close_serial_keyer();

    /// @brief Returns whether a physical serial hardware keyer is currently open.
    /// @return `true` if open; `false` otherwise.
    bool is_serial_keyer_open() const;

    /// @brief Returns the last error string reported by the serial hardware keyer driver.
    /// @return Error description string (empty if no error).
    std::string serial_keyer_error() const;

    /// @brief Attaches or detaches an optional platform-native `hal::KeyerDriver` (e.g. Win32 OVERLAPPED serial keyer).
    /// @param driver Non-owning pointer to a platform keyer driver, or `nullptr` to detach.
    void set_external_keyer(hal::KeyerDriver* driver);

    /// @brief Returns a complete consolidated `KeyerStatus` snapshot for UI indicators and gating.
    /// @return Populated `KeyerStatus` struct.
    KeyerStatus keyer_status() const;

    /// @brief Polls `\x03<char>` locally hand-keyed paddle echoes from the connected KiloCW Keyer Hub and appends them to the TX chat bubble.
    /// @return Newly received hand-keyed characters (empty if none arrived).
    std::string poll_keyer_paddle_echo();

    /// @brief Injects externally received hand-keyed paddle echo characters (e.g. from Windows Win32 serial HAL or unit tests) into the TX chat bubble.
    /// @param text Decoded physical paddle characters.
    void inject_paddle_echo_text(const std::string& text);

    /// @brief Pushes multi-mode USB/HID/paddle/buzzer settings to a connected ESP32-S3 KiloCW Keyer Hub (persisted in firmware NVS).
    /// @param usb_mode Target USB mode (`"KILOCW"`, `"HID"`, `"WINKEY"`).
    /// @param hid_profile Target HID mapping (`"VBAND_CTRL"`, `"VBAND_BRACKET"`, `"VAIL_RAW"`, `"VAIL_IAMBIC"`, `"SINGLE_SPACE"`, `"SINGLE_PERIOD"`, `"SINGLE_ENTER"`).
    /// @param paddle_mode Target onboard keyer mode (`"STRAIGHT"`, `"IAMBIC_A"`, `"IAMBIC_B"`, `"ULTIMATIC"`).
    /// @param swap_paddles `true` to swap Dit/Dah paddles, `false` for normal polarity.
    /// @param buzzer_enabled `true` to enable local piezo sidetone buzzer (`GPIO9`).
    /// @return `true` if sent to a connected KiloCW Keyer Hub (or simulated keyer); `false` if disconnected.
    bool configure_keyer_hub(const std::string& usb_mode,
                             const std::string& hid_profile,
                             const std::string& paddle_mode,
                             bool swap_paddles,
                             bool buzzer_enabled);

    // TX FIFO Queue (respects Keyer Presence Gate)

    /// @brief Enqueues a complete line of text into the TX FIFO (blocked if Keyer Presence Gate is locked).
    /// @param text Line of text to transmit in Morse code.
    /// @return Assigned `TxQueueItem::id`, or `0` if rejected by the presence gate or empty.
    uint64_t tx_enqueue_line(const std::string& text);

    /// @brief Appends a live character in `SendAsYouType` mode (blocked if Keyer Presence Gate is locked).
    /// @param ch Typed ASCII character to key.
    /// @return Active `TxQueueItem::id`, or `0` if rejected by the presence gate or invalid.
    uint64_t tx_append_live_char(char ch);

    /// @brief Immediately aborts active transmission, clears queued lines, and forces both sidetone and hardware key-up.
    void tx_abort();

    /// @brief Clears completed `Sent` and `Aborted` items from the TX queue history.
    void tx_clear_history();

    /// @brief Returns whether the TX state machine is currently transmitting.
    /// @return `true` if actively transmitting; `false` when idle.
    bool tx_is_transmitting() const;

    /// @brief Returns whether the TX key line is currently down (mark).
    /// @return `true` if key-down; `false` if key-up.
    bool tx_is_key_down() const;

    /// @brief Returns a thread-safe snapshot of all TX queue history, active, and pending items.
    /// @return Vector of `TxQueueItem` structs.
    std::vector<TxQueueItem> tx_queue_snapshot() const;

    /// @brief Real-time audio output render callback: advances TX timing, drives hardware keyer edges,
    ///        synthesizes sidetone, mixes live RX speaker monitor (with auto-mute), and optionally steps the test signal.
    /// @param out Destination mono float PCM output buffer.
    /// @param count Number of output samples to render.
    /// @param sample_rate Active audio output sample rate in Hertz.
    void render_tx_audio(float* out, size_t count, int sample_rate);

    // --- ADIF 3.1.4 QSO Logger (auto-embeds active chat transcript into <NOTES>) ---

    /// @brief Configures the persistent ADIF 3.1.4 logbook path and loads existing QSO records.
    /// @param path Target `.adi` file path.
    /// @return `true` if initialized and loaded cleanly; `false` on I/O failure.
    bool set_log_path(const std::string& path);

    /// @brief Configures operator/station metadata auto-populated into every ADIF 3.1.4 export & logged QSO.
    /// @param profile Operator station profile.
    void set_station_profile(const StationProfile& profile);

    /// @brief Returns the active operator station profile.
    StationProfile station_profile() const;

    /// @brief Returns the active persistent ADIF logbook file path.
    /// @return Logbook file path string.
    std::string log_path() const;

    /// @brief Commits a QSO record to the persistent ADIF logbook, auto-attaching active chat notes and notifying OrdnanceOS sync.
    /// @details If `record.notes` is empty, automatically embeds `chat_transcript_.format_active_qso_notes()`,
    /// advances the QSO chat boundary on success, and invokes `ordnance_sync_.publish_qso()`.
    /// @param record QSO metadata entered by the operator.
    /// @return `true` if logged and persisted cleanly; `false` on I/O error.
    bool log_qso(const QsoRecord& record);

    /// @brief Exports all logged QSOs to a standalone ADIF 3.1.4 file.
    /// @param dest_path Destination `.adi` file path.
    /// @return `true` on success; `false` on error.
    bool export_adif(const std::string& dest_path) const;

    /// @brief Exports only QSOs matching `contest_id` (case-insensitive) to a standalone ADIF file.
    /// @param dest_path Destination `.adi` file path.
    /// @param contest_id Contest identifier filter (e.g. `"POTA"`).
    /// @return `true` on success; `false` on error.
    bool export_adif_by_contest(const std::string& dest_path, const std::string& contest_id) const;

    /// @brief Exports only QSOs within `[start_date_yyyymmdd, end_date_yyyymmdd]` inclusive to a standalone ADIF file.
    /// @param dest_path Destination `.adi` file path.
    /// @param start_date_yyyymmdd Inclusive start date (`YYYYMMDD`).
    /// @param end_date_yyyymmdd Inclusive end date (`YYYYMMDD`).
    /// @return `true` on success; `false` on error.
    bool export_adif_by_date_range(const std::string& dest_path,
                                   const std::string& start_date_yyyymmdd,
                                   const std::string& end_date_yyyymmdd) const;

    /// @brief Returns a copy of logged QSO records for UI logbook display.
    /// @return Vector of `QsoRecord` structs.
    std::vector<QsoRecord> recent_qsos() const;

    /// @brief Returns the total number of logged QSOs in the persistent logbook.
    /// @return QSO count.
    size_t qso_count() const;

    // --- Runtime Self-Healing & Watchdogs ---

    /// @brief Checks whether the RX audio capture stream has stalled for longer than `timeout_ms`.
    /// @param timeout_ms Maximum tolerated silence/inactivity gap in milliseconds.
    /// @return `true` if no RX audio callback has arrived within `timeout_ms` (and stream was started); `false` otherwise.
    bool check_audio_stall_ms(int64_t timeout_ms) const;

    /// @brief Records the current monotonic timestamp when an RX audio input stream starts or restarts.
    void mark_audio_stream_started();

    /// @brief Increments the cumulative watchdog recovery counter and refreshes the audio heartbeat timestamp.
    void record_audio_watchdog_recovery();

    /// @brief Returns the total number of self-healing watchdog recoveries performed during this session.
    /// @return Cumulative recovery count.
    uint64_t watchdog_recovery_count() const noexcept {
        return watchdog_recoveries_.load(std::memory_order_relaxed);
    }

    /// @brief Runs the serial hardware keyer health check and attempts automatic reconnection if dropped.
    /// @return `true` if the serial keyer link is healthy or recovered; `false` otherwise.
    bool check_serial_keyer_health();

    // --- OrdnanceOS Team Sync Scaffold ---

    /// @brief Configures the OrdnanceOS team synchronization client.
    /// @param cfg New `OrdnanceSyncConfig` settings.
    void configure_ordnance_sync(const net::OrdnanceSyncConfig& cfg);

    /// @brief Returns a copy of the active OrdnanceOS team synchronization configuration.
    /// @return Active `OrdnanceSyncConfig`.
    net::OrdnanceSyncConfig ordnance_sync_config() const;

    /// @brief Returns the active OrdnanceOS team synchronization readiness state.
    /// @return Current `OrdnanceSyncState`.
    net::OrdnanceSyncState ordnance_sync_state() const;

    /// @brief Returns the human-readable OrdnanceOS team sync status banner.
    /// @return Status description string.
    std::string ordnance_sync_status_message() const;

    /// @brief Validates OrdnanceOS sync configuration and tests transport readiness.
    /// @return `true` if ready/connected; `false` on error.
    bool test_ordnance_sync_connection();

    // --- Diagnostic Error Reporting (GitHub Issues & Maintainer Email) ---

    /// @brief Records a subsystem diagnostic error for user reporting via GitHub Issues or email.
    void report_error(const std::string& component,
                      const std::string& summary,
                      const std::string& details,
                      const std::string& platform_info);

    /// @brief Clears the currently stored diagnostic error report.
    void clear_error_report();

    /// @brief Returns true if an active error report is stored.
    bool has_error_report() const;

    /// @brief Returns a thread-safe copy of the latest diagnostic ErrorReport.
    diagnostics::ErrorReport latest_error_report() const;

    /// @brief Builds a pre-filled GitHub New Issue URL for the latest error report.
    std::string latest_error_github_url() const;

    /// @brief Builds a pre-filled mailto: URL targeting kilo.kilo.delta8@gmail.com.
    std::string latest_error_mailto_url() const;

    /// @brief Formats the latest diagnostic report as plain text for clipboard or stderr.
    std::string latest_error_plain_text() const;

private:
    /// @brief Mutex protecting RX pipeline state, waterfall queue, decoded text buffer, and operating frequency.
    mutable std::mutex rx_mu_;
    /// @brief Complete RX DSP pipeline (metering, decimated FFT, narrow bandpass, Goertzel, CW decoder).
    dsp::RxPipeline rx_pipeline_;
    /// @brief Deterministic built-in CW loopback test signal generator.
    dsp::TestSignalGenerator test_gen_;
    /// @brief Reusable scratch buffer holding synthesized test-signal audio blocks.
    std::vector<float> test_scratch_;
    /// @brief Bounded FIFO of rendered 256-bin waterfall rows awaiting UI consumption.
    std::deque<std::array<float, kWaterfallBins>> wf_queue_;
    /// @brief Accumulated decoded RX Morse text awaiting UI drain.
    std::string rx_text_buffer_;
    /// @brief Active operating frequency string in megahertz (default `"7.030"`).
    std::string operating_freq_mhz_ = "7.030";
    /// @brief Amateur band derived from `operating_freq_mhz_` (default `"40m"`).
    std::string operating_band_ = "40m";
    /// @brief Audio pitch anchored when the active RX bubble began (used to detect significant retunes).
    float last_bubble_freq_hz_ = kDefaultSidetoneHz;

    /// @brief Ephemeral RAM-only session RX/TX chat transcript buffer.
    chat::ChatTranscript chat_transcript_;

    /// @brief Atomic switch enabling synthetic CW test signal injection.
    std::atomic<bool> test_signal_enabled_{false};
    /// @brief Atomic switch locking TX sidetone frequency to the RX decoder lock pitch.
    std::atomic<bool> tx_sync_to_rx_{true};
    /// @brief Last key-down state pushed to `serial_keyer_` for edge-change detection.
    std::atomic<bool> last_tx_key_down_{false};
    /// @brief Atomic switch enforcing the hardware Keyer Presence Gate on text TX.
    std::atomic<bool> keyer_presence_gate_enabled_{true};
    /// @brief Atomic switch enabling the offline simulated KiloCW hardware keyer.
    std::atomic<bool> simulated_keyer_enabled_{false};
    /// @brief Atomic switch enabling live RX-to-speaker pass-through monitoring.
    std::atomic<bool> speaker_monitor_enabled_{false};
    /// @brief Atomic linear speaker pass-through monitor volume (`0.0 .. 1.0`).
    std::atomic<float> speaker_monitor_volume_{0.65f};
    /// @brief Cached RX audio sample rate in Hertz for cross-thread access.
    std::atomic<int> rx_sample_rate_{kDefaultSampleRate};
    /// @brief Monotonic timestamp (ms) of the last RX audio input callback for stall detection.
    std::atomic<int64_t> last_rx_audio_ms_{0};
    /// @brief Total count of runtime audio/serial self-healing recoveries performed.
    std::atomic<uint64_t> watchdog_recoveries_{0};

    /// @brief Lock-free SPSC ring buffer passing live RX audio to the TX/speaker output callback.
    dsp::MonitorRingBuffer monitor_ring_;
    /// @brief Reusable output-thread scratch buffer for popping speaker monitor samples.
    std::vector<float> monitor_scratch_;
    /// @brief Smooth linear gain ramp `[0.0, 1.0]` preventing clicks when speaker monitor mutes/unmutes on TX.
    float monitor_gain_ramp_ = 0.0f;

    /// @brief Declarative registry of supported USB hardware keyer profiles.
    keyer::KeyerProfileRegistry keyer_registry_;
    /// @brief Thread-safe FIFO transmit text queue and Morse timing state machine.
    keyer::TxQueue tx_queue_;
    /// @brief Built-in raised-cosine software audio sidetone generator.
    keyer::SidetoneKeyer sidetone_keyer_;
    /// @brief POSIX serial hardware keyer driver (KiloCW Native, WinKeyer, DTR/RTS).
    keyer::SerialKeyer serial_keyer_;
    /// @brief Optional non-owning platform-native keyer driver (e.g. Windows Win32 OVERLAPPED COM keyer).
    std::atomic<hal::KeyerDriver*> external_keyer_{nullptr};

    /// @brief Mutex serializing ADIF logbook reads, writes, and filtered exports.
    mutable std::mutex adif_mu_;
    /// @brief Persistent ADIF 3.1.4 QSO logbook serializer and file store.
    adif::AdifLogger adif_logger_;

    /// @brief OrdnanceOS team synchronization client scaffold.
    net::OrdnanceSyncClient ordnance_sync_;

    /// @brief Centralized diagnostic error reporter targeting GitHub Issues and maintainer email.
    diagnostics::ErrorReporter error_reporter_;

    /// @brief Maximum number of waterfall rows retained in `wf_queue_` if the UI pauses polling.
    static constexpr size_t kMaxBufferedWfRows = 128;
};

}  // namespace kilocw
