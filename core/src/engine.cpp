//---------------------------------------------
// @file: core/src/engine.cpp
// @author: John Durham (KD8UFZ)
// @date: 2026-12-06
// @description: Core KiloCW engine uniting RX DSP, TX keyer queue, speaker monitor, chat transcript, ADIF logging, and OrdnanceOS sync.
// @license: SPDX-License-Identifier: GPL-3.0-or-later
//---------------------------------------------

#include "kilocw/engine.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>

namespace kilocw {

namespace {
/// @brief Returns current monotonic steady-clock timestamp in milliseconds for audio stall watchdogs.
/// @return Monotonic milliseconds since steady_clock epoch.
int64_t monotonic_ms() noexcept {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}
}  // namespace

/// @brief Constructs the KiloCWEngine, wires internal RX/TX callbacks, and opens the software sidetone keyer.
/// @param sample_rate Initial audio sample rate in Hz used by RX DSP and built-in test generator.
KiloCWEngine::KiloCWEngine(int sample_rate)
    : rx_pipeline_(sample_rate), test_gen_(sample_rate) {
    // Wire waterfall output callback (invoked under rx_mu_ during process_samples) to bounded FIFO queue.
    rx_pipeline_.set_waterfall_callback([this](const float* bins, size_t count) {
        if (count != kWaterfallBins) {
            return;
        }
        std::array<float, kWaterfallBins> row{};
        std::copy(bins, bins + kWaterfallBins, row.begin());
        // Drop oldest row if UI polling falls behind to bound memory usage.
        if (wf_queue_.size() >= kMaxBufferedWfRows) {
            wf_queue_.pop_front();
        }
        wf_queue_.push_back(row);
    });

    // Wire decoded RX text callback (invoked under rx_mu_) to raw text buffer, chat transcript, and optional TX WPM sync.
    rx_pipeline_.set_text_callback([this](const std::string& text) {
        rx_text_buffer_ += text;
        // Suppress RX chat appends while half-duplex TX is actively keying so sidetone pickup
        // or background test signals cannot shatter an ongoing TX bubble per character.
        if (!tx_queue_.is_transmitting()) {
            chat_transcript_.append_rx(text, operating_freq_mhz_, operating_band_);
        }
        // When TX-sync-to-RX is enabled, mirror estimated RX WPM onto both software TX queue and hardware serial keyer.
        if (tx_sync_to_rx_.load(std::memory_order_relaxed)) {
            const float rx_wpm = rx_pipeline_.telemetry().estimated_wpm;
            tx_queue_.set_wpm(rx_wpm);
            serial_keyer_.set_wpm(rx_wpm);
        }
    });

    // Wire TX character-keyed callback (invoked from audio render thread inside tx_queue_.advance_ms)
    // so each transmitted character appears in the chat transcript as it goes on the air.
    tx_queue_.set_char_keyed_callback([this](char ch, bool new_line) {
        // Snapshot operating frequency/band under rx_mu_ before releasing lock and mutating chat_transcript_.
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

    // Always keep the local software sidetone oscillator ready for zero-latency TX audio feedback.
    sidetone_keyer_.open();
}

/// @brief Updates the active RX sample rate across the DSP pipeline, test generator, and resampling monitor.
/// @param sample_rate Input hardware sample rate in Hz (clamped to >= 8000 Hz).
void KiloCWEngine::set_sample_rate(int sample_rate) {
    const int clamped = std::max(sample_rate, 8000);
    // Publish sample rate atomically for lock-free reads on the TX/monitor render thread.
    rx_sample_rate_.store(clamped, std::memory_order_relaxed);
    std::lock_guard<std::mutex> lock(rx_mu_);
    rx_pipeline_.set_sample_rate(clamped);
    test_gen_.configure(clamped, test_gen_.frequency_hz(), test_gen_.wpm());
}

/// @brief Ingests a block of live RX PCM audio samples from the platform audio input stream.
/// @param samples Pointer to mono float32 audio samples.
/// @param count Number of samples in @p samples.
void KiloCWEngine::process_rx_audio(const float* samples, size_t count) {
    // Built-in test generator drives RX while enabled.
    if (test_signal_enabled_.load(std::memory_order_relaxed)) {
        return;
    }
    if (samples == nullptr || count == 0) {
        return;
    }
    last_rx_audio_ms_.store(monotonic_ms(), std::memory_order_relaxed);

    // Push live RX audio into SPSC monitor ring unless transmitting (prevents acoustic/RF feedback).
    if (speaker_monitor_enabled_.load(std::memory_order_relaxed) && !tx_queue_.is_transmitting()) {
        monitor_ring_.push(samples, count);
    }

    std::lock_guard<std::mutex> lock(rx_mu_);
    rx_pipeline_.process_samples(samples, count);
}

/// @brief Enables or disables the internal synthetic CW test generator, resetting RX state on toggle.
/// @param enabled True to route internal synthetic CW into the RX pipeline; false for live audio input.
void KiloCWEngine::set_test_signal_enabled(bool enabled) {
    const bool prev = test_signal_enabled_.exchange(enabled, std::memory_order_relaxed);
    // Reset generator and RX DSP filters on mode change so residual energy doesn't bleed across sources.
    if (prev != enabled) {
        std::lock_guard<std::mutex> lock(rx_mu_);
        test_gen_.reset();
        rx_pipeline_.reset();
    }
}

/// @brief Reconfigures the internal synthetic CW test generator pitch, speed, and looping message.
/// @param freq_hz CW tone pitch in Hz.
/// @param wpm Morse speed in WPM.
/// @param message Text payload to key repeatedly.
void KiloCWEngine::configure_test_signal(float freq_hz, float wpm, const std::string& message) {
    std::lock_guard<std::mutex> lock(rx_mu_);
    test_gen_.configure(rx_pipeline_.sample_rate(), freq_hz, wpm, message);
}

/// @brief Drains all pending FFT waterfall rows accumulated since the previous UI poll.
/// @return Chronologically ordered vector of waterfall rows (each `kWaterfallBins` dBFS values).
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

/// @brief Atomically drains and clears all newly decoded RX text since the last call.
/// @return Decoded RX text delta.
std::string KiloCWEngine::drain_rx_text() {
    std::lock_guard<std::mutex> lock(rx_mu_);
    std::string out;
    out.swap(rx_text_buffer_);
    return out;
}

/// @brief Clears any unread decoded RX text buffered for polling.
void KiloCWEngine::clear_rx() {
    std::lock_guard<std::mutex> lock(rx_mu_);
    rx_text_buffer_.clear();
}

/// @brief Sets the RX CW decoder lock pitch in Hz, starting a new RX bubble when tuning to a different signal.
/// @param freq_hz Target tone frequency in Hz.
void KiloCWEngine::set_lock_frequency(float freq_hz) {
    bool start_new_bubble = false;
    {
        std::lock_guard<std::mutex> lock(rx_mu_);
        rx_pipeline_.set_lock_frequency(freq_hz);
        const float actual = rx_pipeline_.lock_frequency();
        const float retune_thresh = std::max(40.0f, rx_pipeline_.filter_bandwidth_hz() * 0.35f);
        if (std::abs(actual - last_bubble_freq_hz_) >= retune_thresh) {
            last_bubble_freq_hz_ = actual;
            start_new_bubble = true;
        }
    }
    if (start_new_bubble) {
        chat_transcript_.begin_new_rx_turn();
    }
}

/// @brief Returns the currently tuned RX CW decoder lock pitch in Hz.
/// @return Locked tone frequency in Hz.
float KiloCWEngine::lock_frequency() const {
    std::lock_guard<std::mutex> lock(rx_mu_);
    return rx_pipeline_.lock_frequency();
}

/// @brief Adjusts the RX CW lock pitch relative to its current frequency.
/// @param delta_hz Signed frequency offset in Hz.
void KiloCWEngine::nudge_lock_frequency(float delta_hz) {
    bool start_new_bubble = false;
    {
        std::lock_guard<std::mutex> lock(rx_mu_);
        rx_pipeline_.set_lock_frequency(rx_pipeline_.lock_frequency() + delta_hz);
        const float actual = rx_pipeline_.lock_frequency();
        const float retune_thresh = std::max(40.0f, rx_pipeline_.filter_bandwidth_hz() * 0.35f);
        if (std::abs(actual - last_bubble_freq_hz_) >= retune_thresh) {
            last_bubble_freq_hz_ = actual;
            start_new_bubble = true;
        }
    }
    if (start_new_bubble) {
        chat_transcript_.begin_new_rx_turn();
    }
}

/// @brief Sets the narrowband CW filter passband width in Hz (`50..750 Hz`).
void KiloCWEngine::set_filter_bandwidth_hz(float bw_hz) {
    std::lock_guard<std::mutex> lock(rx_mu_);
    rx_pipeline_.set_filter_bandwidth_hz(bw_hz);
}

/// @brief Returns the active narrowband CW filter passband width in Hz.
float KiloCWEngine::filter_bandwidth_hz() const {
    std::lock_guard<std::mutex> lock(rx_mu_);
    return rx_pipeline_.filter_bandwidth_hz();
}

/// @brief Snaps the decoder lock frequency dead-on to the nearest identifiable CW signal peak relative to the cursor.
bool KiloCWEngine::snap_to_nearest_signal(float& out_snapped_hz) {
    bool found = false;
    bool moved_signal = false;
    float snapped_hz = kDefaultSidetoneHz;
    {
        std::lock_guard<std::mutex> lock(rx_mu_);
        const float cur_hz = rx_pipeline_.lock_frequency();
        found = rx_pipeline_.find_nearest_signal_peak_hz(cur_hz, snapped_hz);
        if (found) {
            rx_pipeline_.set_lock_frequency(snapped_hz);
            const float actual = rx_pipeline_.lock_frequency();
            snapped_hz = actual;
            const float move_thresh = std::max(25.0f, rx_pipeline_.filter_bandwidth_hz() * 0.25f);
            if (std::abs(actual - last_bubble_freq_hz_) >= move_thresh) {
                last_bubble_freq_hz_ = actual;
                moved_signal = true;
            }
        }
    }
    if (found) {
        out_snapped_hz = snapped_hz;
        if (moved_signal) {
            chat_transcript_.begin_new_rx_turn();
        }
    }
    return found;
}

/// @brief Sets the RX CW decoder squelch threshold in dB SNR.
/// @param snr_db Minimum SNR in dB to un-squelch decoding.
void KiloCWEngine::set_squelch_db(float snr_db) {
    std::lock_guard<std::mutex> lock(rx_mu_);
    rx_pipeline_.set_squelch_db(snr_db);
}

/// @brief Returns the active RX CW decoder squelch threshold in dB SNR.
/// @return Current squelch threshold in dB.
float KiloCWEngine::squelch_db() const {
    std::lock_guard<std::mutex> lock(rx_mu_);
    return rx_pipeline_.squelch_db();
}

/// @brief Updates the active operating frequency in MHz and derives the corresponding ADIF band label.
/// @param freq_mhz Frequency string in MHz (e.g. `"14.035"`).
void KiloCWEngine::set_operating_freq_mhz(const std::string& freq_mhz) {
    std::lock_guard<std::mutex> lock(rx_mu_);
    operating_freq_mhz_ = freq_mhz;
    operating_band_ = adif::AdifLogger::derive_band_from_freq_str(freq_mhz);
}

/// @brief Returns the current operating frequency string in MHz.
/// @return Operating frequency string.
std::string KiloCWEngine::operating_freq_mhz() const {
    std::lock_guard<std::mutex> lock(rx_mu_);
    return operating_freq_mhz_;
}

/// @brief Returns the latest RX audio level metering snapshot (RMS, peak, dBFS, clipping).
/// @return Current AudioMetrics struct.
AudioMetrics KiloCWEngine::audio_metrics() const {
    std::lock_guard<std::mutex> lock(rx_mu_);
    return rx_pipeline_.audio_metrics();
}

/// @brief Returns the latest RX CW decoder telemetry snapshot (WPM, SNR, levels, lock state).
/// @return Current DecoderTelemetry struct.
DecoderTelemetry KiloCWEngine::telemetry() const {
    std::lock_guard<std::mutex> lock(rx_mu_);
    return rx_pipeline_.telemetry();
}

// --- Ephemeral RAM-Only Session Chat Transcript ---

/// @brief Returns a thread-safe snapshot of the ephemeral session RX/TX chat bubbles.
/// @return Vector of ChatMessage bubbles.
std::vector<ChatMessage> KiloCWEngine::chat_snapshot() const {
    return chat_transcript_.snapshot();
}

/// @brief Returns only the currently visible session chat bubbles (respecting viewport-only clears).
std::vector<ChatMessage> KiloCWEngine::visible_chat_snapshot() const {
    return chat_transcript_.visible_snapshot();
}

/// @brief Clears only the visible chat viewport while retaining underlying session history in RAM.
void KiloCWEngine::clear_visible_chat() {
    chat_transcript_.hide_visible_messages();
}

/// @brief Permanently clears both the session chat transcript and any buffered raw RX text.
void KiloCWEngine::clear_chat() {
    chat_transcript_.clear();
    clear_rx();
}

/// @brief Formats the chat bubbles accumulated since the last logged QSO as ADIF `<NOTES>` text.
/// @return Multi-line timestamped transcript string for the active QSO.
std::string KiloCWEngine::active_qso_chat_notes() const {
    return chat_transcript_.format_active_qso_notes();
}

/// @brief Updates the list of End-of-Turn ProSign tokens closing multi-line RX chat bubbles.
void KiloCWEngine::set_end_of_turn_prosigns(const std::vector<std::string>& markers) {
    chat_transcript_.set_end_of_turn_prosigns(markers);
}

// --- TX & Hardware Keyer Registry + Presence Gate ---

/// @brief Sets the TX transmission mode (line-buffered vs live character-by-character).
/// @param mode Desired TxSendMode.
void KiloCWEngine::set_tx_mode(TxSendMode mode) {
    tx_queue_.set_mode(mode);
}

/// @brief Returns the currently active TX transmission mode.
/// @return Active TxSendMode.
TxSendMode KiloCWEngine::tx_mode() const {
    return tx_queue_.mode();
}

/// @brief Sets the transmit Morse speed in WPM across both the software TX queue and hardware serial keyer.
/// @param wpm Transmit speed in WPM.
void KiloCWEngine::set_tx_wpm(float wpm) {
    tx_queue_.set_wpm(wpm);
    serial_keyer_.set_wpm(wpm);
    if (auto* ext = external_keyer_.load(std::memory_order_acquire); ext != nullptr && ext->is_open()) {
        ext->set_wpm(wpm);
    }
}

/// @brief Returns the current transmit Morse speed in WPM.
/// @return Configured TX speed in WPM.
float KiloCWEngine::tx_wpm() const {
    return tx_queue_.wpm();
}

/// @brief Sets the Farnsworth effective WPM (stretches inter-character and inter-word gaps while keeping character speed).
/// @param eff_wpm Effective Farnsworth speed in WPM (0 disables Farnsworth spacing).
void KiloCWEngine::set_farnsworth_wpm(float eff_wpm) {
    tx_queue_.set_farnsworth_wpm(eff_wpm);
}

/// @brief Returns the configured Farnsworth effective WPM.
/// @return Effective Farnsworth speed in WPM (0 if disabled).
float KiloCWEngine::farnsworth_wpm() const {
    return tx_queue_.farnsworth_wpm();
}

/// @brief Enables or disables automatic synchronization of TX WPM to the RX decoder's estimated WPM.
/// @param sync True to track RX WPM automatically; false for independent manual TX WPM.
void KiloCWEngine::set_tx_sync_to_rx(bool sync) {
    tx_sync_to_rx_.store(sync, std::memory_order_relaxed);
    if (sync) {
        const float rx_wpm = telemetry().estimated_wpm;
        tx_queue_.set_wpm(rx_wpm);
        serial_keyer_.set_wpm(rx_wpm);
    }
}

/// @brief Sets the local and hardware sidetone pitch in Hz.
/// @param freq_hz Sidetone frequency in Hz.
void KiloCWEngine::set_sidetone_frequency(float freq_hz) {
    sidetone_keyer_.set_frequency_hz(freq_hz);
    serial_keyer_.set_sidetone_hz(freq_hz);
}

/// @brief Returns the active sidetone pitch in Hz.
/// @return Sidetone frequency in Hz.
float KiloCWEngine::sidetone_frequency() const {
    return sidetone_keyer_.frequency_hz();
}

/// @brief Sets the software sidetone output gain.
/// @param volume Linear gain in `[0.0, 1.0]`.
void KiloCWEngine::set_sidetone_volume(float volume) {
    sidetone_keyer_.set_volume(volume);
}

/// @brief Returns the current software sidetone output gain.
/// @return Linear gain in `[0.0, 1.0]`.
float KiloCWEngine::sidetone_volume() const {
    return sidetone_keyer_.volume();
}

/// @brief Enables or disables live RX-to-speaker audio pass-through monitoring.
/// @param enabled True to monitor RX audio through speakers; false to mute pass-through.
void KiloCWEngine::set_speaker_monitor_enabled(bool enabled) {
    const bool prev = speaker_monitor_enabled_.exchange(enabled, std::memory_order_relaxed);
    // Flush stale buffered RX audio on disable or fresh enable to avoid playback latency bursts.
    if (!enabled || !prev) {
        monitor_ring_.clear();
    }
}

/// @brief Sets the speaker monitor pass-through volume gain.
/// @param volume Linear gain clamped to `[0.0, 1.0]`.
void KiloCWEngine::set_speaker_monitor_volume(float volume) {
    speaker_monitor_volume_.store(std::clamp(volume, 0.0f, 1.0f), std::memory_order_relaxed);
}

/// @brief Enables or disables the safety presence gate requiring a connected/simulated keyer before text TX.
/// @param enabled True to enforce keyer presence before accepting TX input; false to allow unrestricted TX.
void KiloCWEngine::set_keyer_presence_gate_enabled(bool enabled) {
    keyer_presence_gate_enabled_.store(enabled, std::memory_order_relaxed);
}

/// @brief Checks whether keyboard/macro text transmission is currently unlocked by the presence gate.
/// @return True if gate is disabled, a hardware serial keyer is open, or simulated KiloCW keyer mode is active.
bool KiloCWEngine::is_text_tx_unlocked() const {
    if (!keyer_presence_gate_enabled_.load(std::memory_order_relaxed)) {
        return true;
    }
    if (auto* ext = external_keyer_.load(std::memory_order_acquire); ext != nullptr && ext->is_open()) {
        return true;
    }
    return serial_keyer_.is_open() || simulated_keyer_enabled_.load(std::memory_order_relaxed);
}

/// @brief Attaches or detaches an optional platform-native hardware keyer driver (e.g. Win32 serial).
/// @param driver Non-owning pointer to a `hal::KeyerDriver` implementation, or `nullptr` to detach.
void KiloCWEngine::set_external_keyer(hal::KeyerDriver* driver) {
    external_keyer_.store(driver, std::memory_order_release);
    if (driver != nullptr && driver->is_open()) {
        driver->set_wpm(tx_queue_.wpm());
    } else if (!is_text_tx_unlocked()) {
        tx_abort();
    }
}

/// @brief Toggles the virtual simulated KiloCW TRS-USB keyer for testing or offline practice.
/// @param enabled True to simulate a connected KiloCW USB keyer; false to disable simulation.
void KiloCWEngine::set_simulated_kilocw_keyer(bool enabled) {
    simulated_keyer_enabled_.store(enabled, std::memory_order_relaxed);
    // Immediately abort any active TX if disabling simulation leaves the presence gate locked.
    if (!enabled && !serial_keyer_.is_open() && keyer_presence_gate_enabled_.load(std::memory_order_relaxed)) {
        tx_abort();
    }
}

/// @brief Connects to a hardware serial keyer using a named profile from the KeyerRegistry.
/// @param device_path OS serial port path (e.g. `"/dev/cu.usbmodem..."`, `"COM3"`).
/// @param profile_id Registry profile identifier (e.g. `"kilocw_native"`, `"winkeyer_k1el"`).
/// @return True if the profile exists and the port/handshake succeeded; false otherwise.
bool KiloCWEngine::connect_keyer_with_profile(const std::string& device_path,
                                              const std::string& profile_id) {
    const auto profile = keyer_registry_.find_by_id(profile_id);
    if (!profile.has_value()) {
        return false;
    }
    // Native KiloCW & WinKeyer require protocol handshake when probing; generic DTR/RTS opens directly.
    const bool req_hs = (profile->protocol == KeyerProtocol::KiloCwNative ||
                         profile->protocol == KeyerProtocol::WinKeyer);
    const bool ok = serial_keyer_.open_with_profile(device_path, *profile, req_hs);
    // Push current engine WPM and sidetone pitch down to the newly opened hardware keyer.
    if (ok) {
        serial_keyer_.set_wpm(tx_queue_.wpm());
        serial_keyer_.set_sidetone_hz(sidetone_keyer_.frequency_hz());
    }
    return ok;
}

/// @brief Auto-detects a matching keyer profile from USB VID/PID/product metadata and connects to the device.
/// @param device_path OS serial device path.
/// @param vid USB Vendor ID.
/// @param pid USB Product ID.
/// @param product_name USB product descriptor string.
/// @return True if a matching profile was found and opened cleanly; false otherwise.
bool KiloCWEngine::auto_connect_usb_keyer(const std::string& device_path,
                                          uint16_t vid,
                                          uint16_t pid,
                                          const std::string& product_name) {
    const auto matched = keyer_registry_.match_usb_device(vid, pid, product_name, device_path);
    if (!matched.has_value()) {
        return false;
    }
    // Require protocol handshake for smart serial keyer protocols to verify identity.
    const bool req_hs = (matched->protocol == KeyerProtocol::KiloCwNative ||
                         matched->protocol == KeyerProtocol::WinKeyer);
    const bool ok = serial_keyer_.open_with_profile(device_path, *matched, req_hs);
    if (ok) {
        serial_keyer_.set_wpm(tx_queue_.wpm());
        serial_keyer_.set_sidetone_hz(sidetone_keyer_.frequency_hz());
    }
    return ok;
}

/// @brief Opens a hardware serial keyer using a legacy KeyerBackend enum without explicit profile lookup.
/// @param device_path OS serial device path.
/// @param backend Keyer backend mode (DTR, RTS, WinKeyer, etc.).
/// @return True if opened successfully; false otherwise.
bool KiloCWEngine::open_serial_keyer(const std::string& device_path, KeyerBackend backend) {
    serial_keyer_.set_backend(backend);
    const bool ok = serial_keyer_.open(device_path);
    if (ok) {
        serial_keyer_.set_wpm(tx_queue_.wpm());
        serial_keyer_.set_sidetone_hz(sidetone_keyer_.frequency_hz());
    }
    return ok;
}

/// @brief Closes the active hardware serial keyer and aborts TX if the presence gate becomes locked.
void KiloCWEngine::close_serial_keyer() {
    serial_keyer_.close();
    if (!is_text_tx_unlocked()) {
        tx_abort();
    }
}

/// @brief Checks whether a physical serial keyer port is currently open.
/// @return True if the serial keyer is connected and open.
bool KiloCWEngine::is_serial_keyer_open() const {
    return serial_keyer_.is_open();
}

/// @brief Returns the last human-readable error message reported by the serial keyer driver.
/// @return Error string, or empty if no error occurred.
std::string KiloCWEngine::serial_keyer_error() const {
    return serial_keyer_.last_error();
}

/// @brief Builds a complete UI-facing KeyerStatus snapshot describing connection, profile, and presence gate state.
/// @return Populated KeyerStatus struct.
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
        s.firmware_banner = "KILOCW-SIM v1.1.1-Alpha";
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

/// @brief Polls `\x03<char>` locally hand-keyed paddle echoes from the connected KiloCW Keyer Hub and appends them to the TX chat bubble.
std::string KiloCWEngine::poll_keyer_paddle_echo() {
    const std::string echoed = serial_keyer_.poll_paddle_echo();
    if (!echoed.empty()) {
        inject_paddle_echo_text(echoed);
    }
    return echoed;
}

/// @brief Injects decoded hand-keyed paddle echo text into the active TX chat bubble and ADIF `<NOTES>` stream.
void KiloCWEngine::inject_paddle_echo_text(const std::string& text) {
    if (text.empty()) {
        return;
    }
    std::string freq;
    std::string band;
    {
        std::lock_guard<std::mutex> lock(rx_mu_);
        freq = operating_freq_mhz_;
        band = operating_band_;
    }
    for (char ch : text) {
        chat_transcript_.append_tx_char(ch, freq, band);
    }
}

/// @brief Configures the connected ESP32-S3 KiloCW Keyer Hub multi-mode USB, HID mapping, paddle mode, polarity swap, and buzzer.
bool KiloCWEngine::configure_keyer_hub(const std::string& usb_mode,
                                       const std::string& hid_profile,
                                       const std::string& paddle_mode,
                                       bool swap_paddles,
                                       bool buzzer_enabled) {
    if (serial_keyer_.is_open()) {
        return serial_keyer_.configure_kilocw_hub(
            usb_mode, hid_profile, paddle_mode, swap_paddles, buzzer_enabled);
    }
    if (simulated_keyer_enabled_.load(std::memory_order_relaxed)) {
        return true;
    }
    return false;
}

/// @brief Enqueues a line of text for CW transmission if the keyer presence gate is unlocked.
/// @param text ASCII message line to enqueue.
/// @return Monotonic TX queue item ID, or 0 if rejected by the presence gate or empty.
uint64_t KiloCWEngine::tx_enqueue_line(const std::string& text) {
    if (!is_text_tx_unlocked()) {
        return 0;
    }
    return tx_queue_.enqueue_line(text);
}

/// @brief Appends a single live-typed character to the TX queue if the keyer presence gate is unlocked.
/// @param ch Typed ASCII character.
/// @return Monotonic TX queue item ID, or 0 if rejected by the presence gate or invalid.
uint64_t KiloCWEngine::tx_append_live_char(char ch) {
    if (!is_text_tx_unlocked()) {
        return 0;
    }
    return tx_queue_.append_live_char(ch);
}

/// @brief Immediately halts transmission, releases sidetone and hardware key-down/PTT, and resets TX state.
void KiloCWEngine::tx_abort() {
    tx_queue_.abort();
    sidetone_keyer_.abort();
    serial_keyer_.abort();
    if (auto* ext = external_keyer_.load(std::memory_order_acquire); ext != nullptr && ext->is_open()) {
        ext->abort();
    }
    last_tx_key_down_.store(false, std::memory_order_relaxed);
}

/// @brief Removes completed/aborted historical items from the TX queue display list.
void KiloCWEngine::tx_clear_history() {
    tx_queue_.clear_history();
}

/// @brief Checks whether the TX queue is actively transmitting characters.
/// @return True while TX is active.
bool KiloCWEngine::tx_is_transmitting() const {
    return tx_queue_.is_transmitting();
}

/// @brief Checks whether the Morse key line is currently down (carrier asserted).
/// @return True when key-down is active.
bool KiloCWEngine::tx_is_key_down() const {
    return tx_queue_.is_key_down();
}

/// @brief Returns a thread-safe snapshot of all active and historical TX queue items.
/// @return Vector of TxQueueItem entries.
std::vector<TxQueueItem> KiloCWEngine::tx_queue_snapshot() const {
    return tx_queue_.snapshot();
}

/// @brief Real-time audio output callback rendering CW sidetone, hardware keying edges, test RX audio, and speaker monitor mix.
/// @param out Destination mono float32 PCM buffer of length @p count.
/// @param count Number of output frames to synthesize.
/// @param sample_rate Output hardware audio sample rate in Hz (clamped to >= 8000 Hz).
void KiloCWEngine::render_tx_audio(float* out, size_t count, int sample_rate) {
    if (out == nullptr || count == 0) {
        return;
    }
    const int sr = std::max(sample_rate, 8000);

    // Step the TX state machine in fine 32-sample sub-blocks (~0.67 ms at 48 kHz) for sub-millisecond Morse timing accuracy.
    constexpr size_t kSubBlock = 32;
    size_t offset = 0;
    while (offset < count) {
        const size_t chunk = std::min(kSubBlock, count - offset);
        const double dt_ms = 1000.0 * static_cast<double>(chunk) / static_cast<double>(sr);
        const bool key_down = tx_queue_.advance_ms(dt_ms);

        // Update software sidetone envelope target and only send serial ioctls/commands on actual edge transitions.
        sidetone_keyer_.set_key_down(key_down);
        const bool prev = last_tx_key_down_.exchange(key_down, std::memory_order_relaxed);
        if (prev != key_down) {
            serial_keyer_.set_key_down(key_down);
            if (auto* ext = external_keyer_.load(std::memory_order_acquire); ext != nullptr && ext->is_open()) {
                ext->set_key_down(key_down);
            }
        }

        sidetone_keyer_.render(out + offset, chunk, sr);
        offset += chunk;
    }

    // Release hardware PTT automatically once the TX queue finishes all items.
    const bool tx_active = tx_queue_.is_transmitting();
    if (!tx_active) {
        serial_keyer_.set_ptt(false);
    }

    // When internal synthetic test signal mode is enabled, drive RX DSP synchronously from this render callback.
    if (test_signal_enabled_.load(std::memory_order_relaxed)) {
        std::lock_guard<std::mutex> lock(rx_mu_);
        // Match RX pipeline and generator sample rate to the output device clock.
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
        // Feed synthetic RX audio into the speaker monitor ring when monitoring is enabled and not transmitting.
        if (speaker_monitor_enabled_.load(std::memory_order_relaxed) && !tx_active) {
            monitor_ring_.push(test_scratch_.data(), count);
        }
    }

    // Live RX -> Speaker Pass-Through Mixing (click-free 4 ms gain ramp, auto-mutes during active TX).
    const bool mon_on = speaker_monitor_enabled_.load(std::memory_order_relaxed) && !tx_active;
    const float target_gain = mon_on ? speaker_monitor_volume_.load(std::memory_order_relaxed) : 0.0f;
    const float ramp_step = 1.0f / std::max(1.0f, static_cast<float>(sr) * 0.004f);

    // Fast path when monitor is fully muted: discard ring contents to prevent stale backlog and return.
    if (!mon_on && monitor_gain_ramp_ <= 0.0f) {
        monitor_ring_.drain_to_latest(0);
        return;
    }

    const int rx_sr = std::max(rx_sample_rate_.load(std::memory_order_relaxed), 8000);
    if (rx_sr == sr) {
        // Matched sample rates: pull directly from SPSC ring and mix with click-free gain ramp.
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
        // Linear resampling pass-through when input & output hardware sample rates differ (e.g., 44.1 kHz -> 48 kHz).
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
                // Linear interpolation between adjacent RX samples idx0 and idx1 at fractional position i * (rx_sr / sr).
                const double pos = static_cast<double>(i) * ratio;
                const size_t idx0 = std::min(static_cast<size_t>(pos), to_pull - 1);
                const size_t idx1 = std::min(idx0 + 1, to_pull - 1);
                const float frac = static_cast<float>(pos - static_cast<double>(idx0));
                sample = monitor_scratch_[idx0] * (1.0f - frac) + monitor_scratch_[idx1] * frac;
            }
            out[i] = std::clamp(out[i] + sample * monitor_gain_ramp_, -0.98f, 0.98f);
        }
    }
    // Clear any leftover samples if monitor transitioned off during this ramp-down block.
    if (!mon_on) {
        monitor_ring_.drain_to_latest(0);
    }
}

// --- ADIF 3.1.4 QSO Logger ---

/// @brief Configures the persistent ADIF `.adi` log file path under the ADIF mutex.
/// @param path Filesystem path to the primary log file.
/// @return True if loaded/initialized successfully; false on error.
bool KiloCWEngine::set_log_path(const std::string& path) {
    std::lock_guard<std::mutex> lock(adif_mu_);
    return adif_logger_.set_log_path(path);
}

/// @brief Returns the currently configured ADIF log file path.
/// @return Primary log path string.
std::string KiloCWEngine::log_path() const {
    std::lock_guard<std::mutex> lock(adif_mu_);
    return adif_logger_.log_path();
}

/// @brief Updates operator & station profile defaults auto-populated into ADIF 3.1.4 records.
void KiloCWEngine::set_station_profile(const StationProfile& profile) {
    std::lock_guard<std::mutex> lock(adif_mu_);
    adif_logger_.set_station_profile(profile);
}

/// @brief Returns a copy of the active operator & station profile.
StationProfile KiloCWEngine::station_profile() const {
    std::lock_guard<std::mutex> lock(adif_mu_);
    return adif_logger_.station_profile();
}

/// @brief Logs a QSO record, auto-attaching active chat notes, advancing the QSO boundary, and publishing to OrdnanceOS sync.
/// @param record QSO metadata to log.
/// @return True if the QSO was valid and written to the ADIF log; false otherwise.
bool KiloCWEngine::log_qso(const QsoRecord& record) {
    // Auto-populate <NOTES> from the active QSO chat window if the caller did not supply custom notes.
    QsoRecord enriched = record;
    if (enriched.notes.empty()) {
        enriched.notes = chat_transcript_.format_active_qso_notes();
    }

    // Hold adif_mu_ only around ADIF persistence so chat/sync operations do not nest locks.
    bool ok = false;
    {
        std::lock_guard<std::mutex> lock(adif_mu_);
        ok = adif_logger_.log_qso(enriched);
    }
    if (ok) {
        // Advance chat watermark so the next QSO starts with fresh notes, and forward to team sync.
        chat_transcript_.mark_qso_boundary();
        ordnance_sync_.publish_qso(enriched);
    }
    return ok;
}

/// @brief Exports all logged QSOs to a target ADIF file path.
/// @param dest_path Destination `.adi` file path.
/// @return True on success; false on I/O failure.
bool KiloCWEngine::export_adif(const std::string& dest_path) const {
    std::lock_guard<std::mutex> lock(adif_mu_);
    return adif_logger_.export_adif(dest_path);
}

/// @brief Exports QSOs matching a specific contest identifier to a target ADIF file.
/// @param dest_path Destination `.adi` file path.
/// @param contest_id Case-insensitive contest ID filter.
/// @return True on success; false on I/O failure.
bool KiloCWEngine::export_adif_by_contest(const std::string& dest_path,
                                          const std::string& contest_id) const {
    std::lock_guard<std::mutex> lock(adif_mu_);
    return adif_logger_.export_adif_by_contest(dest_path, contest_id);
}

/// @brief Exports QSOs falling within an inclusive UTC date range (`YYYYMMDD`) to a target ADIF file.
/// @param dest_path Destination `.adi` file path.
/// @param start_date_yyyymmdd Inclusive lower bound date string, or empty.
/// @param end_date_yyyymmdd Inclusive upper bound date string, or empty.
/// @return True on success; false on I/O failure.
bool KiloCWEngine::export_adif_by_date_range(const std::string& dest_path,
                                             const std::string& start_date_yyyymmdd,
                                             const std::string& end_date_yyyymmdd) const {
    std::lock_guard<std::mutex> lock(adif_mu_);
    return adif_logger_.export_adif_by_date_range(dest_path, start_date_yyyymmdd, end_date_yyyymmdd);
}

/// @brief Detects whether the live RX audio input stream has stalled beyond @p timeout_ms.
/// @param timeout_ms Stall threshold in milliseconds (floored to >= 200 ms).
/// @return True if live RX audio was previously active and has stopped arriving for at least @p timeout_ms; false otherwise.
bool KiloCWEngine::check_audio_stall_ms(int64_t timeout_ms) const {
    // Synthetic test generator bypasses hardware RX audio, so never report a stall while it is active.
    if (test_signal_enabled_.load(std::memory_order_relaxed)) {
        return false;
    }
    const int64_t last = last_rx_audio_ms_.load(std::memory_order_relaxed);
    if (last <= 0) {
        return false;
    }
    return (monotonic_ms() - last) >= std::max<int64_t>(timeout_ms, 200);
}

/// @brief Arms the RX audio stall watchdog timestamp when platform audio capture starts.
void KiloCWEngine::mark_audio_stream_started() {
    last_rx_audio_ms_.store(monotonic_ms(), std::memory_order_relaxed);
}

/// @brief Records a watchdog-triggered audio stream restart, resets the stall timer, and flushes the monitor ring.
void KiloCWEngine::record_audio_watchdog_recovery() {
    watchdog_recoveries_.fetch_add(1, std::memory_order_relaxed);
    last_rx_audio_ms_.store(monotonic_ms(), std::memory_order_relaxed);
    monitor_ring_.clear();
}

/// @brief Verifies hardware serial keyer liveness, attempts reconnect if dropped, and aborts TX if presence is lost.
/// @return True if keyer is healthy (or simulated); false if disconnected and reconnect failed.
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

/// @brief Returns a copy of all QSO records currently held in the ADIF logger.
/// @return Vector of logged QsoRecord entries.
std::vector<QsoRecord> KiloCWEngine::recent_qsos() const {
    std::lock_guard<std::mutex> lock(adif_mu_);
    return adif_logger_.records();
}

/// @brief Returns the total number of QSOs in the active ADIF log.
/// @return Logged QSO count.
size_t KiloCWEngine::qso_count() const {
    std::lock_guard<std::mutex> lock(adif_mu_);
    return adif_logger_.count();
}

// --- OrdnanceOS Team Sync Scaffold ---

/// @brief Applies OrdnanceOS team synchronization configuration.
/// @param cfg Sync configuration structure (endpoint, callsign, team token, enabled flag).
void KiloCWEngine::configure_ordnance_sync(const net::OrdnanceSyncConfig& cfg) {
    ordnance_sync_.configure(cfg);
}

/// @brief Returns the currently active OrdnanceOS team sync configuration.
/// @return Current OrdnanceSyncConfig snapshot.
net::OrdnanceSyncConfig KiloCWEngine::ordnance_sync_config() const {
    return ordnance_sync_.config();
}

/// @brief Returns the current OrdnanceOS sync connection/health state enum.
/// @return Current OrdnanceSyncState.
net::OrdnanceSyncState KiloCWEngine::ordnance_sync_state() const {
    return ordnance_sync_.state();
}

/// @brief Returns the latest human-readable OrdnanceOS sync status message.
/// @return Status description string.
std::string KiloCWEngine::ordnance_sync_status_message() const {
    return ordnance_sync_.status_message();
}

/// @brief Triggers a connectivity validation check against the configured OrdnanceOS sync endpoint.
/// @return True if the configuration passed validation / probe; false otherwise.
bool KiloCWEngine::test_ordnance_sync_connection() {
    return ordnance_sync_.test_connection();
}

// --- Diagnostic Error Reporting (GitHub Issues & Maintainer Email) ---

/// @brief Records a diagnostic error report from any subsystem.
void KiloCWEngine::report_error(const std::string& component,
                                const std::string& summary,
                                const std::string& details,
                                const std::string& platform_info) {
    error_reporter_.record(component, summary, details, platform_info);
}

/// @brief Clears the latest recorded diagnostic error report.
void KiloCWEngine::clear_error_report() {
    error_reporter_.clear();
}

/// @brief Checks whether a diagnostic error report is currently active.
bool KiloCWEngine::has_error_report() const {
    return error_reporter_.has_error();
}

/// @brief Returns a copy of the latest structured ErrorReport.
diagnostics::ErrorReport KiloCWEngine::latest_error_report() const {
    return error_reporter_.latest();
}

/// @brief Returns a pre-filled GitHub New Issue URL for the latest error report.
std::string KiloCWEngine::latest_error_github_url() const {
    return diagnostics::ErrorReporter::build_github_issue_url(error_reporter_.latest());
}

/// @brief Returns a pre-filled mailto: URI addressed to kilo.kilo.delta8@gmail.com.
std::string KiloCWEngine::latest_error_mailto_url() const {
    return diagnostics::ErrorReporter::build_mailto_url(error_reporter_.latest());
}

/// @brief Formats the latest diagnostic error report as plain text.
std::string KiloCWEngine::latest_error_plain_text() const {
    return diagnostics::ErrorReporter::format_plain_text(error_reporter_.latest());
}

}  // namespace kilocw
