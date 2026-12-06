// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 John Durham (KD8UFZ)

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

// Top-level KiloCW core engine coordinating:
//   - RX DSP pipeline (200-1200 Hz waterfall FFT + bandpass + Goertzel + adaptive CW decoder)
//   - Built-in CW Test Signal generator
//   - Profile-driven Hardware Keyer Registry + Presence Gate + TX FIFO queue + SidetoneKeyer
//   - Ephemeral RAM-only RX/TX Chat-Room Transcript linked to ADIF 3.1.4 <NOTES>
//   - ADIF 3.1.4 persistent QSO logbook
//   - OrdnanceOS Team Sync Client scaffold
class KiloCWEngine {
public:
    explicit KiloCWEngine(int sample_rate = kDefaultSampleRate);

    // --- Audio / RX ---
    void set_sample_rate(int sample_rate);
    void process_rx_audio(const float* samples, size_t count);

    void set_test_signal_enabled(bool enabled);
    bool is_test_signal_enabled() const noexcept { return test_signal_enabled_.load(); }
    void configure_test_signal(float freq_hz, float wpm, const std::string& message);

    std::vector<std::array<float, kWaterfallBins>> drain_waterfall_rows();
    std::string drain_rx_text();
    void clear_rx();

    void set_lock_frequency(float freq_hz);
    float lock_frequency() const;
    void nudge_lock_frequency(float delta_hz);

    void set_squelch_db(float snr_db);
    float squelch_db() const;

    void set_operating_freq_mhz(const std::string& freq_mhz);
    std::string operating_freq_mhz() const;

    AudioMetrics audio_metrics() const;
    DecoderTelemetry telemetry() const;

    // --- Ephemeral Session Chat Transcript (RAM-only, never persisted on exit) ---
    std::vector<ChatMessage> chat_snapshot() const;
    void clear_chat();
    std::string active_qso_chat_notes() const;

    // --- TX & Hardware Keyer Registry + Presence Gate ---
    void set_tx_mode(TxSendMode mode);
    TxSendMode tx_mode() const;

    void set_tx_wpm(float wpm);
    float tx_wpm() const;

    void set_farnsworth_wpm(float eff_wpm);
    float farnsworth_wpm() const;

    void set_tx_sync_to_rx(bool sync);
    bool tx_sync_to_rx() const noexcept { return tx_sync_to_rx_.load(); }

    void set_sidetone_frequency(float freq_hz);
    float sidetone_frequency() const;
    void set_sidetone_volume(float volume);
    float sidetone_volume() const;

    // Live Incoming RX -> Computer Speaker Pass-Through Monitor (auto-mutes during active TX)
    void set_speaker_monitor_enabled(bool enabled);
    bool is_speaker_monitor_enabled() const noexcept {
        return speaker_monitor_enabled_.load(std::memory_order_relaxed);
    }
    void set_speaker_monitor_volume(float volume);  // 0.0 .. 1.0
    float speaker_monitor_volume() const noexcept {
        return speaker_monitor_volume_.load(std::memory_order_relaxed);
    }
    bool is_speaker_monitor_muted_by_tx() const noexcept {
        return speaker_monitor_enabled_.load(std::memory_order_relaxed) && tx_is_transmitting();
    }

    // Keyer Presence Gate (locks text TX when no supported USB keyer is connected)
    void set_keyer_presence_gate_enabled(bool enabled);
    bool keyer_presence_gate_enabled() const noexcept {
        return keyer_presence_gate_enabled_.load(std::memory_order_relaxed);
    }
    bool is_text_tx_unlocked() const;

    // Simulated KiloCW Hardware Keyer for offline testing of Type C routing & presence gate
    void set_simulated_kilocw_keyer(bool enabled);
    bool is_simulated_kilocw_keyer() const noexcept {
        return simulated_keyer_enabled_.load(std::memory_order_relaxed);
    }

    const keyer::KeyerProfileRegistry& keyer_registry() const noexcept { return keyer_registry_; }

