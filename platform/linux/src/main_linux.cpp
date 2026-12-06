//---------------------------------------------
// @file: platform/linux/src/main_linux.cpp
// @author: John Durham (KD8UFZ)
// @date: 2026-12-06
// @description: Native Linux CLI host entrypoint wiring libkilocw_core to PulseAudio/ALSA audio and POSIX USB serial keyers.
// @license: SPDX-License-Identifier: GPL-3.0-or-later
//---------------------------------------------
// Copyright (c) 2026 John Durham (KD8UFZ)

#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include "kilocw/engine.hpp"
#include "kilocw_linux/audio_alsa.hpp"
#include "kilocw_linux/audio_pulse.hpp"
#include "kilocw_linux/serial_linux.hpp"

namespace {

/// Process-wide termination flag cleared by POSIX SIGINT/SIGTERM signal handlers.
std::atomic<bool> g_running{true};

/// @brief Async-signal-safe POSIX signal handler for SIGINT and SIGTERM.
/// @param signum Unused POSIX signal number.
void handle_sigint(int) {
    g_running.store(false);
}

/// @brief Prints CLI usage instructions and available command-line flags to stdout.
/// @param argv0 Executable invocation path (`argv[0]`).
void print_usage(const char* argv0) {
    std::cout << "KiloCW v" << kilocw::kVersionString << " Linux Native Host (libkilocw_core C++20)\n"
              << "Usage: " << argv0 << " [options]\n"
              << "  --test-signal        Enable built-in CW test generator (matches --freq)\n"
              << "  --sim-keyer          Simulate proprietary KiloCW Hardware Keyer (unlocks Text TX)\n"
              << "  --freq <Hz>          Lock audio pitch (200-1200 Hz, default 700)\n"
              << "  --backend <pulse|alsa> Audio backend (default pulse/PipeWire, fallback alsa)\n"
              << "  --device <name>      Audio input device ID\n"
              << "  --serial <path>      External USB keyer (/dev/ttyUSB0 or /dev/ttyACM0)\n"
              << "  --keyer-profile <id> Keyer registry profile (kilocw_native, k1el_winkeyer_ftdi, digirig_dtr_rts, generic_dtr_rts)\n"
              << "  --list-devices       List detected audio and serial devices\n"
              << "  --help               Show this help\n";
}

}  // namespace

