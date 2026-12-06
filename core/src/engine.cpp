// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 John Durham (KD8UFZ)

#include "kilocw/engine.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>

namespace kilocw {

namespace {
int64_t monotonic_ms() noexcept {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}
}  // namespace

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
        chat_transcript_.append_rx(text, operating_freq_mhz_, operating_band_);
        if (tx_sync_to_rx_.load(std::memory_order_relaxed)) {
            const float rx_wpm = rx_pipeline_.telemetry().estimated_wpm;
            tx_queue_.set_wpm(rx_wpm);
            serial_keyer_.set_wpm(rx_wpm);
        }
    });

    tx_queue_.set_char_keyed_callback([this](char ch, bool new_line) {
        std::string freq;
        std::string band;
        {
            std::lock_guard<std::mutex> lock(rx_mu_);
            freq = operating_freq_mhz_;
            band = operating_band_;
        }
        if (new_line) {
            chat_transcript_.begin_tx_turn();
        }
        chat_transcript_.append_tx_char(ch, freq, band);
    });

    sidetone_keyer_.open();
}

void KiloCWEngine::set_sample_rate(int sample_rate) {
    const int clamped = std::max(sample_rate, 8000);
    rx_sample_rate_.store(clamped, std::memory_order_relaxed);
    std::lock_guard<std::mutex> lock(rx_mu_);
    rx_pipeline_.set_sample_rate(clamped);
    test_gen_.configure(clamped, test_gen_.frequency_hz(), test_gen_.wpm());
}

