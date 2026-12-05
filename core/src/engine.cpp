// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 John Durham (KD8UFZ)

#include "kilocw/engine.hpp"

#include <algorithm>
#include <cmath>

namespace kilocw {

KiloCWEngine::KiloCWEngine(int sample_rate)
    : rx_pipeline_(sample_rate), test_gen_(sample_rate) {
    rx_pipeline_.set_waterfall_callback([this](const float* bins, size_t count) {
        if (count != kWaterfallBins) {
            return;
        }
        std::array<float, kWaterfallBins> row{};
        std::copy(bins, bins + kWaterfallBins, row.begin());
        if (wf_queue_.size() >= kMaxBufferedWfRows) {
            wf_queue_.pop_front();
        }
        wf_queue_.push_back(row);
    });

    rx_pipeline_.set_text_callback([this](const std::string& text) {
        rx_text_buffer_ += text;
        if (tx_sync_to_rx_.load(std::memory_order_relaxed)) {
            const float rx_wpm = rx_pipeline_.telemetry().estimated_wpm;
            tx_queue_.set_wpm(rx_wpm);
            serial_keyer_.set_wpm(rx_wpm);
        }
    });

    sidetone_keyer_.open();
}

void KiloCWEngine::set_sample_rate(int sample_rate) {
    std::lock_guard<std::mutex> lock(rx_mu_);
    rx_pipeline_.set_sample_rate(sample_rate);
    test_gen_.configure(sample_rate, test_gen_.frequency_hz(), test_gen_.wpm());
}

void KiloCWEngine::process_rx_audio(const float* samples, size_t count) {
    if (test_signal_enabled_.load(std::memory_order_relaxed)) {
        return;  // Built-in test generator drives RX while enabled
    }
    std::lock_guard<std::mutex> lock(rx_mu_);
    rx_pipeline_.process_samples(samples, count);
}

void KiloCWEngine::set_test_signal_enabled(bool enabled) {
    const bool prev = test_signal_enabled_.exchange(enabled, std::memory_order_relaxed);
    if (prev != enabled) {
        std::lock_guard<std::mutex> lock(rx_mu_);
        test_gen_.reset();
        rx_pipeline_.reset();
    }
}

void KiloCWEngine::configure_test_signal(float freq_hz, float wpm, const std::string& message) {
    std::lock_guard<std::mutex> lock(rx_mu_);
    test_gen_.configure(rx_pipeline_.sample_rate(), freq_hz, wpm, message);
}

std::vector<std::array<float, kWaterfallBins>> KiloCWEngine::drain_waterfall_rows() {
    std::lock_guard<std::mutex> lock(rx_mu_);
    std::vector<std::array<float, kWaterfallBins>> out;
    out.reserve(wf_queue_.size());
    while (!wf_queue_.empty()) {
        out.push_back(wf_queue_.front());
        wf_queue_.pop_front();
    }
    return out;
}

std::string KiloCWEngine::drain_rx_text() {
    std::lock_guard<std::mutex> lock(rx_mu_);
    std::string out;
    out.swap(rx_text_buffer_);
    return out;
}

void KiloCWEngine::clear_rx() {
    std::lock_guard<std::mutex> lock(rx_mu_);
    rx_text_buffer_.clear();
}

void KiloCWEngine::set_lock_frequency(float freq_hz) {
    std::lock_guard<std::mutex> lock(rx_mu_);
    rx_pipeline_.set_lock_frequency(freq_hz);
}

float KiloCWEngine::lock_frequency() const {
    std::lock_guard<std::mutex> lock(rx_mu_);
    return rx_pipeline_.lock_frequency();
}

void KiloCWEngine::nudge_lock_frequency(float delta_hz) {
    std::lock_guard<std::mutex> lock(rx_mu_);
    rx_pipeline_.set_lock_frequency(rx_pipeline_.lock_frequency() + delta_hz);
}

void KiloCWEngine::set_squelch_db(float snr_db) {
    std::lock_guard<std::mutex> lock(rx_mu_);
    rx_pipeline_.set_squelch_db(snr_db);
}

float KiloCWEngine::squelch_db() const {
    std::lock_guard<std::mutex> lock(rx_mu_);
    return rx_pipeline_.squelch_db();
}

AudioMetrics KiloCWEngine::audio_metrics() const {
    std::lock_guard<std::mutex> lock(rx_mu_);
    return rx_pipeline_.audio_metrics();
}

DecoderTelemetry KiloCWEngine::telemetry() const {
    std::lock_guard<std::mutex> lock(rx_mu_);
    return rx_pipeline_.telemetry();
}

// --- TX & Keyer ---

void KiloCWEngine::set_tx_mode(TxSendMode mode) {
    tx_queue_.set_mode(mode);
}

TxSendMode KiloCWEngine::tx_mode() const {
    return tx_queue_.mode();
}

void KiloCWEngine::set_tx_wpm(float wpm) {
    tx_queue_.set_wpm(wpm);
    serial_keyer_.set_wpm(wpm);
}

float KiloCWEngine::tx_wpm() const {
    return tx_queue_.wpm();
}

void KiloCWEngine::set_tx_sync_to_rx(bool sync) {
    tx_sync_to_rx_.store(sync, std::memory_order_relaxed);
    if (sync) {
        const float rx_wpm = telemetry().estimated_wpm;
        tx_queue_.set_wpm(rx_wpm);
        serial_keyer_.set_wpm(rx_wpm);
    }
}

void KiloCWEngine::set_sidetone_frequency(float freq_hz) {
    sidetone_keyer_.set_frequency_hz(freq_hz);
}

float KiloCWEngine::sidetone_frequency() const {
    return sidetone_keyer_.frequency_hz();
}

void KiloCWEngine::set_sidetone_volume(float volume) {
    sidetone_keyer_.set_volume(volume);
}

float KiloCWEngine::sidetone_volume() const {
    return sidetone_keyer_.volume();
}

uint64_t KiloCWEngine::tx_enqueue_line(const std::string& text) {
    return tx_queue_.enqueue_line(text);
}

uint64_t KiloCWEngine::tx_append_live_char(char ch) {
    return tx_queue_.append_live_char(ch);
}

void KiloCWEngine::tx_abort() {
    tx_queue_.abort();
    sidetone_keyer_.abort();
    serial_keyer_.abort();
    last_tx_key_down_.store(false, std::memory_order_relaxed);
}

void KiloCWEngine::tx_clear_history() {
    tx_queue_.clear_history();
}

bool KiloCWEngine::tx_is_transmitting() const {
    return tx_queue_.is_transmitting();
}

bool KiloCWEngine::tx_is_key_down() const {
    return tx_queue_.is_key_down();
}

std::vector<TxQueueItem> KiloCWEngine::tx_queue_snapshot() const {
    return tx_queue_.snapshot();
}

bool KiloCWEngine::open_serial_keyer(const std::string& device_path, KeyerBackend backend) {
    serial_keyer_.set_backend(backend);
    const bool ok = serial_keyer_.open(device_path);
    if (ok) {
        serial_keyer_.set_wpm(tx_queue_.wpm());
    }
    return ok;
}

void KiloCWEngine::close_serial_keyer() {
    serial_keyer_.close();
}

bool KiloCWEngine::is_serial_keyer_open() const {
    return serial_keyer_.is_open();
}

std::string KiloCWEngine::serial_keyer_error() const {
    return serial_keyer_.last_error();
}

void KiloCWEngine::render_tx_audio(float* out, size_t count, int sample_rate) {
    if (out == nullptr || count == 0) {
        return;
    }
    const int sr = std::max(sample_rate, 8000);

    // Step TX queue in sub-blocks of 32 samples (~0.67 ms at 48 kHz) for
    // sub-millisecond Morse element precision on both sidetone and serial keyer.
    constexpr size_t kSubBlock = 32;
    size_t offset = 0;
    while (offset < count) {
        const size_t chunk = std::min(kSubBlock, count - offset);
        const double dt_ms = 1000.0 * static_cast<double>(chunk) / static_cast<double>(sr);
        const bool key_down = tx_queue_.advance_ms(dt_ms);

        sidetone_keyer_.set_key_down(key_down);
        const bool prev = last_tx_key_down_.exchange(key_down, std::memory_order_relaxed);
        if (prev != key_down) {
            serial_keyer_.set_key_down(key_down);
        }

        sidetone_keyer_.render(out + offset, chunk, sr);
        offset += chunk;
    }

    // If built-in Test Signal is active, synthesize real-time simulated CW audio
    // directly into the RX DSP pipeline so waterfall & decoder operate offline.
    if (test_signal_enabled_.load(std::memory_order_relaxed)) {
        std::lock_guard<std::mutex> lock(rx_mu_);
        if (rx_pipeline_.sample_rate() != sr) {
            rx_pipeline_.set_sample_rate(sr);
            test_gen_.configure(sr, test_gen_.frequency_hz(), test_gen_.wpm());
        }
        if (test_scratch_.size() < count) {
            test_scratch_.resize(count);
        }
        test_gen_.generate(test_scratch_.data(), count);
        rx_pipeline_.process_samples(test_scratch_.data(), count);
    }
}

// --- ADIF 3.1.4 QSO Logger ---

bool KiloCWEngine::set_log_path(const std::string& path) {
    std::lock_guard<std::mutex> lock(adif_mu_);
    return adif_logger_.set_log_path(path);
}

std::string KiloCWEngine::log_path() const {
    std::lock_guard<std::mutex> lock(adif_mu_);
    return adif_logger_.log_path();
}

bool KiloCWEngine::log_qso(const QsoRecord& record) {
    std::lock_guard<std::mutex> lock(adif_mu_);
    return adif_logger_.log_qso(record);
}

bool KiloCWEngine::export_adif(const std::string& dest_path) const {
    std::lock_guard<std::mutex> lock(adif_mu_);
    return adif_logger_.export_adif(dest_path);
}

std::vector<QsoRecord> KiloCWEngine::recent_qsos() const {
    std::lock_guard<std::mutex> lock(adif_mu_);
    return adif_logger_.records();
}

size_t KiloCWEngine::qso_count() const {
    std::lock_guard<std::mutex> lock(adif_mu_);
    return adif_logger_.count();
}

}  // namespace kilocw
