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
#include "kilocw/dsp/rx_pipeline.hpp"
#include "kilocw/dsp/test_signal.hpp"
#include "kilocw/keyer/serial_keyer.hpp"
#include "kilocw/keyer/sidetone_keyer.hpp"
#include "kilocw/keyer/tx_queue.hpp"
#include "kilocw/types.hpp"

namespace kilocw {

// Top-level KiloCW core engine coordinating:
//   - RX DSP pipeline (waterfall FFT + bandpass + Goertzel + adaptive CW decoder)
//   - Built-in CW Test Signal generator
//   - TX FIFO queue + SidetoneKeyer + optional SerialKeyer
//   - ADIF 3.1.4 persistent QSO logbook
class KiloCWEngine {
public:
    explicit KiloCWEngine(int sample_rate = kDefaultSampleRate);

    // --- Audio / RX ---
    void set_sample_rate(int sample_rate);
    void process_rx_audio(const float* samples, size_t count);

    // Built-in loopback/test CW generator (700 Hz "CQ CQ DE KD8UFZ KD8UFZ K")
    void set_test_signal_enabled(bool enabled);
    bool is_test_signal_enabled() const noexcept { return test_signal_enabled_.load(); }
    void configure_test_signal(float freq_hz, float wpm, const std::string& message);

    // Pull latest waterfall rows generated since last drain (each row has kWaterfallBins floats in dB).
    std::vector<std::array<float, kWaterfallBins>> drain_waterfall_rows();

    // Pull newly decoded RX text since last drain.
    std::string drain_rx_text();
    void clear_rx();

    void set_lock_frequency(float freq_hz);
    float lock_frequency() const;
    void nudge_lock_frequency(float delta_hz);

    void set_squelch_db(float snr_db);
    float squelch_db() const;

    AudioMetrics audio_metrics() const;
    DecoderTelemetry telemetry() const;

    // --- TX & Keyer ---
    void set_tx_mode(TxSendMode mode);
    TxSendMode tx_mode() const;

    void set_tx_wpm(float wpm);
    float tx_wpm() const;

    void set_tx_sync_to_rx(bool sync);
    bool tx_sync_to_rx() const noexcept { return tx_sync_to_rx_.load(); }

    void set_sidetone_frequency(float freq_hz);
    float sidetone_frequency() const;
    void set_sidetone_volume(float volume);
    float sidetone_volume() const;

    uint64_t tx_enqueue_line(const std::string& text);
    uint64_t tx_append_live_char(char ch);
    void tx_abort();
    void tx_clear_history();
    bool tx_is_transmitting() const;
    bool tx_is_key_down() const;
    std::vector<TxQueueItem> tx_queue_snapshot() const;

    // External serial keyer control
    bool open_serial_keyer(const std::string& device_path, KeyerBackend backend);
    void close_serial_keyer();
    bool is_serial_keyer_open() const;
    std::string serial_keyer_error() const;

    // Render TX audio sidetone (and drive serial keyer state transitions) into `out`.
    // Also advances built-in test signal if test mode is enabled and `feed_test_to_rx` is true.
    void render_tx_audio(float* out, size_t count, int sample_rate);

    // --- ADIF 3.1.4 QSO Logger ---
    bool set_log_path(const std::string& path);
    std::string log_path() const;
    bool log_qso(const QsoRecord& record);
    bool export_adif(const std::string& dest_path) const;
    std::vector<QsoRecord> recent_qsos() const;
    size_t qso_count() const;

private:
    mutable std::mutex rx_mu_;
    dsp::RxPipeline rx_pipeline_;
    dsp::TestSignalGenerator test_gen_;
    std::vector<float> test_scratch_;
    std::deque<std::array<float, kWaterfallBins>> wf_queue_;
    std::string rx_text_buffer_;

    std::atomic<bool> test_signal_enabled_{false};
    std::atomic<bool> tx_sync_to_rx_{true};
    std::atomic<bool> last_tx_key_down_{false};

    keyer::TxQueue tx_queue_;
    keyer::SidetoneKeyer sidetone_keyer_;
    keyer::SerialKeyer serial_keyer_;

    mutable std::mutex adif_mu_;
    adif::AdifLogger adif_logger_;

    static constexpr size_t kMaxBufferedWfRows = 128;
};

}  // namespace kilocw
