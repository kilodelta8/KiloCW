// SPDX-License-Identifier: GPL-3.0-or-later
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
std::atomic<bool> g_running{true};

void handle_sigint(int) {
    g_running.store(false);
}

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

int main(int argc, char** argv) {
    bool test_signal = false;
    bool sim_keyer = false;
    bool list_only = false;
    float lock_hz = kilocw::kDefaultSidetoneHz;
    std::string backend = "pulse";
    std::string audio_dev = "default";
    std::string serial_path;
    std::string keyer_profile = "kilocw_native";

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

    std::unique_ptr<kilocw::hal::AudioHAL> audio;
    if (backend == "alsa") {
        audio = std::make_unique<kilocw::linux_hal::AlsaAudioHAL>();
    } else {
        audio = std::make_unique<kilocw::linux_hal::PulseAudioHAL>();
    }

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

    std::signal(SIGINT, handle_sigint);
    std::signal(SIGTERM, handle_sigint);

    kilocw::KiloCWEngine engine(kilocw::kDefaultSampleRate);
    engine.set_lock_frequency(lock_hz);
    engine.set_sidetone_frequency(lock_hz);

    // Default ADIF 3.1.4 logbook path: ~/Documents/KiloCW/kilocw_log.adi
    if (const char* home = std::getenv("HOME")) {
        const auto log_path = std::filesystem::path(home) / "Documents" / "KiloCW" / "kilocw_log.adi";
        engine.set_log_path(log_path.string());
    }

    if (sim_keyer) {
        engine.set_simulated_kilocw_keyer(true);
        std::cout << "[KiloCW] Simulated KiloCW Keyer enabled (Text TX unlocked)\n";
    } else if (!serial_path.empty()) {
        if (engine.connect_keyer_with_profile(serial_path, keyer_profile)) {
            std::cout << "[KiloCW] Hardware keyer verified: " << engine.keyer_status().profile_name
                      << " on " << serial_path << "\n";
        } else {
            std::cerr << "[KiloCW] Keyer handshake failed (" << engine.serial_keyer_error()
                      << ") — Manual Key Mode active\n";
        }
    }

    if (test_signal) {
        engine.configure_test_signal(lock_hz, 20.0f, "CQ CQ DE KD8UFZ KD8UFZ K   ");
    }
    engine.set_test_signal_enabled(test_signal);

    const bool out_ok = audio->start_output(kilocw::kDefaultSampleRate,
                                            [&](float* buf, size_t n, int sr) {
                                                engine.render_tx_audio(buf, n, sr);
                                            });
    bool in_ok = false;
    if (!test_signal) {
        in_ok = audio->start_input(audio_dev, kilocw::kDefaultSampleRate,
                                   [&](const float* buf, size_t n, int sr) {
                                       engine.set_sample_rate(sr);
                                       engine.process_rx_audio(buf, n);
                                   });
    }

    std::cout << "KiloCW Linux Ready | Lock: " << lock_hz << " Hz"
              << " | Mode: " << (test_signal ? "Test Signal" : (in_ok ? "Live Audio" : "Offline"))
              << " | Log: " << engine.log_path() << "\n"
              << "Press Ctrl+C to quit. (GTK4 / SDL2 UI mounts cleanly on top of this engine & HAL.)\n\n";

    std::vector<float> fallback_buf(960, 0.0f);
    int watchdog_ticks = 0;
    while (g_running.load()) {
        if (!out_ok && test_signal) {
            engine.render_tx_audio(fallback_buf.data(), fallback_buf.size(), kilocw::kDefaultSampleRate);
        }
        const std::string rx = engine.drain_rx_text();
        if (!rx.empty()) {
            std::cout << rx << std::flush;
        }
        if (++watchdog_ticks >= 25) {  // every ~500 ms
            watchdog_ticks = 0;
            if (in_ok && !test_signal && engine.check_audio_stall_ms(500)) {
                audio->stop_input();
                in_ok = audio->start_input(audio_dev, kilocw::kDefaultSampleRate,
                                           [&](const float* buf, size_t n, int sr) {
                                               engine.set_sample_rate(sr);
                                               engine.process_rx_audio(buf, n);
                                           });
                engine.record_audio_watchdog_recovery();
            }
            if (!serial_path.empty()) {
                (void)engine.check_serial_keyer_health();
            }
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }

    audio->stop_input();
    audio->stop_output();
    engine.close_serial_keyer();
    std::cout << "\n[KiloCW] Shutdown complete.\n";
    return 0;
}