    // Connect by profile ID or auto-match from USB VID/PID + product name + port path
    bool connect_keyer_with_profile(const std::string& device_path, const std::string& profile_id);
    bool auto_connect_usb_keyer(const std::string& device_path,
                                uint16_t vid,
                                uint16_t pid,
                                const std::string& product_name);
    bool open_serial_keyer(const std::string& device_path, KeyerBackend backend);
    void close_serial_keyer();
    bool is_serial_keyer_open() const;
    std::string serial_keyer_error() const;
    KeyerStatus keyer_status() const;

    // TX FIFO Queue (respects Keyer Presence Gate)
    uint64_t tx_enqueue_line(const std::string& text);
    uint64_t tx_append_live_char(char ch);
    void tx_abort();
    void tx_clear_history();
    bool tx_is_transmitting() const;
    bool tx_is_key_down() const;
    std::vector<TxQueueItem> tx_queue_snapshot() const;

    // Render TX sidetone audio + drive hardware keyer edges + optional Test Signal
    void render_tx_audio(float* out, size_t count, int sample_rate);

    // --- ADIF 3.1.4 QSO Logger (auto-embeds active chat transcript into <NOTES>) ---
    bool set_log_path(const std::string& path);
    std::string log_path() const;
    bool log_qso(const QsoRecord& record);
    bool export_adif(const std::string& dest_path) const;
    bool export_adif_by_contest(const std::string& dest_path, const std::string& contest_id) const;
    bool export_adif_by_date_range(const std::string& dest_path,
                                   const std::string& start_date_yyyymmdd,
                                   const std::string& end_date_yyyymmdd) const;
    std::vector<QsoRecord> recent_qsos() const;
    size_t qso_count() const;

    // --- Runtime Self-Healing & Watchdogs ---
    bool check_audio_stall_ms(int64_t timeout_ms) const;
    void mark_audio_stream_started();
    void record_audio_watchdog_recovery();
    uint64_t watchdog_recovery_count() const noexcept {
        return watchdog_recoveries_.load(std::memory_order_relaxed);
    }
    bool check_serial_keyer_health();

    // --- OrdnanceOS Team Sync Scaffold ---
    void configure_ordnance_sync(const net::OrdnanceSyncConfig& cfg);
    net::OrdnanceSyncConfig ordnance_sync_config() const;
    net::OrdnanceSyncState ordnance_sync_state() const;
    std::string ordnance_sync_status_message() const;
    bool test_ordnance_sync_connection();

private:
    mutable std::mutex rx_mu_;
    dsp::RxPipeline rx_pipeline_;
    dsp::TestSignalGenerator test_gen_;
    std::vector<float> test_scratch_;
    std::deque<std::array<float, kWaterfallBins>> wf_queue_;
    std::string rx_text_buffer_;
    std::string operating_freq_mhz_ = "7.030";
    std::string operating_band_ = "40m";

    chat::ChatTranscript chat_transcript_;

    std::atomic<bool> test_signal_enabled_{false};
    std::atomic<bool> tx_sync_to_rx_{true};
    std::atomic<bool> last_tx_key_down_{false};
    std::atomic<bool> keyer_presence_gate_enabled_{true};
    std::atomic<bool> simulated_keyer_enabled_{false};
    std::atomic<bool> speaker_monitor_enabled_{false};
    std::atomic<float> speaker_monitor_volume_{0.65f};
    std::atomic<int> rx_sample_rate_{kDefaultSampleRate};
    std::atomic<int64_t> last_rx_audio_ms_{0};
    std::atomic<uint64_t> watchdog_recoveries_{0};

    dsp::MonitorRingBuffer monitor_ring_;
    std::vector<float> monitor_scratch_;
    float monitor_gain_ramp_ = 0.0f;

    keyer::KeyerProfileRegistry keyer_registry_;
    keyer::TxQueue tx_queue_;
    keyer::SidetoneKeyer sidetone_keyer_;
    keyer::SerialKeyer serial_keyer_;

    mutable std::mutex adif_mu_;
    adif::AdifLogger adif_logger_;

    net::OrdnanceSyncClient ordnance_sync_;

    static constexpr size_t kMaxBufferedWfRows = 128;
};

}  // namespace kilocw