/// @brief Linux native host entry point for KiloCW.
///
/// Parses CLI arguments, instantiates the selected Linux AudioHAL (PulseAudio/PipeWire or ALSA),
/// configures the `KiloCWEngine` DSP/ADIF/Keyer subsystems, attaches audio capture/playback
/// streams, and runs the main 50 Hz event loop with decoded CW text draining and a 500 ms
/// audio-stall & serial-keyer health watchdog until SIGINT/SIGTERM is received.
///
/// @param argc Command-line argument count.
/// @param argv Command-line argument vector.
/// @return Process exit code (0 on clean shutdown or `--help` / `--list-devices`).
int main(int argc, char** argv) {
    // Default runtime configuration parameters
    bool test_signal = false;
    bool sim_keyer = false;
    bool list_only = false;
    float lock_hz = kilocw::kDefaultSidetoneHz;
    std::string backend = "pulse";
    std::string audio_dev = "default";
    std::string serial_path;
    std::string keyer_profile = "kilocw_native";

    // Parse CLI flags sequentially; value-bearing flags guard against missing operands
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--test-signal") {
            test_signal = true;
        } else if (arg == "--sim-keyer") {
            sim_keyer = true;
        } else if (arg == "--list-devices") {
            list_only = true;
        } else if (arg == "--freq" && i + 1 < argc) {
            lock_hz = std::stof(argv[++i]);
        } else if (arg == "--backend" && i + 1 < argc) {
            backend = argv[++i];
        } else if (arg == "--device" && i + 1 < argc) {
            audio_dev = argv[++i];
        } else if (arg == "--serial" && i + 1 < argc) {
            serial_path = argv[++i];
        } else if (arg == "--keyer-profile" && i + 1 < argc) {
            keyer_profile = argv[++i];
        } else if (arg == "--help" || arg == "-h") {
            print_usage(argv[0]);
            return 0;
        }
    }

    // Instantiate the requested Linux audio HAL backend (defaulting to PulseAudio/PipeWire)
    std::unique_ptr<kilocw::hal::AudioHAL> audio;
    if (backend == "alsa") {
        audio = std::make_unique<kilocw::linux_hal::AlsaAudioHAL>();
    } else {
        audio = std::make_unique<kilocw::linux_hal::PulseAudioHAL>();
    }

    // Short-circuit device discovery mode: print audio endpoints + USB serial ports and exit
    if (list_only) {
        std::cout << "Audio Input Devices (" << backend << "):\n";
        for (const auto& d : audio->list_input_devices()) {
            std::cout << "  - " << d.id << " (" << d.name << ")\n";
        }
        std::cout << "USB Serial Ports (/dev/ttyUSB*, /dev/ttyACM*):\n";
        for (const auto& p : kilocw::linux_hal::list_serial_ports()) {
            std::cout << "  - " << p.path << "\n";
        }
        return 0;
    }

    // Install POSIX termination handlers so Ctrl+C / systemd stop flushes streams cleanly
    std::signal(SIGINT, handle_sigint);
    std::signal(SIGTERM, handle_sigint);

    // Initialize the core C++20 CW engine and synchronize RX lock pitch with TX sidetone pitch
    kilocw::KiloCWEngine engine(kilocw::kDefaultSampleRate);
    engine.set_lock_frequency(lock_hz);
    engine.set_sidetone_frequency(lock_hz);

    // Default ADIF 3.1.4 logbook path: ~/Documents/KiloCW/kilocw_log.adi
    if (const char* home = std::getenv("HOME")) {
        const auto log_path = std::filesystem::path(home) / "Documents" / "KiloCW" / "kilocw_log.adi";
        engine.set_log_path(log_path.string());
    }

    // Configure hardware keyer transport: either simulated KiloCW hardware or a real USB serial port
    if (sim_keyer) {
        engine.set_simulated_kilocw_keyer(true);
        std::cout << "[KiloCW] Simulated KiloCW Keyer enabled (Text TX unlocked)\n";
    } else if (!serial_path.empty()) {
        if (engine.connect_keyer_with_profile(serial_path, keyer_profile)) {
            std::cout << "[KiloCW] Hardware keyer verified: " << engine.keyer_status().profile_name
                      << " on " << serial_path << "\n";
        } else {
            // Handshake failure degrades gracefully to receive + manual key mode
            engine.report_error("SerialKeyer",
                                "Keyer handshake failed on " + serial_path,
                                "Profile: " + keyer_profile + "\nError: " + engine.serial_keyer_error(),
                                "Linux");
            std::cerr << "[KiloCW] Keyer handshake failed (" << engine.serial_keyer_error()
                      << ") — Manual Key Mode active\n"
                      << engine.latest_error_plain_text()
                      << "Pre-filled GitHub Issue URL:\n  " << engine.latest_error_github_url() << "\n";
        }
    }

    // Optionally enable the built-in 20 WPM CQ test signal generator for offline decoder verification
    if (test_signal) {
        engine.configure_test_signal(lock_hz, 20.0f, "CQ CQ DE KD8UFZ KD8UFZ K   ");
    }
    engine.set_test_signal_enabled(test_signal);

    // Start audio output stream for TX sidetone / test-signal monitoring
    const bool out_ok = audio->start_output(kilocw::kDefaultSampleRate,
                                            [&](float* buf, size_t n, int sr) {
                                                engine.render_tx_audio(buf, n, sr);
                                            });
    // Start live audio capture only when not running in internal test-signal mode
    bool in_ok = false;
    if (!test_signal) {
        in_ok = audio->start_input(audio_dev, kilocw::kDefaultSampleRate,
                                   [&](const float* buf, size_t n, int sr) {
                                       engine.set_sample_rate(sr);
                                       engine.process_rx_audio(buf, n);
                                   });
        if (!in_ok) {
            engine.report_error("LinuxAudio",
                                "Failed to start audio input device: " + audio_dev,
                                "Backend: " + backend,
                                "Linux");
            std::cerr << "\n" << engine.latest_error_plain_text()
                      << "Pre-filled GitHub Issue URL:\n  " << engine.latest_error_github_url() << "\n\n";
        }
    }

    // Report active operating parameters before entering the live polling loop
    std::cout << "KiloCW Linux Ready | Lock: " << lock_hz << " Hz"
              << " | Mode: " << (test_signal ? "Test Signal" : (in_ok ? "Live Audio" : "Offline"))
              << " | Log: " << engine.log_path() << "\n"
              << "Press Ctrl+C to quit. (GTK4 / SDL2 UI mounts cleanly on top of this engine & HAL.)\n\n";

    // Fallback 20 ms audio buffer (960 frames @ 48 kHz) used to pump the test signal
    // when running on headless machines without an active audio output device
    std::vector<float> fallback_buf(960, 0.0f);
    int watchdog_ticks = 0;

    // Main 50 Hz host loop (20 ms cadence)
    while (g_running.load()) {
        // Headless fallback: manually drive TX/test-signal synthesis when no output stream opened
        if (!out_ok && test_signal) {
            engine.render_tx_audio(fallback_buf.data(), fallback_buf.size(), kilocw::kDefaultSampleRate);
        }

        // Drain newly decoded Morse characters from the DSP pipeline and stream them to stdout
        const std::string rx = engine.drain_rx_text();
        if (!rx.empty()) {
            std::cout << rx << std::flush;
        }

        // Periodic 500 ms watchdog (25 ticks * 20 ms): recover stalled audio capture and probe serial keyer
        if (++watchdog_ticks >= 25) {  // every ~500 ms
            watchdog_ticks = 0;
            if (in_ok && !test_signal && engine.check_audio_stall_ms(500)) {
                // Capture callbacks stopped arriving for >= 500 ms; restart the audio input stream
                audio->stop_input();
                in_ok = audio->start_input(audio_dev, kilocw::kDefaultSampleRate,
                                           [&](const float* buf, size_t n, int sr) {
                                               engine.set_sample_rate(sr);
                                               engine.process_rx_audio(buf, n);
                                           });
                engine.record_audio_watchdog_recovery();
            }
            if (!serial_path.empty()) {
                // Verify USB serial keyer link liveness (handles hot-unplug / ping timeout)
                (void)engine.check_serial_keyer_health();
            }
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }

    // Graceful shutdown: halt audio threads and release hardware keyer serial handle
    audio->stop_input();
    audio->stop_output();
    engine.close_serial_keyer();
    std::cout << "\n[KiloCW] Shutdown complete.\n";
    return 0;
}
