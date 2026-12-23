//---------------------------------------------
// @file: core/tests/test_core.cpp
// @author: John Durham (KD8UFZ)
// @date: 2026-12-06
// @description: Standalone C++20 unit and integration test suite validating KiloCW DSP, CW decoding, TX keyer loopback, ADIF 3.1.4 persistence, C ABI, speaker monitor, and self-healing recovery.
// @license: SPDX-License-Identifier: GPL-3.0-or-later
//---------------------------------------------

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <sstream>
#include <string>
#include <vector>

#include "kilocw/adif/adif_logger.hpp"
#include "kilocw/dsp/fft.hpp"
#include "kilocw/dsp/morse_table.hpp"
#include "kilocw/dsp/rx_pipeline.hpp"
#include "kilocw/dsp/test_signal.hpp"
#include "kilocw/engine.hpp"
#include "kilocw/kilocw_bridge.h"

namespace {

/// @brief Global failure counter incremented by every failed `CHECK` assertion across the test suite.
int g_failures = 0;

/// @brief Resolves a safe cross-platform writable scratch directory without throwing on Windows/POSIX.
/// @param subdir Subdirectory name appended to the OS temp directory.
/// @return Resolved scratch directory path.
std::filesystem::path make_test_temp_dir(const char* subdir) {
    std::error_code ec;
    std::filesystem::path base = std::filesystem::temp_directory_path(ec);
    if (ec || base.empty()) {
#if defined(_WIN32)
        if (const char* local_app = std::getenv("LOCALAPPDATA"); local_app != nullptr && local_app[0] != '\0') {
            base = std::filesystem::path(local_app) / "Temp";
        } else if (const char* profile = std::getenv("USERPROFILE"); profile != nullptr && profile[0] != '\0') {
            base = std::filesystem::path(profile);
        } else {
            base = std::filesystem::current_path(ec);
        }
#else
        if (const char* home = std::getenv("HOME"); home != nullptr && home[0] != '\0') {
            base = std::filesystem::path(home);
        } else {
            base = std::filesystem::current_path(ec);
        }
#endif
    }
    const auto dir = base / subdir;
    std::filesystem::remove_all(dir, ec);
    return dir;
}

/// @brief Minimal non-aborting test assertion macro that logs file, line, and diagnostic message on failure.
#define CHECK(cond, msg)                                                        \
    do {                                                                        \
        if (!(cond)) {                                                          \
            std::cerr << "[FAIL] " << __FILE__ << ":" << __LINE__ << " — "      \
                      << (msg) << "\n";                                         \
            ++g_failures;                                                       \
        }                                                                       \
    } while (0)

/// @brief Verifies RealFFT frequency bin localization and single-sided dBFS amplitude calibration for a 700 Hz sine wave.
void test_fft_peak_accuracy() {
    // Synthesize a 2048-point 700 Hz sine wave at 12 kHz (matching the 4x-decimated waterfall sample rate).
    constexpr int sr = 12000;
    constexpr size_t n = 2048;
    kilocw::dsp::RealFFT fft(n);
    std::vector<float> sig(n);
    constexpr double two_pi = 6.283185307179586476925286766559;
    for (size_t i = 0; i < n; ++i) {
        sig[i] = 0.8f * static_cast<float>(std::sin(two_pi * 700.0 * static_cast<double>(i) / sr));
    }
    std::vector<float> db(fft.num_bins());
    fft.compute_magnitude_db(sig.data(), db.data());

    size_t max_bin = 0;
    float max_val = -200.0f;
    for (size_t i = 1; i < db.size(); ++i) {
        if (db[i] > max_val) {
            max_val = db[i];
            max_bin = i;
        }
    }
    // Bin spacing is 12000/2048 ~= 5.86 Hz; 0.8 amplitude corresponds to 20*log10(0.8) ~= -1.94 dBFS.
    const float peak_hz = static_cast<float>(max_bin) * (static_cast<float>(sr) / static_cast<float>(n));
    CHECK(std::abs(peak_hz - 700.0f) <= 6.5f, "FFT peak frequency should be within 6.5 Hz of 700 Hz");
    CHECK(max_val > -4.0f && max_val < 1.0f, "FFT 0.8 amplitude sine peak should be near -1.9 dBFS");
}

/// @brief Tests end-to-end RX CW decoding and WPM tracking across varying speeds, pitches, QSB, and noise levels.
/// @param wpm Ground-truth Morse transmission speed in WPM.
/// @param freq_hz Carrier pitch in Hz.
/// @param noise_amp Simulated HF band noise amplitude.
void test_adaptive_cw_decoder_wpm(float wpm, float freq_hz, float noise_amp) {
    constexpr int sr = 48000;
    kilocw::dsp::TestSignalGenerator gen(sr);
    // Repeat twice so adaptive WPM settles on first pass and decodes cleanly on second with QSB and QRN active.
    const std::string msg = "CQ CQ DE KD8UFZ K   ";
    gen.configure(sr, freq_hz, wpm, msg, 0.38f, noise_amp, true, true);

    // Lock RX pipeline to the exact tone pitch and capture all emitted text.
    kilocw::dsp::RxPipeline rx(sr);
    rx.set_lock_frequency(freq_hz);
    std::string decoded;
    rx.set_text_callback([&](const std::string& s) { decoded += s; });

    // Compute enough duration for ~2.2 repetitions of message (~240 dit units per pass).
    const double dit_sec = 1.2 / static_cast<double>(wpm);
    const double est_sec = std::max(8.0, dit_sec * 240.0 * 2.2);
    const size_t total_samples = static_cast<size_t>(est_sec * sr);
    std::vector<float> buf(1024);

    // Stream synthetic audio in realistic 1024-sample hardware callback chunks.
    size_t done = 0;
    while (done < total_samples) {
        const size_t n = std::min(buf.size(), total_samples - done);
        gen.generate(buf.data(), n);
        rx.process_samples(buf.data(), n);
        done += n;
    }

    // Verify both accurate text recovery and WPM estimator convergence within tolerance.
    const auto tel = rx.telemetry();
    const bool found_call = decoded.find("DE KD8UFZ K") != std::string::npos;
    if (!found_call) {
        std::cerr << "  [DEBUG " << wpm << " WPM] decoded=\"" << decoded
                  << "\" est_wpm=" << tel.estimated_wpm << " snr=" << tel.snr_db << "\n";
    }
    CHECK(found_call, "Should decode 'DE KD8UFZ K' at " + std::to_string(static_cast<int>(wpm)) + " WPM");
    CHECK(std::abs(tel.estimated_wpm - wpm) <= std::max(3.5f, wpm * 0.16f),
          "Estimated WPM should track true WPM (" + std::to_string(static_cast<int>(wpm)) + ")");
}

/// @brief Verifies that adaptive squelch and debounce emit zero spurious characters on pure HF noise + QRN crashes.
void test_noise_and_static_rejection() {
    constexpr int sr = 48000;
    kilocw::dsp::TestSignalGenerator noise_only(sr);
    // Zero CW signal amplitude, pure HF band noise + impulsive static crashes.
    noise_only.configure(sr, 700.0f, 20.0f, "CQ CQ", 0.0f, 0.15f, false, true);

    kilocw::dsp::RxPipeline rx(sr);
    rx.set_lock_frequency(700.0f);
    std::string decoded;
    rx.set_text_callback([&](const std::string& s) { decoded += s; });

    // ~8.5 seconds of pure QRN/band noise.
    std::vector<float> buf(1024);
    for (int i = 0; i < 400; ++i) {
        noise_only.generate(buf.data(), buf.size());
        rx.process_samples(buf.data(), buf.size());
    }

    if (!decoded.empty()) {
        std::cerr << "  [DEBUG noise-only] falsely decoded=\"" << decoded << "\"\n";
    }
    CHECK(decoded.empty(), "Pure band noise + static crashes must not print false characters");
}

/// @brief Verifies adjacent-channel selectivity: a strong 700 Hz CW signal must not trigger a decoder locked at 450 Hz.
void test_off_frequency_rejection() {
    constexpr int sr = 48000;
    kilocw::dsp::TestSignalGenerator gen(sr);
    gen.configure(sr, 700.0f, 20.0f, "CQ CQ DE KD8UFZ K ", 0.40f, 0.02f, false, false);

    // Tune 250 Hz away from the active 700 Hz signal.
    kilocw::dsp::RxPipeline rx(sr);
    rx.set_lock_frequency(450.0f);
    std::string decoded;
    rx.set_text_callback([&](const std::string& s) { decoded += s; });

    std::vector<float> buf(1024);
    for (int i = 0; i < 300; ++i) {
        gen.generate(buf.data(), buf.size());
        rx.process_samples(buf.data(), buf.size());
    }
    CHECK(decoded.empty(), "Narrow bandpass + Goertzel at 450 Hz must reject 700 Hz signal");
}

/// @brief Validates keyer presence gating, FIFO TX queueing, click-free sidetone loopback decoding, and immediate TX abort.
void test_tx_fifo_and_sidetone_loopback() {
    constexpr int sr = 48000;
    kilocw::KiloCWEngine engine(sr);
    engine.set_lock_frequency(700.0f);
    engine.set_sidetone_frequency(700.0f);
    engine.set_sidetone_volume(0.45f);
    engine.set_tx_sync_to_rx(false);
    engine.set_tx_wpm(22.0f);
    engine.set_tx_mode(kilocw::TxSendMode::SendOnEnter);

    // Unlock TX via Simulated KiloCW Keyer (verifying Keyer Presence Gate blocks TX while disconnected!).
    CHECK(!engine.is_text_tx_unlocked(), "Text TX must start locked when no hardware keyer is connected");
    CHECK(engine.tx_enqueue_line("BLOCKED") == 0, "Presence gate must block TX enqueue while disconnected");
    engine.set_simulated_kilocw_keyer(true);
    CHECK(engine.is_text_tx_unlocked(), "Simulated KiloCW Keyer must unlock text TX");

    // Enqueue two sequential lines and verify FIFO state machine starts item 1 while queuing item 2.
    const uint64_t id1 = engine.tx_enqueue_line("TU 599");
    const uint64_t id2 = engine.tx_enqueue_line("DE W1AW K");
    CHECK(id1 > 0 && id2 > id1, "FIFO queue should assign monotonic IDs");

    auto snap0 = engine.tx_queue_snapshot();
    CHECK(snap0.size() == 2, "Queue should have 2 items");
    CHECK(snap0[0].state == kilocw::TxItemState::Sending, "First item should be SENDING");
    CHECK(snap0[1].state == kilocw::TxItemState::Queued, "Second item should be QUEUED");

    // Loopback TX sidetone directly into RX pipeline and measure maximum sample-to-sample derivative for clicks.
    std::vector<float> tx_buf(512);
    float max_step_delta = 0.0f;
    float prev_sample = 0.0f;
    std::string rx_decoded;

    // 10 seconds at 22 WPM is plenty for both strings to finish keying and flush inter-word spacing.
    const size_t total_blocks = static_cast<size_t>((10.0 * sr) / static_cast<double>(tx_buf.size()));
    for (size_t b = 0; b < total_blocks; ++b) {
        engine.render_tx_audio(tx_buf.data(), tx_buf.size(), sr);
        for (float s : tx_buf) {
            max_step_delta = std::max(max_step_delta, std::abs(s - prev_sample));
            prev_sample = s;
        }
        engine.process_rx_audio(tx_buf.data(), tx_buf.size());
        rx_decoded += engine.drain_rx_text();
    }

    auto snap1 = engine.tx_queue_snapshot();
    CHECK(snap1.size() == 2 &&
              snap1[0].state == kilocw::TxItemState::Sent &&
              snap1[1].state == kilocw::TxItemState::Sent,
          "Both FIFO items should complete sequentially as SENT");

    // Max adjacent sample delta of a 700 Hz sine at amplitude 0.45 is 0.45 * 2*pi*700/48000 ~= 0.041;
    // a hard unshaped keying click would jump by up to 0.45!
    CHECK(max_step_delta < 0.08f, "Raised-cosine sidetone must be click-free (no step discontinuities)");

    if (rx_decoded.find("TU 599") == std::string::npos ||
        rx_decoded.find("DE W1AW K") == std::string::npos) {
        std::cerr << "  [DEBUG TX->RX loopback] decoded=\"" << rx_decoded << "\"\n";
    }
    CHECK(rx_decoded.find("TU 599") != std::string::npos &&
              rx_decoded.find("DE W1AW K") != std::string::npos,
          "TX sidetone loopback should decode both FIFO strings cleanly");

    // Verify abort immediately cancels both active & queued items and releases key-down.
    engine.tx_enqueue_line("CQ CQ CQ");
    engine.tx_enqueue_line("TEST TEST");
    engine.render_tx_audio(tx_buf.data(), tx_buf.size(), sr);
    CHECK(engine.tx_is_transmitting(), "Engine should be transmitting before abort");
    engine.tx_abort();
    CHECK(!engine.tx_is_transmitting(), "Abort must stop transmission immediately");
    CHECK(!engine.tx_is_key_down(), "Abort must force key-up immediately");
}

/// @brief Tests Send-As-You-Type mode where live typed characters append to a single active SENDING item.
void test_send_as_you_type() {
    constexpr int sr = 48000;
    kilocw::KiloCWEngine engine(sr);
    engine.set_tx_sync_to_rx(false);
    engine.set_tx_wpm(25.0f);
    engine.set_tx_mode(kilocw::TxSendMode::SendAsYouType);
    engine.set_simulated_kilocw_keyer(true);

    // Type two characters live and confirm they coalesce into one SENDING queue item.
    engine.tx_append_live_char('K');
    engine.tx_append_live_char('7');
    auto snap = engine.tx_queue_snapshot();
    CHECK(snap.size() == 1 && snap[0].text == "K7" && snap[0].state == kilocw::TxItemState::Sending,
          "Send-As-You-Type should append live chars to single SENDING item");

    // Render ~2.1 seconds of audio so both characters complete keying.
    std::vector<float> buf(512);
    for (int i = 0; i < 200; ++i) {
        engine.render_tx_audio(buf.data(), buf.size(), sr);
    }
    snap = engine.tx_queue_snapshot();
    CHECK(snap[0].chars_sent == 2, "Live typed chars should finish keying");
}

/// @brief Validates ADIF 3.1.4 band derivation, tag formatting/byte-lengths, file export, and disk reload.
void test_adif_314_persistence_and_export() {
    using kilocw::adif::AdifLogger;

    // Spot-check frequency-to-band derivation across HF and VHF amateur bands.
    CHECK(AdifLogger::derive_band_from_freq_str("7.030") == "40m", "7.030 MHz -> 40m");
    CHECK(AdifLogger::derive_band_from_freq_str("14.060") == "20m", "14.060 MHz -> 20m");
    CHECK(AdifLogger::derive_band_from_freq_str("3.560") == "80m", "3.560 MHz -> 80m");
    CHECK(AdifLogger::derive_band_from_freq_str("21.060") == "15m", "21.060 MHz -> 15m");
    CHECK(AdifLogger::derive_band_from_freq_str("28.060") == "10m", "28.060 MHz -> 10m");
    CHECK(AdifLogger::derive_band_from_freq_str("144.200") == "2m", "144.200 MHz -> 2m");

    const auto tmp_dir = make_test_temp_dir("kilocw_test_adif");
    const std::string log_file = (tmp_dir / "kilocw_log.adi").string();
    const std::string exp_file = (tmp_dir / "export.adi").string();

    // Log a QSO with lowercase callsign and omitted band/mode to verify auto-normalization and export.
    {
        AdifLogger logger;
        CHECK(logger.set_log_path(log_file), "Should initialize ADIF log file");

        kilocw::QsoRecord rec{};
        rec.callsign = "kd8ufz";
        rec.qso_date = "20261205";
        rec.time_on = "201500";
        rec.time_off = "201630";
        rec.freq_mhz = "7.030";
        rec.rst_sent = "599";
        rec.rst_rcvd = "579";
        rec.comment = "John OH QRP 5W";

        CHECK(logger.log_qso(rec), "Should append QSO record");
        CHECK(logger.count() == 1, "QSO count should be 1");
        CHECK(logger.export_adif(exp_file), "Should export ADIF 3.1.4 file");
    }

    // Verify raw serialized ADIF 3.1.4 header and exact length-prefixed field tags.
    // Scope ifstream tightly so Windows releases its file handle before remove_all(tmp_dir).
    std::string content;
    {
        std::ifstream ifs(exp_file);
        std::ostringstream ss;
        ss << ifs.rdbuf();
        content = ss.str();
    }

    CHECK(content.find("<ADIF_VER:5>3.1.4") != std::string::npos, "Must include ADIF 3.1.4 version tag");
    CHECK(content.find("<EOH>") != std::string::npos, "Must include <EOH>");
    CHECK(content.find("<CALL:6>KD8UFZ") != std::string::npos, "Must uppercase callsign with exact length");
    CHECK(content.find("<QSO_DATE:8>20261205") != std::string::npos, "Must include QSO_DATE");
    CHECK(content.find("<TIME_ON:6>201500") != std::string::npos, "Must include TIME_ON");
    CHECK(content.find("<FREQ:5>7.030") != std::string::npos, "Must include FREQ");
    CHECK(content.find("<BAND:3>40m") != std::string::npos, "Must auto-derive BAND=40m");
    CHECK(content.find("<MODE:2>CW") != std::string::npos, "Must auto-fill MODE=CW");
    CHECK(content.find("<RST_SENT:3>599") != std::string::npos, "Must include RST_SENT");
    CHECK(content.find("<RST_RCVD:3>579") != std::string::npos, "Must include RST_RCVD");
    CHECK(content.find("<COMMENT:14>John OH QRP 5W") != std::string::npos, "Must include COMMENT with exact length");
    CHECK(content.find("<EOR>") != std::string::npos, "Must include <EOR>");

    // Verify persistence reload into a fresh AdifLogger instance.
    AdifLogger reloaded;
    CHECK(reloaded.set_log_path(log_file), "Should reload persisted ADIF log");
    CHECK(reloaded.count() == 1, "Reloaded log should have 1 QSO");
    CHECK(reloaded.records()[0].callsign == "KD8UFZ", "Reloaded callsign must match");
    CHECK(reloaded.records()[0].band == "40m", "Reloaded band must match");

    std::error_code rm_ec;
    std::filesystem::remove_all(tmp_dir, rm_ec);
}

/// @brief Exercises the C ABI bridge (`kilocw_bridge.h`) with the internal test signal, waterfall draining, and band helper.
void test_c_abi_test_signal_pipeline() {
    KiloCWEngineHandle* h = kilocw_create(48000);
    CHECK(h != nullptr, "kilocw_create should return valid handle");

    kilocw_set_lock_frequency(h, 700.0f);
    kilocw_set_test_signal_enabled(h, true);
    CHECK(kilocw_is_test_signal_enabled(h), "Test signal should report enabled");

    std::vector<float> out(512);
    std::vector<float> wf_buf(32 * KILOCW_WATERFALL_BINS);
    size_t total_wf_rows = 0;
    std::string decoded;
    char text_buf[512];

    // Run ~12 seconds (1125 * 512 samples) of real-time test signal through render_tx_audio and drain outputs.
    for (int i = 0; i < 1125; ++i) {
        kilocw_render_tx_audio(h, out.data(), out.size(), 48000);
        total_wf_rows += kilocw_drain_waterfall_rows(h, wf_buf.data(), 32);
        const size_t n = kilocw_drain_rx_text(h, text_buf, sizeof(text_buf));
        if (n > 0) {
            decoded.append(text_buf, n);
        }
    }

    CHECK(total_wf_rows > 400, "Test signal should produce continuous waterfall FFT rows");
    CHECK(decoded.find("KD8UFZ") != std::string::npos, "C ABI test signal must decode KD8UFZ");

    // Verify stateless C ABI band-derivation utility.
    char band[16] = {};
    kilocw_derive_band("14.060", band, sizeof(band));
    CHECK(std::strcmp(band, "20m") == 0, "C ABI kilocw_derive_band('14.060') == '20m'");

    kilocw_destroy(h);
}

/// @brief Tests 200 Hz low-pitch CW decoding, USB keyer profile matching, RX/TX chat-to-ADIF `<NOTES>`, and OrdnanceOS sync stub.
void test_200hz_low_pitch_and_chat_adif_notes_and_registry() {
    // 1. 200 Hz low-pitch decoding validates bandpass selectivity near the lower waterfall edge.
    test_adaptive_cw_decoder_wpm(20.0f, 200.0f, 0.03f);

    // 2. Keyer Profile Registry matching (KiloCW Native, K1EL WinKeyer, Digirig DTR/RTS).
    kilocw::keyer::KeyerProfileRegistry reg;
    auto kc = reg.match_usb_device(0x1209, 0x4B43, "KiloCW Hardware Keyer", "/dev/cu.usbmodemKC1");
    CHECK(kc.has_value() && kc->id == "kilocw_native" && kc->has_integrated_trs_audio,
          "Registry must match proprietary KiloCW Keyer with integrated TRS audio");

    auto wk = reg.match_usb_device(0x0403, 0x6001, "K1EL WinKeyer USB", "/dev/cu.usbserial-WK");
    CHECK(wk.has_value() && wk->protocol == kilocw::KeyerProtocol::WinKeyer && wk->baud_rate == 1200,
          "Registry must match K1EL WinKeyer at 1200 baud");

    auto dr = reg.match_usb_device(0x10C4, 0xEA60, "Digirig Mobile", "/dev/cu.SLAB_USBtoUART");
    CHECK(dr.has_value() && dr->protocol == kilocw::KeyerProtocol::SerialDtrRts && dr->use_dtr_key,
          "Registry must match Digirig DTR/RTS keyer");

    // 3. Two-color RX/TX chat transcript -> ADIF 3.1.4 <NOTES> embedding & OrdnanceOS stub validation.
    constexpr int sr = 48000;
    kilocw::KiloCWEngine eng(sr);
    eng.set_lock_frequency(200.0f);
    CHECK(std::abs(eng.lock_frequency() - 200.0f) < 0.1f, "Lock frequency must support 200 Hz");

    const auto tmp_dir = make_test_temp_dir("kilocw_v002_test");
    const std::string log_file = (tmp_dir / "log.adi").string();
    eng.set_log_path(log_file);

    kilocw::net::OrdnanceSyncConfig oc{};
    oc.enabled = true;
    oc.endpoint_url = "https://ordnance.local:8443/api/v1/cw";
    oc.node_callsign = "KD8UFZ";
    eng.configure_ordnance_sync(oc);
    CHECK(eng.test_ordnance_sync_connection(), "OrdnanceOS sync stub should validate cleanly");

    // Feed 200 Hz RX signal (~10s for full message), then send TX reply via simulated KiloCW keyer.
    eng.configure_test_signal(200.0f, 22.0f, "CQ DE KD8UFZ K   ");
    eng.set_test_signal_enabled(true);
    std::vector<float> buf(512);
    for (int i = 0; i < 950; ++i) {
        eng.render_tx_audio(buf.data(), buf.size(), sr);
    }
    eng.set_test_signal_enabled(false);

    eng.set_simulated_kilocw_keyer(true);
    eng.set_tx_sync_to_rx(false);
    eng.set_tx_wpm(25.0f);
    eng.tx_enqueue_line("TU 599 DE W1AW");
    for (int i = 0; i < 550; ++i) {
        eng.render_tx_audio(buf.data(), buf.size(), sr);
    }

    const auto chat = eng.chat_snapshot();
    bool has_rx = false, has_tx = false;
    for (const auto& m : chat) {
        if (m.direction == kilocw::ChatDirection::Rx && m.text.find("KD8UFZ") != std::string::npos) has_rx = true;
        if (m.direction == kilocw::ChatDirection::Tx && m.text.find("TU 599") != std::string::npos) has_tx = true;
    }
    CHECK(has_rx && has_tx, "Chat transcript must contain both RX and TX conversation turns");

    kilocw::QsoRecord rec{};
    rec.callsign = "KD8UFZ";
    rec.freq_mhz = "7.030";
    rec.comment = "John OH";
    CHECK(eng.log_qso(rec), "Should commit QSO with auto-attached <NOTES> transcript");

    // Verify <NOTES:len> was written to ADIF 3.1.4 file and QSO buffer boundary advanced cleanly.
    // Scope ifstream tightly so Windows releases its file lock before remove_all(tmp_dir).
    std::string adif;
    {
        std::ifstream ifs(log_file);
        std::ostringstream ss;
        ss << ifs.rdbuf();
        adif = ss.str();
    }
    CHECK(adif.find("<NOTES:") != std::string::npos, "ADIF file must contain <NOTES:len> tag");
    CHECK(adif.find("RX]") != std::string::npos && adif.find("TX]") != std::string::npos,
          "ADIF <NOTES> must contain both [HH:MMZ RX] and [HH:MMZ TX] chat transcript lines");
    CHECK(eng.active_qso_chat_notes().empty(), "Active QSO chat buffer must reset after QSO commit");

    std::error_code rm_ec;
    std::filesystem::remove_all(tmp_dir, rm_ec);
}

/// @brief Tests live RX-to-speaker pass-through volume scaling, automatic muting during TX, and clean resumption after abort.
void test_speaker_monitor_passthrough_and_tx_automute() {
    constexpr int sr = 48000;
    kilocw::KiloCWEngine eng(sr);
    eng.set_sidetone_volume(0.0f);  // isolate speaker pass-through from sidetone in this assertion
    eng.set_speaker_monitor_volume(0.8f);

    // Prepare a 512-sample 700 Hz 0.5-amplitude RX test tone.
    std::vector<float> rx_tone(512);
    std::vector<float> spk_out(512);
    constexpr double two_pi = 6.283185307179586476925286766559;
    for (size_t i = 0; i < rx_tone.size(); ++i) {
        rx_tone[i] = 0.5f * static_cast<float>(std::sin(two_pi * 700.0 * static_cast<double>(i) / sr));
    }

    // 1. Monitor OFF -> output must remain completely silent.
    eng.set_speaker_monitor_enabled(false);
    eng.process_rx_audio(rx_tone.data(), rx_tone.size());
    eng.render_tx_audio(spk_out.data(), spk_out.size(), sr);
    float peak_off = 0.0f;
    for (float s : spk_out) peak_off = std::max(peak_off, std::abs(s));
    CHECK(peak_off < 1e-5f, "Speaker output must be silent when Speaker Monitor is OFF");

    // 2. Monitor ON -> incoming RX audio plays cleanly at monitor volume (~0.5 * 0.8 = 0.4).
    eng.set_speaker_monitor_enabled(true);
    eng.process_rx_audio(rx_tone.data(), rx_tone.size());
    eng.render_tx_audio(spk_out.data(), spk_out.size(), sr);
    float peak_on = 0.0f;
    for (float s : spk_out) peak_on = std::max(peak_on, std::abs(s));
    CHECK(peak_on > 0.30f && peak_on <= 0.45f,
          "Speaker Monitor ON must pass through incoming RX audio at configured volume");

    // 3. Active TX transmission -> must auto-mute speaker pass-through to prevent feedback.
    eng.set_simulated_kilocw_keyer(true);
    eng.set_tx_wpm(20.0f);
    eng.tx_enqueue_line("CQ CQ");
    // Render 2 blocks (~21 ms) so the 4 ms mute ramp settles completely to zero.
    eng.process_rx_audio(rx_tone.data(), rx_tone.size());
    eng.render_tx_audio(spk_out.data(), spk_out.size(), sr);
    eng.process_rx_audio(rx_tone.data(), rx_tone.size());
    eng.render_tx_audio(spk_out.data(), spk_out.size(), sr);
    CHECK(eng.is_speaker_monitor_muted_by_tx(), "Monitor must report auto-muted during active TX");
    float peak_tx = 0.0f;
    for (float s : spk_out) peak_tx = std::max(peak_tx, std::abs(s));
    CHECK(peak_tx < 1e-4f, "Speaker pass-through must be muted during active TX");

    // 4. After TX aborts -> pass-through automatically resumes cleanly.
    eng.tx_abort();
    eng.process_rx_audio(rx_tone.data(), rx_tone.size());
    eng.render_tx_audio(spk_out.data(), spk_out.size(), sr);
    float peak_resumed = 0.0f;
    for (float s : spk_out) peak_resumed = std::max(peak_resumed, std::abs(s));
    CHECK(!eng.is_speaker_monitor_muted_by_tx(), "Monitor should no longer be TX-muted after TX stops");
    CHECK(peak_resumed > 0.30f, "Speaker Monitor must resume passing RX audio once TX ends");
}

/// @brief Tests DSP NaN/Inf self-healing, ADIF contest/date-range filtered exports, `.bak` corruption recovery, and ESP32-S3 matching.
void test_self_healing_dsp_and_adif_backup_and_filters() {
    // 1. Self-healing DSP NaN/Inf guard: inject NaN/+Inf/-Inf and verify all telemetry stays finite.
    kilocw::dsp::RxPipeline rx(48000);
    rx.set_lock_frequency(700.0f);
    std::vector<float> bad(256, 0.0f);
    bad[10] = std::numeric_limits<float>::quiet_NaN();
    bad[42] = std::numeric_limits<float>::infinity();
    bad[99] = -std::numeric_limits<float>::infinity();
    rx.process_samples(bad.data(), bad.size());
    const auto tel = rx.telemetry();
    CHECK(std::isfinite(tel.snr_db) && std::isfinite(tel.signal_level) && std::isfinite(tel.estimated_wpm),
          "DSP pipeline must remain finite and self-heal after NaN/Inf input samples");

    // 2. Atomic ADIF persistence, backup recovery, <CONTEST_ID>, and filtered exports.
    const auto tmp_dir = make_test_temp_dir("kilocw_v004_adif_test");
    const std::string log_path = (tmp_dir / "kilocw_log.adi").string();
    const std::string contest_out = (tmp_dir / "pota.adi").string();
    const std::string date_out = (tmp_dir / "range.adi").string();

    {
        kilocw::adif::AdifLogger logger;
        CHECK(logger.set_log_path(log_path), "Initialize atomic ADIF log");

        // Log three QSOs spanning two contest IDs and three UTC dates.
        kilocw::QsoRecord q1{};
        q1.callsign = "W1AW";
        q1.qso_date = "20261201";
        q1.freq_mhz = "7.030";
        q1.contest_id = "POTA";
        CHECK(logger.log_qso(q1), "Log QSO 1 (POTA)");

        kilocw::QsoRecord q2{};
        q2.callsign = "K7RAT";
        q2.qso_date = "20261205";
        q2.freq_mhz = "14.035";
        q2.contest_id = "CWT";
        CHECK(logger.log_qso(q2), "Log QSO 2 (CWT)");

        kilocw::QsoRecord q3{};
        q3.callsign = "N0CALL";
        q3.qso_date = "20261206";
        q3.freq_mhz = "7.040";
        q3.contest_id = "POTA";
        CHECK(logger.log_qso(q3), "Log QSO 3 (POTA)");

        CHECK(logger.export_adif_by_contest(contest_out, "POTA"), "Export filtered by POTA contest");
        CHECK(logger.export_adif_by_date_range(date_out, "20261204", "20261206"), "Export filtered by date range");
    }

    auto read_all = [](const std::string& p) {
        std::ifstream ifs(p);
        std::ostringstream ss;
        ss << ifs.rdbuf();
        return ss.str();
    };

    const auto pota_recs = kilocw::adif::AdifLogger::parse_adif_content(read_all(contest_out));
    CHECK(pota_recs.size() == 2 && pota_recs[0].contest_id == "POTA" && pota_recs[1].contest_id == "POTA",
          "Contest export must contain exactly the 2 POTA QSOs");

    const auto date_recs = kilocw::adif::AdifLogger::parse_adif_content(read_all(date_out));
    CHECK(date_recs.size() == 2 && date_recs[0].callsign == "K7RAT" && date_recs[1].callsign == "N0CALL",
          "Date-range export must contain exactly QSOs within 20261204..20261206");

    // Simulate corrupted/truncated primary ADIF log -> verify automatic .bak recovery on reload.
    {
        std::ofstream corrupt(log_path, std::ios::out | std::ios::trunc);
        corrupt << "CORRUPT_NO_RECORDS";
    }
    {
        kilocw::adif::AdifLogger recovered;
        CHECK(recovered.set_log_path(log_path), "Reload after simulated corruption");
        CHECK(recovered.count() >= 2, "Must recover valid QSOs automatically from .bak backup");
    }

    // 3. Espressif ESP32-S3 Keyer Registry match verifies VID 0x303A detection and SOH handshake command.
    kilocw::keyer::KeyerProfileRegistry reg;
    auto esp = reg.match_usb_device(0x303A, 0x1001, "KiloCW Keyer Hub", "/dev/cu.usbmodem1101");
    CHECK(esp.has_value() && esp->id == "kilocw_native" && esp->handshake_cmd == "\x01ID?\n",
          "Registry must match Espressif ESP32-S3 KiloCW Keyer Hub with \\x01ID? handshake");

    std::error_code rm_ec;
    std::filesystem::remove_all(tmp_dir, rm_ec);
}

/// @brief Verifies centralized ErrorReporter GitHub Issue URL, maintainer email mailto URL,
///        plain-text payload formatting, and C ABI round-trip lifecycle.
void test_error_reporter_urls() {
    auto* h = kilocw_create(48000);
    CHECK(h != nullptr, "Create handle for ErrorReporter test");
    CHECK(!kilocw_has_error_report(h), "Fresh engine must have no active error report");

    kilocw_report_error(
        h,
        "CoreAudio",
        "AVAudioIONodeImpl::SetOutputFormat failed",
        "Device: MacBook Pro Microphone (2ch @ 48000 Hz)",
        "macOS 15.8.3 (x86_64)");
    CHECK(kilocw_has_error_report(h), "Engine must report active error after kilocw_report_error");

    char gh_url[2048] = {};
    char mail_url[2048] = {};
    char plain[2048] = {};
    CHECK(kilocw_get_error_github_url(h, gh_url, sizeof(gh_url)) > 0, "GitHub URL must be non-empty");
    CHECK(kilocw_get_error_mailto_url(h, mail_url, sizeof(mail_url)) > 0, "Mailto URL must be non-empty");
    CHECK(kilocw_get_error_plain_text(h, plain, sizeof(plain)) > 0, "Plain text report must be non-empty");

    const std::string gh(gh_url);
    const std::string mail(mail_url);
    const std::string txt(plain);

    CHECK(gh.find("https://github.com/kilodelta8/KiloCW/issues/new?") == 0,
          "GitHub URL must target kilodelta8/KiloCW new issue endpoint");
    CHECK(gh.find("CoreAudio") != std::string::npos, "GitHub URL must include component name");
    CHECK(mail.find("mailto:kilo.kilo.delta8@gmail.com?") == 0,
          "Mailto URL must target kilo.kilo.delta8@gmail.com");
    CHECK(txt.find("kilo.kilo.delta8@gmail.com") != std::string::npos &&
              txt.find("https://github.com/kilodelta8/KiloCW/issues") != std::string::npos,
          "Plain text report must include both GitHub Issues and maintainer email contacts");

    kilocw_clear_error_report(h);
    CHECK(!kilocw_has_error_report(h), "Error report must clear after kilocw_clear_error_report");
    kilocw_destroy(h);
}

/// @brief Verifies v1.0.0-Alpha turn-based multi-line RX chat grouping (K/KN/AR/SK/EE/custom ProSigns)
///        and StationProfile ADIF 3.1.4 auto-population.
void test_v017_turn_bubbles_and_station_profile() {
    // 1. Multi-line RX chat turns stay inside one bubble until an explicit End-of-Turn ProSign arrives.
    kilocw::chat::ChatTranscript chat;
    chat.set_end_of_turn_prosigns({"K", "KN", "AR", "SK", "EE", "OVER"});
    chat.append_rx("CQ CQ DE KD8UFZ ", "7.030", "40m");
    chat.append_rx("KD8UFZ ", "7.030", "40m");
    chat.append_rx("UR RST 599 NAME JOHN ", "7.030", "40m");
    CHECK(chat.size() == 1, "Multiple RX chunks without end-of-turn ProSign must stay in ONE bubble");

    // Ending turn with 'K ' closes bubble 1; next RX starts bubble 2.
    chat.append_rx("HW CPY K ", "7.030", "40m");
    chat.append_rx("KD8UFZ DE W1AW ", "7.030", "40m");
    CHECK(chat.size() == 2, "Receiving 'K ' followed by next station must open a second RX bubble");

    // Custom end-of-turn ProSign 'OVER ' also splits cleanly into bubble 3.
    chat.append_rx("73 OVER ", "7.030", "40m");
    chat.append_rx("EE ", "7.030", "40m");
    CHECK(chat.size() == 3, "Custom End-of-Turn ProSign 'OVER' must start a new RX bubble");

    // 2. StationProfile ADIF 3.1.4 auto-population.
    const auto tmp_dir = make_test_temp_dir("kilocw_v017_station");
    const std::string log_path = (tmp_dir / "station_log.adi").string();
    {
        kilocw::adif::AdifLogger logger;
        kilocw::StationProfile sp{};
        sp.station_callsign = "kd8ufz";
        sp.operator_name = "John Durham";
        sp.my_gridsquare = "em79";
        sp.my_rig = "YouKits HB-1B Mk3";
        sp.tx_pwr = "5";
        sp.my_cq_zone = "4";
        sp.my_itu_zone = "8";
        logger.set_station_profile(sp);
        CHECK(logger.set_log_path(log_path), "Initialize station profile ADIF log");

        kilocw::QsoRecord rec{};
        rec.callsign = "W1AW";
        rec.freq_mhz = "7.030";
        CHECK(logger.log_qso(rec), "Log QSO with auto-populated station profile");
    }

    std::string adif;
    {
        std::ifstream ifs(log_path);
        std::ostringstream ss;
        ss << ifs.rdbuf();
        adif = ss.str();
    }
    CHECK(adif.find("<STATION_CALLSIGN:6>KD8UFZ") != std::string::npos, "Must emit <STATION_CALLSIGN>");
    CHECK(adif.find("<OPERATOR:11>John Durham") != std::string::npos, "Must emit <OPERATOR>");
    CHECK(adif.find("<MY_GRIDSQUARE:4>EM79") != std::string::npos, "Must emit <MY_GRIDSQUARE>");
    CHECK(adif.find("<MY_RIG:17>YouKits HB-1B Mk3") != std::string::npos, "Must emit <MY_RIG>");
    CHECK(adif.find("<TX_PWR:1>5") != std::string::npos, "Must emit <TX_PWR>");
    CHECK(adif.find("<MY_CQ_ZONE:1>4") != std::string::npos, "Must emit <MY_CQ_ZONE>");
    CHECK(adif.find("<MY_ITU_ZONE:1>8") != std::string::npos, "Must emit <MY_ITU_ZONE>");

    std::error_code ec;
    std::filesystem::remove_all(tmp_dir, ec);
}

/// @brief Verifies Keyer Hub `\x03` physical paddle echo routing into TX chat bubbles + ADIF `<NOTES>` and C ABI hub configuration.
void test_keyer_hub_paddle_echo_and_config() {
    kilocw::KiloCWEngine eng(48000);
    eng.set_operating_freq_mhz("7.030");
    eng.inject_paddle_echo_text("DE KD8UFZ K");

    const auto chat = eng.chat_snapshot();
    CHECK(chat.size() == 1, "Paddle echo must create one TX chat bubble");
    CHECK(chat[0].direction == kilocw::ChatDirection::Tx, "Paddle echo bubble must be TX direction");
    CHECK(chat[0].text.find("DE KD8UFZ K") != std::string::npos, "TX bubble must contain echoed paddle text");

    const std::string notes = eng.active_qso_chat_notes();
    CHECK(notes.find("DE KD8UFZ K") != std::string::npos, "ADIF <NOTES> must include hand-keyed paddle echo");

    // Verify C ABI hub configuration behavior with simulated keyer off vs on.
    KiloCWEngineHandle* h = kilocw_create(48000);
    CHECK(!kilocw_configure_keyer_hub(h, "HID", "VBAND_CTRL", "IAMBIC_B", false, true),
          "Hub config must return false when no keyer is connected or simulated");
    kilocw_set_simulated_kilocw_keyer(h, true);
    CHECK(kilocw_configure_keyer_hub(h, "HID", "VBAND_CTRL", "IAMBIC_B", true, true),
          "Hub config must return true when simulated KiloCW Keyer Hub is active");
    char echo_buf[32] = {};
    CHECK(kilocw_poll_keyer_paddle_echo(h, echo_buf, sizeof(echo_buf)) == 0,
          "Polling paddle echo on simulated keyer should safely return 0");
    kilocw_destroy(h);
}

/// @brief Helper synthesizing envelope frames directly into CwDecoder with configurable Farnsworth & jitter timing.
std::string run_synthetic_envelope_cw(const std::string& text,
                                      float char_wpm,
                                      float char_space_mult,
                                      float word_space_mult,
                                      float jitter_pct) {
    kilocw::dsp::CwDecoder dec(4.0f);
    std::string out;
    dec.set_text_callback([&](const std::string& s) { out += s; });

    const float dit_ms = 1200.0f / char_wpm;
    auto push_ms = [&](float ms, float amp) {
        const int frames = std::max(1, static_cast<int>(std::lround(ms / 4.0f)));
        for (int f = 0; f < frames; ++f) {
            dec.process_envelope(amp, amp);
        }
    };

    // Prime noise floor with 400 ms quiet floor before keying starts.
    push_ms(400.0f, 0.002f);

    uint32_t rng = 0x12345678u;
    auto jitter = [&](float base_ms) -> float {
        if (jitter_pct <= 0.0f) return base_ms;
        rng = rng * 1664525u + 1013904223u;
        const float u = static_cast<float>((rng >> 8) & 0xFFFFu) / 65535.0f;  // [0, 1]
        const float factor = 1.0f + (u * 2.0f - 1.0f) * jitter_pct;
        return base_ms * factor;
    };

    for (size_t i = 0; i < text.size(); ++i) {
        const char ch = text[i];
        if (ch == ' ') {
            push_ms(jitter(word_space_mult * dit_ms), 0.002f);
            continue;
        }
        const std::string_view pat = kilocw::dsp::MorseTable::encode(ch);
        if (pat.empty()) {
            continue;
        }
        for (size_t e = 0; e < pat.size(); ++e) {
            const float mark_ms = (pat[e] == '-') ? (3.0f * dit_ms) : dit_ms;
            push_ms(jitter(mark_ms), 0.45f);
            if (e + 1 < pat.size()) {
                push_ms(jitter(dit_ms), 0.002f);
            }
        }
        const bool next_is_space = (i + 1 < text.size() && text[i + 1] == ' ');
        if (!next_is_space && i + 1 < text.size()) {
            push_ms(jitter(char_space_mult * dit_ms), 0.002f);
        }
    }
    push_ms(word_space_mult * dit_ms * 1.5f, 0.002f);
    dec.flush();
    return out;
}

/// @brief Validates v1.1.1-Alpha CW word cohesion (machine, Farnsworth 20/12, jittery straight key),
///        nearest-signal SNAP peak detection, callsign validation, kHz band detection, ADIF NAME/QTH, and Clear semantics.
void test_v111_cohesion_snap_callsign_and_clear() {
    // 1. Machine-sent CW word cohesion at 15, 20, and 30 WPM (no single-letter fragmentation or double spaces).
    for (float wpm : {15.0f, 20.0f, 30.0f}) {
        const std::string decoded = run_synthetic_envelope_cw(
            "CQ DE W1AW CQ DE W1AW K", wpm, 3.0f, 7.0f, 0.0f);
        CHECK(decoded.find("CQ DE W1AW") != std::string::npos,
              "Machine CW at " + std::to_string(static_cast<int>(wpm)) + " WPM must keep intact words");
        CHECK(decoded.find("  ") == std::string::npos,
              "CW decoder must never emit duplicate consecutive spaces");
    }

    // 2. Farnsworth spacing (20 WPM character speed, 12 WPM effective: ~6.5x dit char gap, ~15.2x dit word gap).
    {
        const std::string decoded = run_synthetic_envelope_cw(
            "CQ DE KD8UFZ CQ DE KD8UFZ K", 20.0f, 6.5f, 15.2f, 0.0f);
        if (decoded.find("DE KD8UFZ K") == std::string::npos) {
            std::cerr << "  [DEBUG Farnsworth 20/12] decoded=\"" << decoded << "\"\n";
        }
        CHECK(decoded.find("DE KD8UFZ K") != std::string::npos,
              "Farnsworth 20/12 WPM must adapt character spacing and avoid single-letter fragmentation");
    }

    // 3. Jittery straight-key timing (+/-25% gap variance at 18 WPM).
    {
        const std::string decoded = run_synthetic_envelope_cw(
            "CQ DE W1AW CQ DE W1AW K", 18.0f, 3.2f, 7.5f, 0.25f);
        if (decoded.find("DE W1AW") == std::string::npos) {
            std::cerr << "  [DEBUG Straight-Key Jitter] decoded=\"" << decoded << "\"\n";
        }
        CHECK(decoded.find("DE W1AW") != std::string::npos,
              "Jittery straight-key timing must keep words intact without single-letter splitting");
    }

    // 4. Nearest-signal SNAP peak finder: two carriers on waterfall (weaker 640 Hz vs stronger 980 Hz).
    //    Cursor at 600 Hz must SNAP dead-on to 640 Hz (nearest), NOT jump to stronger 980 Hz!
    {
        constexpr int sr = 48000;
        kilocw::KiloCWEngine eng(sr);
        eng.set_lock_frequency(600.0f);
        eng.set_filter_bandwidth_hz(250.0f);
        CHECK(std::abs(eng.filter_bandwidth_hz() - 250.0f) < 0.1f, "Filter bandwidth setter/getter must match");

        std::vector<float> mix(24000);  // 0.5 s of dual-tone audio
        constexpr double two_pi = 6.283185307179586476925286766559;
        for (size_t i = 0; i < mix.size(); ++i) {
            const double t = static_cast<double>(i) / static_cast<double>(sr);
            // Weaker closer station at 640 Hz (0.18) + stronger distant station at 980 Hz (0.55) + mild noise
            const float s_near = 0.18f * static_cast<float>(std::sin(two_pi * 640.0 * t));
            const float s_far = 0.55f * static_cast<float>(std::sin(two_pi * 980.0 * t));
            const float noise = 0.005f * static_cast<float>(std::sin(two_pi * 317.0 * t * 13.0));
            mix[i] = s_near + s_far + noise;
        }
        eng.process_rx_audio(mix.data(), mix.size());

        float snapped_hz = 0.0f;
        const bool ok = eng.snap_to_nearest_signal(snapped_hz);
        CHECK(ok, "SNAP must detect a signal peak on the waterfall");
        CHECK(std::abs(snapped_hz - 640.0f) <= 6.0f,
              "SNAP from 600 Hz must land dead-on nearest 640 Hz signal rather than jumping to stronger 980 Hz");
        CHECK(std::abs(eng.lock_frequency() - snapped_hz) < 0.1f,
              "Engine lock frequency must update to snapped peak frequency");
    }

    // 5. ITU callsign detector (C++ and C ABI).
    CHECK(kilocw_is_valid_callsign("KD8UFZ"), "KD8UFZ is a valid callsign");
    CHECK(kilocw_is_valid_callsign("W1AW"), "W1AW is a valid callsign");
    CHECK(kilocw_is_valid_callsign("K7RAT/P"), "K7RAT/P is a valid portable callsign");
    CHECK(kilocw_is_valid_callsign("VE3/W1AW"), "VE3/W1AW is a valid portable prefix callsign");
    CHECK(kilocw_is_valid_callsign("G4ABC/QRP"), "G4ABC/QRP is a valid QRP callsign");
    CHECK(kilocw_is_valid_callsign("JA1XYZ/M"), "JA1XYZ/M is a valid mobile callsign");
    CHECK(kilocw_is_valid_callsign("2E0ABC"), "2E0ABC is a valid UK callsign");
    CHECK(kilocw_is_valid_callsign("3DA0AQ"), "3DA0AQ is a valid 3-char prefix callsign");
    CHECK(!kilocw_is_valid_callsign("CQ"), "CQ is not a callsign");
    CHECK(!kilocw_is_valid_callsign("DE"), "DE is not a callsign");
    CHECK(!kilocw_is_valid_callsign("RST"), "RST is not a callsign");
    CHECK(!kilocw_is_valid_callsign("5NN"), "5NN is not a callsign");
    CHECK(!kilocw_is_valid_callsign("599"), "599 is not a callsign");
    CHECK(!kilocw_is_valid_callsign("73"), "73 is not a callsign");
    CHECK(!kilocw_is_valid_callsign("88"), "88 is not a callsign");
    CHECK(!kilocw_is_valid_callsign("EM79"), "EM79 grid square is not a callsign");
    CHECK(!kilocw_is_valid_callsign("40M"), "40M band label is not a callsign");
    CHECK(!kilocw_is_valid_callsign("AR"), "AR prosign is not a callsign");
    CHECK(!kilocw_is_valid_callsign("SK"), "SK prosign is not a callsign");
    CHECK(!kilocw_is_valid_callsign("BK"), "BK prosign is not a callsign");

    // 6. kHz + MHz frequency band auto-detection & ADIF <NAME> / <QTH>.
    using kilocw::adif::AdifLogger;
    CHECK(AdifLogger::derive_band_from_freq_str("7040") == "40m", "7040 kHz -> 40m");
    CHECK(AdifLogger::derive_band_from_freq_str("14030") == "20m", "14030 kHz -> 20m");
    CHECK(AdifLogger::derive_band_from_freq_str("5332") == "60m", "5332 kHz -> 60m");
    CHECK(AdifLogger::derive_band_from_freq_str("144050") == "2m", "144050 kHz -> 2m");
    CHECK(AdifLogger::derive_band_from_freq_str("432050") == "70cm", "432050 kHz -> 70cm");
    CHECK(AdifLogger::derive_band_from_freq_str("9.999").empty(), "9.999 MHz is OOB");

    kilocw::QsoRecord rec{};
    rec.callsign = "W1AW";
    rec.freq_mhz = "7.030";
    rec.band = "40m";
    rec.mode = "CW";
    rec.name = "Hiram";
    rec.qth = "Newington CT";
    rec.comment = "Strong sigs";
    const std::string adif_line = AdifLogger::format_record(rec);
    CHECK(adif_line.find("<NAME:5>Hiram") != std::string::npos, "ADIF must emit <NAME>");
    CHECK(adif_line.find("<QTH:12>Newington CT") != std::string::npos, "ADIF must emit <QTH>");
    const auto parsed = AdifLogger::parse_adif_content(adif_line);
    CHECK(parsed.size() == 1 && parsed[0].name == "Hiram" && parsed[0].qth == "Newington CT",
          "ADIF parser must round-trip <NAME> and <QTH>");

    // 7. Viewport-only Clear (Left-click) vs Full Delete (Right-click).
    kilocw::KiloCWEngine eng(48000);
    eng.inject_paddle_echo_text("CQ DE KD8UFZ");
    CHECK(eng.visible_chat_snapshot().size() == 1 && eng.chat_snapshot().size() == 1,
          "Initial chat should have 1 visible and 1 stored message");
    eng.clear_visible_chat();
    CHECK(eng.visible_chat_snapshot().empty(), "Viewport-only clear must clear visible display");
    CHECK(eng.chat_snapshot().size() == 1, "Viewport-only clear must preserve underlying session history");
    CHECK(!eng.active_qso_chat_notes().empty(), "Viewport-only clear must preserve ADIF <NOTES> history");
    eng.clear_chat();
    CHECK(eng.visible_chat_snapshot().empty() && eng.chat_snapshot().empty(),
          "Full clear must permanently wipe both visible and session chat buffers");

    // 8. TX & Sim Keyer chat bubble coalescing: consecutive TX fragments/lines must stay in ONE bubble
    //    until an End-of-Turn ProSign (EE, BK, K, KN, AR, SK, or custom) or real direction change occurs.
    {
        kilocw::KiloCWEngine tx_eng(48000);
        tx_eng.set_simulated_kilocw_keyer(true);
        tx_eng.set_tx_sync_to_rx(false);
        tx_eng.set_tx_wpm(30.0f);
        tx_eng.set_tx_mode(kilocw::TxSendMode::SendOnEnter);
        tx_eng.tx_enqueue_line("CQ CQ");
        tx_eng.tx_enqueue_line("DE KD8UFZ");
        std::vector<float> buf(512);
        for (int i = 0; i < 800; ++i) {
            tx_eng.render_tx_audio(buf.data(), buf.size(), 48000);
        }
        auto msgs = tx_eng.chat_snapshot();
        CHECK(msgs.size() == 1 && msgs[0].direction == kilocw::ChatDirection::Tx &&
                  msgs[0].text.find("CQ CQ DE KD8UFZ") != std::string::npos,
              "Consecutive TX fragments without End-of-Turn ProSign must coalesce into a single TX bubble");

        // Now send BK (turn-ending ProSign) followed by a new TX turn -> must split after BK.
        tx_eng.tx_enqueue_line("BK");
        tx_eng.tx_enqueue_line("TU 73");
        for (int i = 0; i < 800; ++i) {
            tx_eng.render_tx_audio(buf.data(), buf.size(), 48000);
        }
        msgs = tx_eng.chat_snapshot();
        CHECK(msgs.size() == 2 &&
                  msgs[0].text.find("BK") != std::string::npos &&
                  msgs[1].text.find("TU 73") != std::string::npos,
              "TX bubble must split into a new bubble ONLY after a turn-ending ProSign (BK/K/KN/AR/SK/EE)");
    }
}

}  // namespace