void KiloCWEngine::process_rx_audio(const float* samples, size_t count) {
    if (test_signal_enabled_.load(std::memory_order_relaxed)) {
        return;  // Built-in test generator drives RX while enabled
    }
    if (samples == nullptr || count == 0) {
        return;
    }
    last_rx_audio_ms_.store(monotonic_ms(), std::memory_order_relaxed);

    // Push live incoming RX audio into lock-free pass-through ring buffer
    // (only when Speaker Monitor is enabled and not actively transmitting to avoid feedback)
    if (speaker_monitor_enabled_.load(std::memory_order_relaxed) && !tx_queue_.is_transmitting()) {
        monitor_ring_.push(samples, count);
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

void KiloCWEngine::set_operating_freq_mhz(const std::string& freq_mhz) {
    std::lock_guard<std::mutex> lock(rx_mu_);
    operating_freq_mhz_ = freq_mhz;
    operating_band_ = adif::AdifLogger::derive_band_from_freq_str(freq_mhz);
}

std::string KiloCWEngine::operating_freq_mhz() const {
    std::lock_guard<std::mutex> lock(rx_mu_);
    return operating_freq_mhz_;
}

AudioMetrics KiloCWEngine::audio_metrics() const {
    std::lock_guard<std::mutex> lock(rx_mu_);
    return rx_pipeline_.audio_metrics();
}

DecoderTelemetry KiloCWEngine::telemetry() const {
    std::lock_guard<std::mutex> lock(rx_mu_);
    return rx_pipeline_.telemetry();
}

// --- Ephemeral RAM-Only Session Chat Transcript ---

std::vector<ChatMessage> KiloCWEngine::chat_snapshot() const {
    return chat_transcript_.snapshot();
}

void KiloCWEngine::clear_chat() {
    chat_transcript_.clear();
    clear_rx();
}

std::string KiloCWEngine::active_qso_chat_notes() const {
    return chat_transcript_.format_active_qso_notes();
}

// --- TX & Hardware Keyer Registry + Presence Gate ---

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

void KiloCWEngine::set_farnsworth_wpm(float eff_wpm) {
    tx_queue_.set_farnsworth_wpm(eff_wpm);
}

float KiloCWEngine::farnsworth_wpm() const {
    return tx_queue_.farnsworth_wpm();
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
    serial_keyer_.set_sidetone_hz(freq_hz);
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

void KiloCWEngine::set_speaker_monitor_enabled(bool enabled) {
    const bool prev = speaker_monitor_enabled_.exchange(enabled, std::memory_order_relaxed);
    if (!enabled || !prev) {
        monitor_ring_.clear();
    }
}

void KiloCWEngine::set_speaker_monitor_volume(float volume) {
    speaker_monitor_volume_.store(std::clamp(volume, 0.0f, 1.0f), std::memory_order_relaxed);
}

void KiloCWEngine::set_keyer_presence_gate_enabled(bool enabled) {
    keyer_presence_gate_enabled_.store(enabled, std::memory_order_relaxed);
}

bool KiloCWEngine::is_text_tx_unlocked() const {
    if (!keyer_presence_gate_enabled_.load(std::memory_order_relaxed)) {
        return true;
    }
    return serial_keyer_.is_open() || simulated_keyer_enabled_.load(std::memory_order_relaxed);
}

void KiloCWEngine::set_simulated_kilocw_keyer(bool enabled) {
    simulated_keyer_enabled_.store(enabled, std::memory_order_relaxed);
    if (!enabled && !serial_keyer_.is_open() && keyer_presence_gate_enabled_.load(std::memory_order_relaxed)) {
        tx_abort();
    }
}

bool KiloCWEngine::connect_keyer_with_profile(const std::string& device_path,
                                              const std::string& profile_id) {
    const auto profile = keyer_registry_.find_by_id(profile_id);
    if (!profile.has_value()) {
        return false;
    }
    // Native KiloCW & WinKeyer require protocol handshake when probing; generic DTR/RTS opens directly
    const bool req_hs = (profile->protocol == KeyerProtocol::KiloCwNative ||
                         profile->protocol == KeyerProtocol::WinKeyer);
    const bool ok = serial_keyer_.open_with_profile(device_path, *profile, req_hs);
    if (ok) {
        serial_keyer_.set_wpm(tx_queue_.wpm());
        serial_keyer_.set_sidetone_hz(sidetone_keyer_.frequency_hz());
    }
    return ok;
}

bool KiloCWEngine::auto_connect_usb_keyer(const std::string& device_path,
                                          uint16_t vid,
                                          uint16_t pid,
                                          const std::string& product_name) {
    const auto matched = keyer_registry_.match_usb_device(vid, pid, product_name, device_path);
    if (!matched.has_value()) {
        return false;
    }
    const bool req_hs = (matched->protocol == KeyerProtocol::KiloCwNative ||
                         matched->protocol == KeyerProtocol::WinKeyer);
    const bool ok = serial_keyer_.open_with_profile(device_path, *matched, req_hs);
    if (ok) {
        serial_keyer_.set_wpm(tx_queue_.wpm());
        serial_keyer_.set_sidetone_hz(sidetone_keyer_.frequency_hz());
    }
    return ok;
}

bool KiloCWEngine::open_serial_keyer(const std::string& device_path, KeyerBackend backend) {
    serial_keyer_.set_backend(backend);
    const bool ok = serial_keyer_.open(device_path);
    if (ok) {
        serial_keyer_.set_wpm(tx_queue_.wpm());
        serial_keyer_.set_sidetone_hz(sidetone_keyer_.frequency_hz());
    }
    return ok;
}

void KiloCWEngine::close_serial_keyer() {
    serial_keyer_.close();
    if (!is_text_tx_unlocked()) {
        tx_abort();
    }
}

bool KiloCWEngine::is_serial_keyer_open() const {
    return serial_keyer_.is_open();
}

std::string KiloCWEngine::serial_keyer_error() const {
    return serial_keyer_.last_error();
}

KeyerStatus KiloCWEngine::keyer_status() const {
    KeyerStatus s{};
    s.presence_gate_enabled = keyer_presence_gate_enabled_.load(std::memory_order_relaxed);
    s.text_tx_unlocked = is_text_tx_unlocked();
    s.last_error = serial_keyer_.last_error();

    if (serial_keyer_.is_open()) {
        const auto p = serial_keyer_.active_profile();
        s.connected = true;
        s.simulated = false;
        s.protocol = p.protocol;
        s.profile_id = p.id;
        s.profile_name = p.display_name;
        s.device_path = serial_keyer_.device_path();
        s.firmware_banner = serial_keyer_.firmware_banner();
        s.paired_audio_hint = p.paired_audio_hint;
        s.has_integrated_trs_audio = p.has_integrated_trs_audio;
    } else if (simulated_keyer_enabled_.load(std::memory_order_relaxed)) {
        s.connected = true;
        s.simulated = true;
        s.protocol = KeyerProtocol::SimulatedKiloCw;
        s.profile_id = "kilocw_native";
        s.profile_name = "KiloCW Keyer (Simulated TRS-USB)";
        s.device_path = "sim://kilocw-usb-keyer";
        s.firmware_banner = "KILOCW-SIM v0.0.2";
        s.paired_audio_hint = "KiloCW";
        s.has_integrated_trs_audio = true;
    } else {
        s.connected = false;
        s.simulated = false;
        s.protocol = KeyerProtocol::None;
        s.profile_name = "Manual Key Mode (No USB Keyer)";
    }
    return s;
}

uint64_t KiloCWEngine::tx_enqueue_line(const std::string& text) {
    if (!is_text_tx_unlocked()) {
        return 0;
    }
    return tx_queue_.enqueue_line(text);
}

uint64_t KiloCWEngine::tx_append_live_char(char ch) {
    if (!is_text_tx_unlocked()) {
        return 0;
    }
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

void KiloCWEngine::render_tx_audio(float* out, size_t count, int sample_rate) {
    if (out == nullptr || count == 0) {
        return;
    }
    const int sr = std::max(sample_rate, 8000);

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

    const bool tx_active = tx_queue_.is_transmitting();
    if (!tx_active) {
        serial_keyer_.set_ptt(false);
    }

    if (test_signal_enabled_.load(std::memory_order_relaxed)) {
        std::lock_guard<std::mutex> lock(rx_mu_);
        if (rx_pipeline_.sample_rate() != sr) {
            rx_pipeline_.set_sample_rate(sr);
            rx_sample_rate_.store(sr, std::memory_order_relaxed);
            test_gen_.configure(sr, test_gen_.frequency_hz(), test_gen_.wpm());
        }
        if (test_scratch_.size() < count) {
            test_scratch_.resize(count);
        }
        test_gen_.generate(test_scratch_.data(), count);
        rx_pipeline_.process_samples(test_scratch_.data(), count);
        if (speaker_monitor_enabled_.load(std::memory_order_relaxed) && !tx_active) {
            monitor_ring_.push(test_scratch_.data(), count);
        }
    }

    // Live RX -> Speaker Pass-Through Mixing (click-free 4 ms ramp, auto-mutes during active TX)
    const bool mon_on = speaker_monitor_enabled_.load(std::memory_order_relaxed) && !tx_active;
    const float target_gain = mon_on ? speaker_monitor_volume_.load(std::memory_order_relaxed) : 0.0f;
    const float ramp_step = 1.0f / std::max(1.0f, static_cast<float>(sr) * 0.004f);

    if (!mon_on && monitor_gain_ramp_ <= 0.0f) {
        monitor_ring_.drain_to_latest(0);
        return;
    }

    const int rx_sr = std::max(rx_sample_rate_.load(std::memory_order_relaxed), 8000);
    if (rx_sr == sr) {
        if (monitor_scratch_.size() < count) {
            monitor_scratch_.resize(count);
        }
        monitor_ring_.pop(monitor_scratch_.data(), count);
        for (size_t i = 0; i < count; ++i) {
            if (monitor_gain_ramp_ < target_gain) {
                monitor_gain_ramp_ = std::min(target_gain, monitor_gain_ramp_ + ramp_step);
            } else if (monitor_gain_ramp_ > target_gain) {
                monitor_gain_ramp_ = std::max(target_gain, monitor_gain_ramp_ - ramp_step);
            }
            out[i] = std::clamp(out[i] + monitor_scratch_[i] * monitor_gain_ramp_, -0.98f, 0.98f);
        }
    } else {
        // Linear resampling pass-through when input & output hardware sample rates differ (e.g., 44.1 kHz -> 48 kHz)
        const double ratio = static_cast<double>(rx_sr) / static_cast<double>(sr);
        const size_t needed = static_cast<size_t>(std::ceil(static_cast<double>(count) * ratio)) + 2;
        if (monitor_scratch_.size() < needed) {
            monitor_scratch_.resize(needed);
        }
        const size_t avail = monitor_ring_.available_read();
        const size_t to_pull = std::min(avail, needed);
        monitor_ring_.pop(monitor_scratch_.data(), to_pull);

        for (size_t i = 0; i < count; ++i) {
            if (monitor_gain_ramp_ < target_gain) {
                monitor_gain_ramp_ = std::min(target_gain, monitor_gain_ramp_ + ramp_step);
            } else if (monitor_gain_ramp_ > target_gain) {
                monitor_gain_ramp_ = std::max(target_gain, monitor_gain_ramp_ - ramp_step);
            }
            float sample = 0.0f;
            if (to_pull > 0) {
                const double pos = static_cast<double>(i) * ratio;
                const size_t idx0 = std::min(static_cast<size_t>(pos), to_pull - 1);
                const size_t idx1 = std::min(idx0 + 1, to_pull - 1);
                const float frac = static_cast<float>(pos - static_cast<double>(idx0));
                sample = monitor_scratch_[idx0] * (1.0f - frac) + monitor_scratch_[idx1] * frac;
            }
            out[i] = std::clamp(out[i] + sample * monitor_gain_ramp_, -0.98f, 0.98f);
        }
    }
    if (!mon_on) {
        monitor_ring_.drain_to_latest(0);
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
    QsoRecord enriched = record;
    if (enriched.notes.empty()) {
        enriched.notes = chat_transcript_.format_active_qso_notes();
    }

    bool ok = false;
    {
        std::lock_guard<std::mutex> lock(adif_mu_);
        ok = adif_logger_.log_qso(enriched);
    }
    if (ok) {
        chat_transcript_.mark_qso_boundary();
        ordnance_sync_.publish_qso(enriched);
    }
    return ok;
}

bool KiloCWEngine::export_adif(const std::string& dest_path) const {
    std::lock_guard<std::mutex> lock(adif_mu_);
    return adif_logger_.export_adif(dest_path);
}

bool KiloCWEngine::export_adif_by_contest(const std::string& dest_path,
                                          const std::string& contest_id) const {
    std::lock_guard<std::mutex> lock(adif_mu_);
    return adif_logger_.export_adif_by_contest(dest_path, contest_id);
}

bool KiloCWEngine::export_adif_by_date_range(const std::string& dest_path,
                                             const std::string& start_date_yyyymmdd,
                                             const std::string& end_date_yyyymmdd) const {
    std::lock_guard<std::mutex> lock(adif_mu_);
    return adif_logger_.export_adif_by_date_range(dest_path, start_date_yyyymmdd, end_date_yyyymmdd);
}

bool KiloCWEngine::check_audio_stall_ms(int64_t timeout_ms) const {
    if (test_signal_enabled_.load(std::memory_order_relaxed)) {
        return false;
    }
    const int64_t last = last_rx_audio_ms_.load(std::memory_order_relaxed);
    if (last <= 0) {
        return false;
    }
    return (monotonic_ms() - last) >= std::max<int64_t>(timeout_ms, 200);
}

void KiloCWEngine::mark_audio_stream_started() {
    last_rx_audio_ms_.store(monotonic_ms(), std::memory_order_relaxed);
}

void KiloCWEngine::record_audio_watchdog_recovery() {
    watchdog_recoveries_.fetch_add(1, std::memory_order_relaxed);
    last_rx_audio_ms_.store(monotonic_ms(), std::memory_order_relaxed);
    monitor_ring_.clear();
}

bool KiloCWEngine::check_serial_keyer_health() {
    if (simulated_keyer_enabled_.load(std::memory_order_relaxed)) {
        return true;
    }
    const bool ok = serial_keyer_.check_health_and_reconnect();
    if (!ok && !is_text_tx_unlocked()) {
        tx_abort();
    }
    return ok;
}

std::vector<QsoRecord> KiloCWEngine::recent_qsos() const {
    std::lock_guard<std::mutex> lock(adif_mu_);
    return adif_logger_.records();
}

size_t KiloCWEngine::qso_count() const {
    std::lock_guard<std::mutex> lock(adif_mu_);
    return adif_logger_.count();
}

// --- OrdnanceOS Team Sync Scaffold ---

void KiloCWEngine::configure_ordnance_sync(const net::OrdnanceSyncConfig& cfg) {
    ordnance_sync_.configure(cfg);
}

net::OrdnanceSyncConfig KiloCWEngine::ordnance_sync_config() const {
    return ordnance_sync_.config();
}

net::OrdnanceSyncState KiloCWEngine::ordnance_sync_state() const {
    return ordnance_sync_.state();
}

std::string KiloCWEngine::ordnance_sync_status_message() const {
    return ordnance_sync_.status_message();
}

bool KiloCWEngine::test_ordnance_sync_connection() {
    return ordnance_sync_.test_connection();
}

}  // namespace kilocw