/// @brief Entry point executing all KiloCW core unit and integration tests and returning 0 on full pass.
/// @return `0` if every `CHECK` passed; `1` if one or more assertions failed.
int main() {
    try {
        std::cout << "Running KiloCW Core C++20 Test Suite...\n";
        test_fft_peak_accuracy();
        // Sweep adaptive CW decoder across the full 5..45 WPM operating envelope and varied audio pitches.
        test_adaptive_cw_decoder_wpm(5.0f, 700.0f, 0.03f);
        test_adaptive_cw_decoder_wpm(12.0f, 650.0f, 0.035f);
        test_adaptive_cw_decoder_wpm(20.0f, 700.0f, 0.045f);
        test_adaptive_cw_decoder_wpm(30.0f, 750.0f, 0.04f);
        test_adaptive_cw_decoder_wpm(45.0f, 600.0f, 0.03f);
        test_noise_and_static_rejection();
        test_off_frequency_rejection();
        test_tx_fifo_and_sidetone_loopback();
        test_send_as_you_type();
        test_adif_314_persistence_and_export();
        test_c_abi_test_signal_pipeline();
        test_200hz_low_pitch_and_chat_adif_notes_and_registry();
        test_speaker_monitor_passthrough_and_tx_automute();
        test_self_healing_dsp_and_adif_backup_and_filters();
        test_error_reporter_urls();
        test_v017_turn_bubbles_and_station_profile();
        test_keyer_hub_paddle_echo_and_config();
        test_v111_cohesion_snap_callsign_and_clear();
    } catch (const std::exception& e) {
        std::cerr << "[FAIL] Uncaught exception: " << e.what() << "\n";
        return 1;
    } catch (...) {
        std::cerr << "[FAIL] Uncaught unknown exception\n";
        return 1;
    }

    if (g_failures == 0) {
        std::cout << "[PASS] All KiloCW core tests passed!\n";
        return 0;
    }
    std::cerr << "[FAIL] " << g_failures << " assertion(s) failed.\n";
    return 1;
}
