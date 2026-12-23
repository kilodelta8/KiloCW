//---------------------------------------------
// @file: platform/linux/src/main_linux.cpp
// @author: John Durham (KD8UFZ)
// @date: 2026-12-23
// @description: Native Linux GTK4 + Cairo 3-pane desktop GUI (with Monitor Output dropdown and clean monitor teardown) and secret Shift/Alt (--cli) terminal host for KiloCW v1.1.1-Alpha.
// @andMore: Normal launcher click opens GTK4 GUI; Shift/Alt click or --cli opens terminal CLI mode.
// @license: SPDX-License-Identifier: GPL-3.0-or-later
//---------------------------------------------
// Copyright (c) 2026 John Durham (KD8UFZ)

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cmath>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <memory>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#if !defined(_WIN32)
#include <unistd.h>
#endif

#include "kilocw/engine.hpp"
#include "kilocw_linux/audio_alsa.hpp"
#include "kilocw_linux/audio_pulse.hpp"
#include "kilocw_linux/serial_linux.hpp"

#if defined(KILOCW_HAS_X11)
#include <X11/Xlib.h>
#include <X11/keysym.h>
// X11 headers define global macros (None, Success, Status, Bool) that collide with C++ enum identifiers.
#ifdef None
#undef None
#endif
#ifdef Success
#undef Success
#endif
#ifdef Status
#undef Status
#endif
#ifdef Bool
#undef Bool
#endif
#endif

#if defined(KILOCW_HAS_GTK4)
#include <gtk/gtk.h>
#endif

namespace {

/// Cleared by SIGINT/SIGTERM handlers in CLI mode.
std::atomic<bool> g_running{true};

/// @brief Async-signal-safe POSIX signal handler for SIGINT and SIGTERM.
void handle_sigint(int) {
    g_running.store(false);
}

/// @brief Converts CW cut-number 'N'/'n' to '9' and strips non-numeric characters.
[[maybe_unused]] std::string sanitize_cut_number(const std::string& raw, bool allow_decimal, size_t max_len = 16) {
    std::string out;
    bool saw_dot = false;
    for (char c : raw) {
        if (c == 'N' || c == 'n') {
            out.push_back('9');
        } else if (c >= '0' && c <= '9') {
            out.push_back(c);
        } else if (allow_decimal && c == '.' && !saw_dot) {
            saw_dot = true;
            out.push_back('.');
        }
        if (out.size() >= max_len) {
            break;
        }
    }
    return out;
}

/// @brief Prints CLI usage and flags to stdout.
void print_usage(const char* argv0) {
    std::cout << "KiloCW v" << kilocw::kVersionString << " Linux Native Host (GTK4 Desktop GUI + CLI Mode)\n"
              << "Usage: " << argv0 << " [options]\n"
              << "  --cli / --tui        Launch lightweight terminal CLI mode (or hold Shift/Alt clicking app icon)\n"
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

/// @brief Runtime startup options shared by GTK4 GUI and CLI terminal modes.
struct LaunchOptions {
    bool force_cli = false;
    bool test_signal = false;
    bool sim_keyer = false;
    bool list_only = false;
    float lock_hz = kilocw::kDefaultSidetoneHz;
    std::string backend = "pulse";
    std::string audio_dev = "default";
    std::string serial_path;
    std::string keyer_profile = "kilocw_native";
};

/// @brief Checks whether Shift, Alt, or Super is held at startup.
/// @details Probes X11 (XQueryKeymap) and GDK4 keyboard state so holding Shift/Alt on the launcher opens CLI mode.
bool is_secret_cli_modifier_held() {
#if defined(KILOCW_HAS_X11)
    if (Display* dpy = XOpenDisplay(nullptr)) {
        char keys[32] = {};
        XQueryKeymap(dpy, keys);
        auto is_down = [&](KeySym sym) -> bool {
            const KeyCode kc = XKeysymToKeycode(dpy, sym);
            if (kc == 0) {
                return false;
            }
            return (keys[kc / 8] & (1 << (kc % 8))) != 0;
        };
        const bool held = is_down(XK_Shift_L) || is_down(XK_Shift_R) ||
                          is_down(XK_Alt_L) || is_down(XK_Alt_R) ||
                          is_down(XK_Super_L) || is_down(XK_Super_R);
        XCloseDisplay(dpy);
        if (held) {
            return true;
        }
    }
#endif
#if defined(KILOCW_HAS_GTK4)
    if (gtk_init_check()) {
        if (GdkDisplay* disp = gdk_display_get_default()) {
            if (GdkSeat* seat = gdk_display_get_default_seat(disp)) {
                if (GdkDevice* kbd = gdk_seat_get_keyboard(seat)) {
                    const GdkModifierType mods = gdk_device_get_modifier_state(kbd);
                    if ((mods & (GDK_SHIFT_MASK | GDK_ALT_MASK | GDK_SUPER_MASK)) != 0) {
                        return true;
                    }
                }
            }
        }
    }
#endif
    return false;
}

/// @brief Spawns a terminal emulator running `self_exe --cli` when launched with Shift/Alt held.
bool spawn_terminal_cli(const std::string& self_exe) {
#if !defined(_WIN32)
    const char* terms[][4] = {
        {"x-terminal-emulator", "-e", self_exe.c_str(), "--cli"},
        {"gnome-terminal", "--", self_exe.c_str(), "--cli"},
        {"konsole", "-e", self_exe.c_str(), "--cli"},
        {"xfce4-terminal", "-e", self_exe.c_str(), "--cli"},
        {"xterm", "-e", self_exe.c_str(), "--cli"},
    };
    for (const auto& cmd : terms) {
        const pid_t pid = ::fork();
        if (pid == 0) {
            ::execlp(cmd[0], cmd[0], cmd[1], cmd[2], cmd[3], static_cast<char*>(nullptr));
            ::_exit(127);
        }
        if (pid > 0) {
            return true;
        }
    }
#else
    (void)self_exe;
#endif
    return false;
}

/// @brief Configurable Linux ProSign entry persisted in `~/.config/kilocw/settings.ini`.
struct LinuxProSign {
    std::string code;
    std::string meaning;
    std::string formatted;
    bool end_of_turn = false;
    bool enabled = true;
};

/// @brief Persistent Linux settings container for StationProfile and custom CW ProSigns.
struct LinuxUserSettings {
    kilocw::StationProfile station;
    std::vector<LinuxProSign> prosigns{
        {"BT", "Break / New Paragraph", "=...=", false, true},
        {"EE", "Signing Off / End of Contact", "EE", true, true},
        {"AR", "End of Message", "+", true, true},
        {"SK", "End of Work", "SK", true, true},
        {"KN", "Go Ahead Specific Station", "KN", true, true},
        {"K", "Invitation to Transmit (Over)", "K", true, true},
        {"BK", "Break-In", "BK", false, true},
        {"CQ", "General Call", "CQ", false, true},
    };

    static std::filesystem::path config_path() {
        const char* home = std::getenv("HOME");
        const std::filesystem::path base = (home && home[0] != '\0') ? std::filesystem::path(home) : std::filesystem::current_path();
        return base / ".config" / "kilocw" / "settings.ini";
    }

    void load() {
        std::ifstream ifs(config_path());
        if (!ifs.is_open()) {
            return;
        }
        std::vector<LinuxProSign> loaded_ps;
        std::string line;
        while (std::getline(ifs, line)) {
            const size_t eq = line.find('=');
            if (eq == std::string::npos) continue;
            const std::string k = line.substr(0, eq);
            const std::string v = line.substr(eq + 1);
            if (k == "station_callsign") station.station_callsign = v;
            else if (k == "operator_name") station.operator_name = v;
            else if (k == "my_gridsquare") station.my_gridsquare = v;
            else if (k == "my_qth") station.my_qth = v;
            else if (k == "my_rig") station.my_rig = v;
            else if (k == "my_antenna") station.my_antenna = v;
            else if (k == "tx_pwr") station.tx_pwr = v;
            else if (k == "my_cq_zone") station.my_cq_zone = v;
            else if (k == "my_itu_zone") station.my_itu_zone = v;
            else if (k == "timezone_mode") station.timezone_mode = v;
            else if (k == "prosign") {
                // Format: CODE|MEANING|FMT|EOT(0/1)|ENABLED(0/1)
                std::vector<std::string> parts;
                std::stringstream ss(v);
                std::string tok;
                while (std::getline(ss, tok, '|')) parts.push_back(tok);
                if (parts.size() >= 5 && !parts[0].empty()) {
                    loaded_ps.push_back({parts[0], parts[1], parts[2], parts[3] == "1", parts[4] == "1"});
                }
            }
        }
        if (!loaded_ps.empty()) {
            prosigns = std::move(loaded_ps);
        }
    }

    void save() const {
        std::error_code ec;
        const auto path = config_path();
        std::filesystem::create_directories(path.parent_path(), ec);
        std::ofstream ofs(path, std::ios::out | std::ios::trunc);
        if (!ofs.is_open()) return;
        ofs << "station_callsign=" << station.station_callsign << "\n"
            << "operator_name=" << station.operator_name << "\n"
            << "my_gridsquare=" << station.my_gridsquare << "\n"
            << "my_qth=" << station.my_qth << "\n"
            << "my_rig=" << station.my_rig << "\n"
            << "my_antenna=" << station.my_antenna << "\n"
            << "tx_pwr=" << station.tx_pwr << "\n"
            << "my_cq_zone=" << station.my_cq_zone << "\n"
            << "my_itu_zone=" << station.my_itu_zone << "\n"
            << "timezone_mode=" << station.timezone_mode << "\n";
        for (const auto& ps : prosigns) {
            ofs << "prosign=" << ps.code << "|" << ps.meaning << "|" << ps.formatted << "|"
                << (ps.end_of_turn ? "1" : "0") << "|" << (ps.enabled ? "1" : "0") << "\n";
        }
    }

    void apply_to(kilocw::KiloCWEngine& engine) const {
        engine.set_station_profile(station);
        std::vector<std::string> eot;
        for (const auto& ps : prosigns) {
            if (ps.enabled && ps.end_of_turn && !ps.code.empty()) {
                eot.push_back(ps.code);
            }
        }
        engine.set_end_of_turn_prosigns(eot);
    }
};

/// @brief Runs the Linux terminal CLI decoder and keyer host loop.
int run_cli_mode(const LaunchOptions& opt) {
    std::unique_ptr<kilocw::hal::AudioHAL> audio;
    if (opt.backend == "alsa") {
        audio = std::make_unique<kilocw::linux_hal::AlsaAudioHAL>();
    } else {
        audio = std::make_unique<kilocw::linux_hal::PulseAudioHAL>();
    }

    if (opt.list_only) {
        std::cout << "Audio Input Devices (" << opt.backend << "):\n";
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
    engine.set_lock_frequency(opt.lock_hz);
    engine.set_sidetone_frequency(opt.lock_hz);

    LinuxUserSettings settings;
    settings.load();
    settings.apply_to(engine);

    if (const char* home = std::getenv("HOME")) {
        const auto log_path = std::filesystem::path(home) / "Documents" / "KiloCW" / "kilocw_log.adi";
        engine.set_log_path(log_path.string());
    }

    if (opt.sim_keyer) {
        engine.set_simulated_kilocw_keyer(true);
        std::cout << "[KiloCW] Simulated KiloCW Keyer enabled (Text TX unlocked)\n";
    } else if (!opt.serial_path.empty()) {
        if (engine.connect_keyer_with_profile(opt.serial_path, opt.keyer_profile)) {
            std::cout << "[KiloCW] Hardware keyer verified: " << engine.keyer_status().profile_name
                      << " on " << opt.serial_path << "\n";
        } else {
            engine.report_error("SerialKeyer",
                                "Keyer handshake failed on " + opt.serial_path,
                                "Profile: " + opt.keyer_profile + "\nError: " + engine.serial_keyer_error(),
                                "Linux");
            std::cerr << "[KiloCW] Keyer handshake failed (" << engine.serial_keyer_error()
                      << ") — Manual Key Mode active\n"
                      << engine.latest_error_plain_text()
                      << "Pre-filled GitHub Issue URL:\n  " << engine.latest_error_github_url() << "\n";
        }
    }

    if (opt.test_signal) {
        engine.configure_test_signal(opt.lock_hz, 20.0f, "CQ CQ DE KD8UFZ KD8UFZ K   ");
    }
    engine.set_test_signal_enabled(opt.test_signal);

    const bool out_ok = audio->start_output(kilocw::kDefaultSampleRate,
                                            [&](float* buf, size_t n, int sr) {
                                                engine.render_tx_audio(buf, n, sr);
                                            });
    bool in_ok = false;
    if (!opt.test_signal) {
        in_ok = audio->start_input(opt.audio_dev, kilocw::kDefaultSampleRate,
                                   [&](const float* buf, size_t n, int sr) {
                                       engine.set_sample_rate(sr);
                                       engine.process_rx_audio(buf, n);
                                   });
        if (!in_ok) {
            engine.report_error("LinuxAudio",
                                "Failed to start audio input device: " + opt.audio_dev,
                                "Backend: " + opt.backend,
                                "Linux");
            std::cerr << "\n" << engine.latest_error_plain_text()
                      << "Pre-filled GitHub Issue URL:\n  " << engine.latest_error_github_url() << "\n\n";
        }
    }

    std::cout << "KiloCW v" << kilocw::kVersionString << " Linux CLI Mode | Lock: " << opt.lock_hz << " Hz"
              << " | Mode: " << (opt.test_signal ? "Test Signal" : (in_ok ? "Live Audio" : "Offline"))
              << " | Log: " << engine.log_path() << "\n"
              << "Press Ctrl+C to quit.\n\n";

    std::vector<float> fallback_buf(960, 0.0f);
    int watchdog_ticks = 0;

    while (g_running.load()) {
        if (!out_ok && opt.test_signal) {
            engine.render_tx_audio(fallback_buf.data(), fallback_buf.size(), kilocw::kDefaultSampleRate);
        }
        const std::string rx = engine.drain_rx_text();
        if (!rx.empty()) {
            std::cout << rx << std::flush;
        }
        if (++watchdog_ticks >= 25) {
            watchdog_ticks = 0;
            if (in_ok && !opt.test_signal && engine.check_audio_stall_ms(500)) {
                audio->stop_input();
                in_ok = audio->start_input(opt.audio_dev, kilocw::kDefaultSampleRate,
                                           [&](const float* buf, size_t n, int sr) {
                                               engine.set_sample_rate(sr);
                                               engine.process_rx_audio(buf, n);
                                           });
                engine.record_audio_watchdog_recovery();
            }
            if (!opt.serial_path.empty()) {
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

#if defined(KILOCW_HAS_GTK4)

/// @brief GTK4 + Cairo 3-pane desktop GUI state.
struct GtkAppState {
    LaunchOptions opt;
    kilocw::KiloCWEngine engine{kilocw::kDefaultSampleRate};
    std::unique_ptr<kilocw::hal::AudioHAL> audio;
    LinuxUserSettings settings;
    std::vector<kilocw::hal::AudioDeviceInfo> audio_devices;
    std::vector<kilocw::hal::AudioDeviceInfo> output_devices;
    std::vector<kilocw::linux_hal::LinuxSerialPort> serial_ports;

    // Cairo RGB24 waterfall backing buffer (256 x 180).
    static constexpr int kWfW = static_cast<int>(kilocw::kWaterfallBins);
    static constexpr int kWfH = 180;
    std::vector<uint32_t> wf_pixels;
    float lock_hz = kilocw::kDefaultSidetoneHz;
    float preset_hz = kilocw::kDefaultSidetoneHz;
    bool monitor_on = false;
    bool sait_on = false;
    bool qsl_visible = true;
    size_t last_chat_hash = 0;

    GtkWidget* window = nullptr;
    GtkWidget* combo_audio = nullptr;
    GtkWidget* btn_audio = nullptr;
    GtkWidget* btn_mon = nullptr;
    GtkWidget* combo_out_audio = nullptr;
    GtkWidget* scale_mon = nullptr;
    GtkWidget* btn_test = nullptr;
    GtkWidget* combo_pitch = nullptr;
    GtkWidget* btn_snap = nullptr;
    GtkWidget* combo_serial = nullptr;
    GtkWidget* btn_keyer = nullptr;
    GtkWidget* btn_sim = nullptr;
    GtkWidget* btn_qsl_toggle = nullptr;

    GtkWidget* wf_area = nullptr;
    GtkWidget* level_area = nullptr;
    GtkWidget* chat_box = nullptr;
    GtkWidget* chat_scroll = nullptr;

    // Bottom TX bar (insensitive until a keyer is connected).
    GtkWidget* tx_bar = nullptr;
    GtkWidget* chk_sait = nullptr;
    GtkWidget* entry_tx = nullptr;
    GtkWidget* btn_tx_send = nullptr;
    GtkWidget* btn_tx_abort = nullptr;

    // Collapsible QSL / ADIF logger pane.
    GtkWidget* qsl_pane = nullptr;
    GtkWidget* entry_freq = nullptr;
    GtkWidget* lbl_band = nullptr;
    GtkWidget* entry_contest = nullptr;
    GtkWidget* entry_call = nullptr;
    GtkWidget* entry_rst_rcvd = nullptr;
    GtkWidget* entry_rst_sent = nullptr;
    GtkWidget* entry_notes = nullptr;
    GtkWidget* qso_list = nullptr;
    GtkWidget* lbl_status = nullptr;

    int rst_rcvd_idx = 0;
    int rst_sent_idx = 0;
    bool mutating_rst = false;
    guint poll_timer_id = 0;

    GtkAppState() : wf_pixels(static_cast<size_t>(kWfW * kWfH), 0xFF0A0F18u) {}

    static uint32_t colormap(float norm) {
        const float v = std::clamp(norm, 0.0f, 1.0f);
        float r = 0.0f, g = 0.0f, b = 0.0f;
        if (v < 0.25f) {
            const float t = v / 0.25f;
            r = 0.03f + 0.02f * t; g = 0.05f + 0.14f * t; b = 0.10f + 0.26f * t;
        } else if (v < 0.55f) {
            const float t = (v - 0.25f) / 0.30f;
            r = 0.05f + 0.12f * t; g = 0.19f + 0.56f * t; b = 0.36f + 0.52f * t;
        } else if (v < 0.82f) {
            const float t = (v - 0.55f) / 0.27f;
            r = 0.17f + 0.81f * t; g = 0.75f + 0.10f * t; b = 0.88f - 0.74f * t;
        } else {
            const float t = (v - 0.82f) / 0.18f;
            r = 0.98f + 0.02f * t; g = 0.85f + 0.15f * t; b = 0.14f + 0.86f * t;
        }
        const auto R = static_cast<uint32_t>(std::clamp(r * 255.0f, 0.0f, 255.0f));
        const auto G = static_cast<uint32_t>(std::clamp(g * 255.0f, 0.0f, 255.0f));
        const auto B = static_cast<uint32_t>(std::clamp(b * 255.0f, 0.0f, 255.0f));
        return (0xFFu << 24) | (R << 16) | (G << 8) | B;
    }

    void update_tx_bar_sensitivity() {
        const bool unlocked = engine.is_text_tx_unlocked();
        gtk_widget_set_sensitive(chk_sait, unlocked);
        gtk_widget_set_sensitive(entry_tx, unlocked);
        gtk_widget_set_sensitive(btn_tx_send, unlocked);
        gtk_widget_set_sensitive(btn_tx_abort, unlocked || engine.tx_is_transmitting());
        gtk_entry_set_placeholder_text(
            GTK_ENTRY(entry_tx),
            unlocked ? (sait_on ? "SAIT LIVE — type CW to transmit immediately…"
                                : "Type CW text and press Enter to transmit / stack FIFO…")
                     : "Connect USB Keyer to Enable Text TX");
        if (unlocked) {
            gtk_widget_remove_css_class(tx_bar, "tx-disabled");
        } else {
            gtk_widget_add_css_class(tx_bar, "tx-disabled");
        }
    }

    void sync_output_stream() {
        const bool need_out = monitor_on || engine.is_test_signal_enabled() || engine.tx_is_transmitting();
        if (need_out) {
            if (!audio->is_output_running()) {
                (void)audio->start_output(kilocw::kDefaultSampleRate, [this](float* buf, size_t n, int sr) {
                    engine.render_tx_audio(buf, n, sr);
                });
            }
        } else if (audio->is_output_running()) {
            audio->stop_output();
        }
    }

    void set_lock_hz(float hz) {
        lock_hz = std::clamp(hz, kilocw::kWaterfallMinHz, kilocw::kWaterfallMaxHz);
        engine.set_lock_frequency(lock_hz);
        engine.set_sidetone_frequency(lock_hz);
        if (wf_area) gtk_widget_queue_draw(wf_area);
    }

    void rebuild_chat_bubbles() {
        const auto msgs = engine.visible_chat_snapshot();
        size_t h = msgs.size();
        if (!msgs.empty()) {
            h ^= (msgs.back().id * 1315423911ULL) ^ (msgs.back().text.size() * 2654435761ULL);
        }
        if (h == last_chat_hash) return;
        last_chat_hash = h;

        GtkWidget* child = gtk_widget_get_first_child(chat_box);
        while (child) {
            GtkWidget* next = gtk_widget_get_next_sibling(child);
            gtk_box_remove(GTK_BOX(chat_box), child);
            child = next;
        }

        for (const auto& m : msgs) {
            const bool is_tx = (m.direction == kilocw::ChatDirection::Tx);
            GtkWidget* card = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
            gtk_widget_add_css_class(card, is_tx ? "bubble-tx" : "bubble-rx");
            gtk_widget_set_margin_bottom(card, 5);

            const std::string tag = "[" + m.utc_time + (is_tx ? " TX]" : " RX]");
            GtkWidget* badge = gtk_label_new(tag.c_str());
            gtk_widget_add_css_class(badge, is_tx ? "badge-tx" : "badge-rx");
            gtk_widget_set_valign(badge, GTK_ALIGN_START);
            gtk_box_append(GTK_BOX(card), badge);

            GtkWidget* body = gtk_label_new(m.text.c_str());
            gtk_label_set_wrap(GTK_LABEL(body), TRUE);
            gtk_label_set_wrap_mode(GTK_LABEL(body), PANGO_WRAP_WORD_CHAR);
            gtk_label_set_xalign(GTK_LABEL(body), 0.0f);
            gtk_label_set_selectable(GTK_LABEL(body), TRUE);
            gtk_widget_set_hexpand(body, TRUE);
            gtk_widget_add_css_class(body, is_tx ? "text-tx" : "text-rx");
            gtk_box_append(GTK_BOX(card), body);

            gtk_box_append(GTK_BOX(chat_box), card);
        }

        GtkAdjustment* adj = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(chat_scroll));
        if (adj) {
            gtk_adjustment_set_value(adj, gtk_adjustment_get_upper(adj));
        }
    }

    void refresh_qso_list() {
        GtkWidget* child = gtk_widget_get_first_child(qso_list);
        while (child) {
            GtkWidget* next = gtk_widget_get_next_sibling(child);
            gtk_box_remove(GTK_BOX(qso_list), child);
            child = next;
        }
        const auto qsos = engine.recent_qsos();
        std::map<std::string, std::vector<kilocw::QsoRecord>, std::greater<>> groups;
        for (const auto& q : qsos) {
            const std::string key = q.qso_date + " | " + (q.contest_id.empty() ? "GENERAL" : q.contest_id);
            groups[key].push_back(q);
        }
        for (const auto& [hdr, recs] : groups) {
            std::string htext = hdr + " (" + std::to_string(recs.size()) + ")";
            GtkWidget* hl = gtk_label_new(htext.c_str());
            gtk_label_set_xalign(GTK_LABEL(hl), 0.0f);
            gtk_widget_add_css_class(hl, "qso-group-hdr");
            gtk_box_append(GTK_BOX(qso_list), hl);
            for (const auto& q : recs) {
                std::string row = "  " + q.time_on.substr(0, 4) + "Z  " + q.callsign + "  " + q.band + "  " + q.rst_rcvd + "/" + q.rst_sent;
                GtkWidget* rl = gtk_label_new(row.c_str());
                gtk_label_set_xalign(GTK_LABEL(rl), 0.0f);
                gtk_widget_add_css_class(rl, "qso-row");
                gtk_box_append(GTK_BOX(qso_list), rl);
            }
        }
    }
};

/// @brief Cairo draw callback for the 200-1200 Hz waterfall, lock reticle, and HUD.
void on_draw_waterfall(GtkDrawingArea*, cairo_t* cr, int w, int h, gpointer user_data) {
    auto* st = static_cast<GtkAppState*>(user_data);
    if (!st || w <= 0 || h <= 0) return;

    cairo_surface_t* surf = cairo_image_surface_create_for_data(
        reinterpret_cast<unsigned char*>(st->wf_pixels.data()),
        CAIRO_FORMAT_RGB24, GtkAppState::kWfW, GtkAppState::kWfH, GtkAppState::kWfW * 4);
    cairo_save(cr);
    cairo_scale(cr, static_cast<double>(w) / GtkAppState::kWfW, static_cast<double>(h) / GtkAppState::kWfH);
    cairo_set_source_surface(cr, surf, 0, 0);
    cairo_paint(cr);
    cairo_restore(cr);
    cairo_surface_destroy(surf);

    // Passband bracket synced to filter_bandwidth_hz + lock frequency reticle.
    const double span = kilocw::kWaterfallMaxHz - kilocw::kWaterfallMinHz;
    const double lx = ((st->lock_hz - kilocw::kWaterfallMinHz) / span) * w;
    const double bw_half_px = (st->engine.filter_bandwidth_hz() * 0.5 / span) * w;
    cairo_set_source_rgba(cr, 0.16, 0.85, 0.94, 0.14);
    cairo_rectangle(cr, lx - bw_half_px, 0, bw_half_px * 2.0, h);
    cairo_fill(cr);
    cairo_set_source_rgba(cr, 0.20, 0.82, 0.92, 0.55);
    cairo_set_line_width(cr, 1.0);
    cairo_move_to(cr, lx - bw_half_px, 0);
    cairo_line_to(cr, lx - bw_half_px, h);
    cairo_move_to(cr, lx + bw_half_px, 0);
    cairo_line_to(cr, lx + bw_half_px, h);
    cairo_stroke(cr);
    cairo_set_source_rgba(cr, 1.0, 0.72, 0.14, 0.92);
    cairo_set_line_width(cr, 2.0);
    cairo_move_to(cr, lx, 0);
    cairo_line_to(cr, lx, h);
    cairo_stroke(cr);

    const auto tel = st->engine.telemetry();
    cairo_select_font_face(cr, "monospace", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD);
    cairo_set_font_size(cr, 11.0);
    cairo_set_source_rgba(cr, 0.65, 0.78, 0.88, 0.85);
    for (int hz = 200; hz <= 1200; hz += 200) {
        const double tx = ((hz - 200.0) / span) * w;
        char lbl[16];
        std::snprintf(lbl, sizeof(lbl), "%d", hz);
        cairo_move_to(cr, tx + 3.0, h - 5.0);
        cairo_show_text(cr, lbl);
    }

    char hud[128];
    std::snprintf(hud, sizeof(hud), "LOCK %.0f Hz  |  %.0f WPM  |  SNR %+.1f dB  |  %s",
                  st->lock_hz, tel.estimated_wpm, tel.snr_db, tel.key_down ? "MARK" : "SPACE");
    cairo_set_source_rgba(cr, tel.key_down ? 1.0 : 0.25, tel.key_down ? 0.75 : 0.90, tel.key_down ? 0.15 : 0.96, 1.0);
    cairo_move_to(cr, 10.0, 16.0);
    cairo_show_text(cr, hud);
}

/// @brief Cairo draw callback for the vertical incoming audio level strip.
void on_draw_level_strip(GtkDrawingArea*, cairo_t* cr, int w, int h, gpointer user_data) {
    auto* st = static_cast<GtkAppState*>(user_data);
    if (!st || w <= 0 || h <= 0) return;

    cairo_set_source_rgb(cr, 0.04, 0.055, 0.085);
    cairo_rectangle(cr, 0, 0, w, h);
    cairo_fill(cr);

    const auto m = st->engine.audio_metrics();
    const double rms_n = std::clamp((m.rms_db + 60.0) / 60.0, 0.0, 1.0);
    const double peak_n = std::clamp((m.peak_db + 60.0) / 60.0, 0.0, 1.0);

    const double clip_h = 18.0;
    const double track_h = std::max(10.0, h - clip_h - 6.0);
    const double fill_h = track_h * rms_n;

    // Top CLIP LED
    cairo_set_source_rgb(cr, m.clipping ? 0.95 : 0.16, m.clipping ? 0.18 : 0.18, m.clipping ? 0.20 : 0.22);
    cairo_rectangle(cr, 2, 2, w - 4, clip_h - 2);
    cairo_fill(cr);

    // Vertical green->yellow->orange RMS fill
    cairo_pattern_t* pat = cairo_pattern_create_linear(0, h - 2, 0, clip_h + 4);
    cairo_pattern_add_color_stop_rgb(pat, 0.0, 0.15, 0.85, 0.42);
    cairo_pattern_add_color_stop_rgb(pat, 0.65, 0.96, 0.82, 0.18);
    cairo_pattern_add_color_stop_rgb(pat, 1.0, 0.98, 0.35, 0.15);
    cairo_set_source(cr, pat);
    cairo_rectangle(cr, 4, h - 2 - fill_h, w - 8, fill_h);
    cairo_fill(cr);
    cairo_pattern_destroy(pat);

    // Peak hold tick
    if (m.peak_db > -58.0f) {
        const double py = h - 2 - (track_h * peak_n);
        cairo_set_source_rgb(cr, m.peak_db > -3.0f ? 1.0 : 1.0, m.peak_db > -3.0f ? 0.2 : 1.0, m.peak_db > -3.0f ? 0.2 : 1.0);
        cairo_rectangle(cr, 3, py - 1.5, w - 6, 3.0);
        cairo_fill(cr);
    }
}

/// @brief Smart RST key handler: maps N/n -> 9, advances digit selection, and auto-tabs.
gboolean on_smart_rst_key(GtkEventControllerKey*, guint keyval, guint, GdkModifierType, gpointer user_data) {
    auto* pair = static_cast<std::pair<GtkAppState*, bool>*>(user_data);
    GtkAppState* st = pair->first;
    const bool is_rcvd = pair->second;
    GtkWidget* entry = is_rcvd ? st->entry_rst_rcvd : st->entry_rst_sent;
    GtkWidget* next_widget = is_rcvd ? st->entry_rst_sent : st->entry_notes;
    int& idx = is_rcvd ? st->rst_rcvd_idx : st->rst_sent_idx;

    if (keyval == GDK_KEY_Return || keyval == GDK_KEY_KP_Enter || keyval == GDK_KEY_Tab) {
        gtk_widget_grab_focus(next_widget);
        if (is_rcvd) {
            st->rst_sent_idx = 0;
            gtk_editable_select_region(GTK_EDITABLE(next_widget), 0, 1);
        }
        return TRUE;
    }

    char digit = '\0';
    if (keyval == GDK_KEY_n || keyval == GDK_KEY_N) {
        digit = '9';
    } else if (keyval >= GDK_KEY_1 && keyval <= GDK_KEY_9) {
        digit = static_cast<char>('1' + (keyval - GDK_KEY_1));
    } else if (keyval >= GDK_KEY_KP_1 && keyval <= GDK_KEY_KP_9) {
        digit = static_cast<char>('1' + (keyval - GDK_KEY_KP_1));
    } else {
        return FALSE;
    }

    std::string cur = gtk_editable_get_text(GTK_EDITABLE(entry));
    if (cur.size() < 3) cur = "599";
    idx = std::clamp(idx, 0, 2);
    cur[static_cast<size_t>(idx)] = digit;
    gtk_editable_set_text(GTK_EDITABLE(entry), cur.c_str());

    if (idx < 2) {
        ++idx;
        gtk_editable_select_region(GTK_EDITABLE(entry), idx, idx + 1);
    } else {
        idx = 0;
        gtk_widget_grab_focus(next_widget);
        if (is_rcvd) {
            st->rst_sent_idx = 0;
            gtk_editable_select_region(GTK_EDITABLE(next_widget), 0, 1);
        }
    }
    return TRUE;
}

/// @brief Opens the modal GTK4 Settings dialog (Station, ProSigns, Keyer Hub).
void open_gtk_settings_dialog(GtkAppState* st) {
    GtkWidget* dlg = gtk_window_new();
    gtk_window_set_title(GTK_WINDOW(dlg), "KiloCW Settings — Operator Info & ProSigns");
    gtk_window_set_transient_for(GTK_WINDOW(dlg), GTK_WINDOW(st->window));
    gtk_window_set_modal(GTK_WINDOW(dlg), TRUE);
    gtk_window_set_default_size(GTK_WINDOW(dlg), 540, 440);

    GtkWidget* root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    gtk_widget_set_margin_top(root, 10);
    gtk_widget_set_margin_bottom(root, 10);
    gtk_widget_set_margin_start(root, 12);
    gtk_widget_set_margin_end(root, 12);
    gtk_window_set_child(GTK_WINDOW(dlg), root);

    GtkWidget* nb = gtk_notebook_new();
    gtk_widget_set_vexpand(nb, TRUE);
    gtk_box_append(GTK_BOX(root), nb);

    // Tab 1: Operator / Station Profile
    GtkWidget* grid = gtk_grid_new();
    gtk_grid_set_row_spacing(GTK_GRID(grid), 6);
    gtk_grid_set_column_spacing(GTK_GRID(grid), 10);
    gtk_widget_set_margin_top(grid, 10);
    gtk_widget_set_margin_start(grid, 10);
    gtk_widget_set_margin_end(grid, 10);

    auto add_row = [&](int r, const char* lbl, const std::string& val) -> GtkWidget* {
        GtkWidget* l = gtk_label_new(lbl);
        gtk_label_set_xalign(GTK_LABEL(l), 0.0f);
        GtkWidget* e = gtk_entry_new();
        gtk_editable_set_text(GTK_EDITABLE(e), val.c_str());
        gtk_widget_set_hexpand(e, TRUE);
        gtk_grid_attach(GTK_GRID(grid), l, 0, r, 1, 1);
        gtk_grid_attach(GTK_GRID(grid), e, 1, r, 1, 1);
        return e;
    };

    GtkWidget* e_call = add_row(0, "Call Sign:", st->settings.station.station_callsign);
    GtkWidget* e_name = add_row(1, "Operator Name:", st->settings.station.operator_name);
    GtkWidget* e_grid = add_row(2, "Grid Square:", st->settings.station.my_gridsquare);
    GtkWidget* e_qth  = add_row(3, "QTH (City, State):", st->settings.station.my_qth);
    GtkWidget* e_rig  = add_row(4, "Rig:", st->settings.station.my_rig);
    GtkWidget* e_ant  = add_row(5, "Antenna:", st->settings.station.my_antenna);
    GtkWidget* e_pwr  = add_row(6, "Power (W, N->9):", st->settings.station.tx_pwr);
    GtkWidget* e_cq   = add_row(7, "CQ Zone (N->9):", st->settings.station.my_cq_zone);
    GtkWidget* e_itu  = add_row(8, "ITU Zone (N->9):", st->settings.station.my_itu_zone);
    gtk_notebook_append_page(GTK_NOTEBOOK(nb), grid, gtk_label_new("Station & Operator"));

    // Tab 2: ProSigns Manager (comma-separated End-of-Turn tokens + standard summary)
    GtkWidget* ps_box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    gtk_widget_set_margin_top(ps_box, 10);
    gtk_widget_set_margin_start(ps_box, 10);
    gtk_widget_set_margin_end(ps_box, 10);
    gtk_box_append(GTK_BOX(ps_box), gtk_label_new("End-of-Turn CW ProSigns (comma-separated, closes multi-line RX bubbles):"));
    std::string eot_csv;
    for (const auto& ps : st->settings.prosigns) {
        if (ps.enabled && ps.end_of_turn) {
            if (!eot_csv.empty()) eot_csv += ",";
            eot_csv += ps.code;
        }
    }
    GtkWidget* e_eot = gtk_entry_new();
    gtk_editable_set_text(GTK_EDITABLE(e_eot), eot_csv.c_str());
    gtk_box_append(GTK_BOX(ps_box), e_eot);
    gtk_box_append(GTK_BOX(ps_box), gtk_label_new("Standard ProSigns: BT (=...= Break), EE (Sign Off), AR (+ End Msg), SK (End Work), KN (Specific Stn), K (Over), BK (Break-In), CQ"));
    gtk_notebook_append_page(GTK_NOTEBOOK(nb), ps_box, gtk_label_new("ProSigns"));

    // Tab 3: KiloCW Keyer Hub Hardware (ESP32-S3 Composite USB & NVS)
    GtkWidget* hub_box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    gtk_widget_set_margin_top(hub_box, 10);
    gtk_widget_set_margin_start(hub_box, 10);
    gtk_widget_set_margin_end(hub_box, 10);
    gtk_box_append(GTK_BOX(hub_box), gtk_label_new("Configure connected ESP32-S3 KiloCW Keyer Hub (saved to onboard NVS flash):"));

    static const char* kHubPresets[] = {
        "Mode 1 — KiloCW Native Serial + Audio Hub",
        "Mode 2 — VBand / HRD Bot (Left & Right Ctrl)",
        "Mode 2 — VBand Brackets ( [ / ] )",
        "Mode 2 — Vail Adapter (Raw Dual Paddle Ctrl)",
        "Mode 2 — Vail (Onboard Iambic -> Left Ctrl)",
        "Mode 2 — Single-Key Spacebar (MorseChat / Mobile)",
        "Mode 2 — Single-Key Period '.' (Web / Mobile)",
        "Mode 3 — K3NG / Winkeyer2 Emulation (CWCom / N1MM)",
        nullptr
    };
    GtkWidget* dd_hub_preset = gtk_drop_down_new_from_strings(kHubPresets);
    gtk_box_append(GTK_BOX(hub_box), dd_hub_preset);

    static const char* kPaddleModes[] = {"Straight Key", "Iambic Mode A", "Iambic Mode B", "Ultimatic", nullptr};
    GtkWidget* dd_pad_mode = gtk_drop_down_new_from_strings(kPaddleModes);
    gtk_drop_down_set_selected(GTK_DROP_DOWN(dd_pad_mode), 2);
    gtk_box_append(GTK_BOX(hub_box), dd_pad_mode);

    GtkWidget* chk_swap = gtk_check_button_new_with_label("Reverse Paddle Polarity (Swap Dit / Dah)");
    gtk_box_append(GTK_BOX(hub_box), chk_swap);
    GtkWidget* chk_buzz = gtk_check_button_new_with_label("Enable Local Hardware Piezo Sidetone Buzzer (GPIO9)");
    gtk_box_append(GTK_BOX(hub_box), chk_buzz);

    GtkWidget* lbl_hub_status = gtk_label_new("Press Apply to push settings over USB CDC to ESP32-S3 NVS.");
    gtk_label_set_xalign(GTK_LABEL(lbl_hub_status), 0.0f);
    GtkWidget* btn_apply_hub = gtk_button_new_with_label("Apply to ESP32-S3 Keyer");
    gtk_box_append(GTK_BOX(hub_box), btn_apply_hub);
    gtk_box_append(GTK_BOX(hub_box), lbl_hub_status);
    gtk_notebook_append_page(GTK_NOTEBOOK(nb), hub_box, gtk_label_new("Keyer Hub"));

    struct HubCtx {
        GtkAppState* st;
        GtkWidget *dd_preset, *dd_pad, *chk_swap, *chk_buzz, *lbl_status;
    };
    auto* hctx = new HubCtx{st, dd_hub_preset, dd_pad_mode, chk_swap, chk_buzz, lbl_hub_status};
    auto on_apply_hub = +[](GtkButton*, gpointer data) {
        auto* hc = static_cast<HubCtx*>(data);
        static const char* kModes[] = {"KILOCW", "HID", "HID", "HID", "HID", "HID", "HID", "WINKEY"};
        static const char* kHids[]  = {"VBAND_CTRL", "VBAND_CTRL", "VBAND_BRACKET", "VAIL_RAW", "VAIL_IAMBIC", "SINGLE_SPACE", "SINGLE_PERIOD", "VBAND_CTRL"};
        static const char* kPads[]  = {"STRAIGHT", "IAMBIC_A", "IAMBIC_B", "ULTIMATIC"};
        const guint pi = std::min<guint>(gtk_drop_down_get_selected(GTK_DROP_DOWN(hc->dd_preset)), 7);
        const guint mi = std::min<guint>(gtk_drop_down_get_selected(GTK_DROP_DOWN(hc->dd_pad)), 3);
        const bool swap = gtk_check_button_get_active(GTK_CHECK_BUTTON(hc->chk_swap));
        const bool buzz = gtk_check_button_get_active(GTK_CHECK_BUTTON(hc->chk_buzz));
        const bool ok = hc->st->engine.configure_keyer_hub(kModes[pi], kHids[pi], kPads[mi], swap, buzz);
        gtk_label_set_text(GTK_LABEL(hc->lbl_status),
                           ok ? "Pushed settings to ESP32-S3 Keyer Hub NVS!"
                              : "No KiloCW Keyer Hub connected — connect USB keyer first.");
    };
    auto on_destroy_hub_ctx = +[](gpointer p, GClosure*) { delete static_cast<HubCtx*>(p); };
    g_signal_connect_data(btn_apply_hub, "clicked", G_CALLBACK(on_apply_hub), hctx, on_destroy_hub_ctx, G_CONNECT_DEFAULT);

    GtkWidget* btn_save = gtk_button_new_with_label("Save Settings");
    gtk_box_append(GTK_BOX(root), btn_save);

    struct SaveCtx {
        GtkAppState* st;
        GtkWidget *dlg, *e_call, *e_name, *e_grid, *e_qth, *e_rig, *e_ant, *e_pwr, *e_cq, *e_itu, *e_eot;
    };
    auto* ctx = new SaveCtx{st, dlg, e_call, e_name, e_grid, e_qth, e_rig, e_ant, e_pwr, e_cq, e_itu, e_eot};
    auto on_save_settings = +[](GtkButton*, gpointer data) {
        auto* c = static_cast<SaveCtx*>(data);
        auto& sp = c->st->settings.station;
        sp.station_callsign = gtk_editable_get_text(GTK_EDITABLE(c->e_call));
        sp.operator_name = gtk_editable_get_text(GTK_EDITABLE(c->e_name));
        sp.my_gridsquare = gtk_editable_get_text(GTK_EDITABLE(c->e_grid));
        sp.my_qth = gtk_editable_get_text(GTK_EDITABLE(c->e_qth));
        sp.my_rig = gtk_editable_get_text(GTK_EDITABLE(c->e_rig));
        sp.my_antenna = gtk_editable_get_text(GTK_EDITABLE(c->e_ant));
        sp.tx_pwr = sanitize_cut_number(gtk_editable_get_text(GTK_EDITABLE(c->e_pwr)), true, 6);
        sp.my_cq_zone = sanitize_cut_number(gtk_editable_get_text(GTK_EDITABLE(c->e_cq)), false, 2);
        sp.my_itu_zone = sanitize_cut_number(gtk_editable_get_text(GTK_EDITABLE(c->e_itu)), false, 2);

        std::vector<std::string> eot_list;
        std::stringstream ss(gtk_editable_get_text(GTK_EDITABLE(c->e_eot)));
        std::string tok;
        while (std::getline(ss, tok, ',')) {
            std::string clean;
            for (char ch : tok) {
                if (!std::isspace(static_cast<unsigned char>(ch))) {
                    clean.push_back(static_cast<char>(std::toupper(static_cast<unsigned char>(ch))));
                }
            }
            if (!clean.empty()) eot_list.push_back(clean);
        }
        if (!eot_list.empty()) {
            c->st->settings.prosigns.clear();
            for (const auto& code : eot_list) {
                c->st->settings.prosigns.push_back({code, "End-of-Turn ProSign", code, true, true});
            }
        }
        c->st->settings.save();
        c->st->settings.apply_to(c->st->engine);
        gtk_window_destroy(GTK_WINDOW(c->dlg));
        delete c;
    };
    g_signal_connect(btn_save, "clicked", G_CALLBACK(on_save_settings), ctx);

    gtk_window_present(GTK_WINDOW(dlg));
}

/// @brief 60 Hz poll callback updating the waterfall, level strip, and chat view.
gboolean on_gtk_poll_timer(gpointer user_data) {
    auto* st = static_cast<GtkAppState*>(user_data);
    const auto rows = st->engine.drain_waterfall_rows();
    if (!rows.empty()) {
        const int shift = std::min<int>(static_cast<int>(rows.size()), GtkAppState::kWfH);
        if (shift < GtkAppState::kWfH) {
            std::memmove(st->wf_pixels.data() + static_cast<size_t>(shift * GtkAppState::kWfW),
                         st->wf_pixels.data(),
                         static_cast<size_t>((GtkAppState::kWfH - shift) * GtkAppState::kWfW) * sizeof(uint32_t));
        }
        for (int r = 0; r < shift; ++r) {
            const auto& src = rows[rows.size() - 1 - static_cast<size_t>(r)];
            uint32_t* dst = st->wf_pixels.data() + static_cast<size_t>(r * GtkAppState::kWfW);
            for (int x = 0; x < GtkAppState::kWfW; ++x) {
                dst[x] = GtkAppState::colormap((src[static_cast<size_t>(x)] + 75.0f) / 65.0f);
            }
        }
        gtk_widget_queue_draw(st->wf_area);
    }
    (void)st->engine.poll_keyer_paddle_echo();
    gtk_widget_queue_draw(st->level_area);
    st->rebuild_chat_bubbles();
    st->update_tx_bar_sensitivity();
    return G_SOURCE_CONTINUE;
}

/// @brief Builds and runs the GTK4 desktop GUI.
int run_gtk4_gui(const LaunchOptions& opt, int argc, char** argv) {
    auto state = std::make_unique<GtkAppState>();
    state->opt = opt;
    state->lock_hz = opt.lock_hz;
    state->preset_hz = opt.lock_hz;
    state->audio = (opt.backend == "alsa")
        ? std::unique_ptr<kilocw::hal::AudioHAL>(std::make_unique<kilocw::linux_hal::AlsaAudioHAL>())
        : std::unique_ptr<kilocw::hal::AudioHAL>(std::make_unique<kilocw::linux_hal::PulseAudioHAL>());

    state->settings.load();
    state->settings.apply_to(state->engine);
    state->engine.set_lock_frequency(opt.lock_hz);
    state->engine.set_sidetone_frequency(opt.lock_hz);
    if (const char* home = std::getenv("HOME")) {
        const auto log_path = std::filesystem::path(home) / "Documents" / "KiloCW" / "kilocw_log.adi";
        state->engine.set_log_path(log_path.string());
    }
    if (opt.sim_keyer) state->engine.set_simulated_kilocw_keyer(true);

    GtkApplication* app = gtk_application_new("org.kilocw.KiloCW", G_APPLICATION_DEFAULT_FLAGS);
    auto on_app_activate = +[](GtkApplication* gapp, gpointer user_data) {
        auto* st = static_cast<GtkAppState*>(user_data);

        GtkCssProvider* css = gtk_css_provider_new();
        gtk_css_provider_load_from_string(css,
            "window { background-color: #0b0f17; color: #e2ecf8; }"
            ".topbar { background-color: #111723; padding: 6px; border-bottom: 1px solid #223047; }"
            ".snap-btn { background: #ffb824; color: #000000; font-weight: bold; min-width: 48px; min-height: 28px; padding: 0; }"
            ".bubble-rx { background-color: #0d2326; border: 1px solid #1e595e; border-radius: 6px; padding: 6px 8px; }"
            ".bubble-tx { background-color: #291e0c; border: 1px solid #6b4e18; border-radius: 6px; padding: 6px 8px; }"
            ".badge-rx { background-color: #2ee0b8; color: #051c17; font-family: monospace; font-weight: bold; border-radius: 4px; padding: 2px 6px; }"
            ".badge-tx { background-color: #ffb824; color: #000000; font-family: monospace; font-weight: bold; border-radius: 4px; padding: 2px 6px; }"
            ".text-rx { color: #ccf5ee; font-family: monospace; font-size: 14px; }"
            ".text-tx { color: #ffe6a8; font-family: monospace; font-size: 14px; }"
            ".tx-bar { background-color: #131823; border-top: 1px solid #354259; padding: 7px 10px; }"
            ".tx-disabled { opacity: 0.55; }"
            ".qsl-pane { background-color: #0e131e; border-left: 1px solid #223047; padding: 8px; }"
            ".qso-group-hdr { color: #38d2f5; font-family: monospace; font-weight: bold; margin-top: 6px; }"
            ".qso-row { color: #cfdce8; font-family: monospace; font-size: 12px; }");
        gtk_style_context_add_provider_for_display(gdk_display_get_default(), GTK_STYLE_PROVIDER(css), GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);

        st->window = gtk_application_window_new(gapp);
        gtk_window_set_title(GTK_WINDOW(st->window), "KiloCW v1.1.1-Alpha — Native CW Decoder, Keyer & ADIF 3.1.4 Logger");
        gtk_window_set_default_size(GTK_WINDOW(st->window), 1280, 740);

        GtkWidget* root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
        gtk_window_set_child(GTK_WINDOW(st->window), root);

        // Top control bar (level meter sits beside the waterfall, not here).
        GtkWidget* top = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
        gtk_widget_add_css_class(top, "topbar");
        gtk_box_append(GTK_BOX(root), top);

        GtkWidget* brand = gtk_label_new("KiloCW");
        gtk_box_append(GTK_BOX(top), brand);

        st->audio_devices = st->audio->list_input_devices();
        std::vector<const char*> dev_labels;
        for (const auto& d : st->audio_devices) dev_labels.push_back(d.name.c_str());
        if (dev_labels.empty()) dev_labels.push_back("default");
        dev_labels.push_back(nullptr);
        st->combo_audio = gtk_drop_down_new_from_strings(dev_labels.data());
        gtk_box_append(GTK_BOX(top), st->combo_audio);

        st->btn_audio = gtk_button_new_with_label("Stop");
        gtk_box_append(GTK_BOX(top), st->btn_audio);

        st->btn_mon = gtk_button_new_with_label("Mon OFF");
        gtk_box_append(GTK_BOX(top), st->btn_mon);

        st->output_devices = st->audio->list_output_devices();
        std::vector<const char*> out_labels;
        for (const auto& d : st->output_devices) out_labels.push_back(d.name.c_str());
        if (out_labels.empty()) out_labels.push_back("Default Speakers");
        out_labels.push_back(nullptr);
        st->combo_out_audio = gtk_drop_down_new_from_strings(out_labels.data());
        gtk_widget_set_tooltip_text(st->combo_out_audio, "Monitor Output Device (defaults to built-in speakers)");
        gtk_box_append(GTK_BOX(top), st->combo_out_audio);

        st->scale_mon = gtk_scale_new_with_range(GTK_ORIENTATION_HORIZONTAL, 0.0, 1.0, 0.05);
        gtk_range_set_value(GTK_RANGE(st->scale_mon), 0.65);
        gtk_widget_set_size_request(st->scale_mon, 68, -1);
        gtk_box_append(GTK_BOX(top), st->scale_mon);

        st->btn_test = gtk_button_new_with_label("Test 700Hz");
        gtk_box_append(GTK_BOX(top), st->btn_test);

        static const char* kPitchLabels[] = {"200 Hz", "300 Hz", "400 Hz", "500 Hz", "600 Hz", "650 Hz", "700 Hz", "750 Hz", nullptr};
        st->combo_pitch = gtk_drop_down_new_from_strings(kPitchLabels);
        gtk_drop_down_set_selected(GTK_DROP_DOWN(st->combo_pitch), 0);
        gtk_widget_set_tooltip_text(st->combo_pitch, "CW filter & waterfall passband cursor width (200-750 Hz)");
        gtk_box_append(GTK_BOX(top), st->combo_pitch);

        // Keep SNAP fixed at 48x28 so toolbar height changes do not stretch it.
        st->btn_snap = gtk_button_new_with_label("SNAP");
        gtk_widget_add_css_class(st->btn_snap, "snap-btn");
        gtk_widget_set_size_request(st->btn_snap, 48, 28);
        gtk_widget_set_hexpand(st->btn_snap, FALSE);
        gtk_widget_set_vexpand(st->btn_snap, FALSE);
        gtk_widget_set_valign(st->btn_snap, GTK_ALIGN_CENTER);
        gtk_box_append(GTK_BOX(top), st->btn_snap);

        GtkWidget* spacer = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
        gtk_widget_set_hexpand(spacer, TRUE);
        gtk_box_append(GTK_BOX(top), spacer);

        st->serial_ports = kilocw::linux_hal::list_serial_ports();
        std::vector<const char*> sp_labels;
        for (const auto& p : st->serial_ports) sp_labels.push_back(p.path.c_str());
        if (sp_labels.empty()) sp_labels.push_back("No /dev/ttyUSB*");
        sp_labels.push_back(nullptr);
        st->combo_serial = gtk_drop_down_new_from_strings(sp_labels.data());
        gtk_box_append(GTK_BOX(top), st->combo_serial);

        st->btn_keyer = gtk_button_new_with_label("Connect Keyer");
        gtk_box_append(GTK_BOX(top), st->btn_keyer);

        st->btn_sim = gtk_button_new_with_label("Sim Keyer");
        gtk_box_append(GTK_BOX(top), st->btn_sim);

        st->btn_qsl_toggle = gtk_button_new_with_label("Hide QSL");
        gtk_box_append(GTK_BOX(top), st->btn_qsl_toggle);

        GtkWidget* btn_settings = gtk_button_new_with_label("Settings");
        gtk_box_append(GTK_BOX(top), btn_settings);

        // Main split: waterfall/chat/TX on left, collapsible QSL pane on right.
        GtkWidget* main_h = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
        gtk_widget_set_vexpand(main_h, TRUE);
        gtk_box_append(GTK_BOX(root), main_h);

        GtkWidget* left_v = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
        gtk_widget_set_hexpand(left_v, TRUE);
        gtk_box_append(GTK_BOX(main_h), left_v);

        GtkWidget* wf_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
        gtk_widget_set_size_request(wf_row, -1, 196);
        gtk_box_append(GTK_BOX(left_v), wf_row);

        st->wf_area = gtk_drawing_area_new();
        gtk_widget_set_hexpand(st->wf_area, TRUE);
        gtk_widget_set_vexpand(st->wf_area, TRUE);
        gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(st->wf_area), on_draw_waterfall, st, nullptr);
        gtk_box_append(GTK_BOX(wf_row), st->wf_area);

        st->level_area = gtk_drawing_area_new();
        gtk_widget_set_size_request(st->level_area, 26, -1);
        gtk_widget_set_vexpand(st->level_area, TRUE);
        gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(st->level_area), on_draw_level_strip, st, nullptr);
        gtk_box_append(GTK_BOX(wf_row), st->level_area);

        GtkGesture* click = gtk_gesture_click_new();
        auto on_wf_click = +[](GtkGestureClick*, int, double x, double, gpointer data) {
            auto* s = static_cast<GtkAppState*>(data);
            const int w = gtk_widget_get_width(s->wf_area);
            if (w > 0) {
                const float hz = kilocw::kWaterfallMinHz +
                                 static_cast<float>(x / w) * (kilocw::kWaterfallMaxHz - kilocw::kWaterfallMinHz);
                s->set_lock_hz(hz);
            }
        };
        g_signal_connect(click, "pressed", G_CALLBACK(on_wf_click), st);
        gtk_widget_add_controller(st->wf_area, GTK_EVENT_CONTROLLER(click));

        GtkEventController* scroll = gtk_event_controller_scroll_new(GTK_EVENT_CONTROLLER_SCROLL_VERTICAL);
        auto on_wf_scroll = +[](GtkEventControllerScroll*, double, double dy, gpointer data) -> gboolean {
            auto* s = static_cast<GtkAppState*>(data);
            s->set_lock_hz(s->lock_hz + (dy < 0 ? 5.0f : -5.0f));
            return TRUE;
        };
        g_signal_connect(scroll, "scroll", G_CALLBACK(on_wf_scroll), st);
        gtk_widget_add_controller(st->wf_area, scroll);

        st->chat_scroll = gtk_scrolled_window_new();
        gtk_widget_set_vexpand(st->chat_scroll, TRUE);
        gtk_widget_set_hexpand(st->chat_scroll, TRUE);
        st->chat_box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
        gtk_widget_set_margin_top(st->chat_box, 8);
        gtk_widget_set_margin_bottom(st->chat_box, 8);
        gtk_widget_set_margin_start(st->chat_box, 10);
        gtk_widget_set_margin_end(st->chat_box, 10);
        gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(st->chat_scroll), st->chat_box);
        gtk_box_append(GTK_BOX(left_v), st->chat_scroll);

        // Bottom TX bar stays visible but insensitive without a connected keyer.
        st->tx_bar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
        gtk_widget_add_css_class(st->tx_bar, "tx-bar");
        gtk_box_append(GTK_BOX(left_v), st->tx_bar);

        st->chk_sait = gtk_check_button_new_with_label("SAIT");
        gtk_box_append(GTK_BOX(st->tx_bar), st->chk_sait);

        st->entry_tx = gtk_entry_new();
        gtk_widget_set_hexpand(st->entry_tx, TRUE);
        gtk_box_append(GTK_BOX(st->tx_bar), st->entry_tx);

        st->btn_tx_send = gtk_button_new_with_label("Send");
        gtk_box_append(GTK_BOX(st->tx_bar), st->btn_tx_send);

        st->btn_tx_abort = gtk_button_new_with_label("ABORT");
        gtk_box_append(GTK_BOX(st->tx_bar), st->btn_tx_abort);
        st->update_tx_bar_sensitivity();

        // Collapsible QSL / ADIF logger pane.
        st->qsl_pane = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
        gtk_widget_add_css_class(st->qsl_pane, "qsl-pane");
        gtk_widget_set_size_request(st->qsl_pane, 295, -1);
        gtk_box_append(GTK_BOX(main_h), st->qsl_pane);

        gtk_box_append(GTK_BOX(st->qsl_pane), gtk_label_new("QSL / ADIF 3.1.4 LOGGER"));
        GtkWidget* freq_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
        st->entry_freq = gtk_entry_new();
        gtk_editable_set_text(GTK_EDITABLE(st->entry_freq), "7.030");
        gtk_widget_set_hexpand(st->entry_freq, TRUE);
        st->lbl_band = gtk_label_new("40m CW");
        gtk_box_append(GTK_BOX(freq_row), st->entry_freq);
        gtk_box_append(GTK_BOX(freq_row), st->lbl_band);
        gtk_box_append(GTK_BOX(st->qsl_pane), freq_row);

        st->entry_contest = gtk_entry_new();
        gtk_entry_set_placeholder_text(GTK_ENTRY(st->entry_contest), "CONTEST ID (POTA / CWT)");
        gtk_box_append(GTK_BOX(st->qsl_pane), st->entry_contest);

        st->entry_call = gtk_entry_new();
        gtk_entry_set_placeholder_text(GTK_ENTRY(st->entry_call), "CALLSIGN");
        gtk_box_append(GTK_BOX(st->qsl_pane), st->entry_call);

        GtkWidget* rst_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
        st->entry_rst_rcvd = gtk_entry_new();
        gtk_editable_set_text(GTK_EDITABLE(st->entry_rst_rcvd), "599");
        gtk_widget_set_hexpand(st->entry_rst_rcvd, TRUE);
        st->entry_rst_sent = gtk_entry_new();
        gtk_editable_set_text(GTK_EDITABLE(st->entry_rst_sent), "599");
        gtk_widget_set_hexpand(st->entry_rst_sent, TRUE);
        gtk_box_append(GTK_BOX(rst_row), st->entry_rst_rcvd);
        gtk_box_append(GTK_BOX(rst_row), st->entry_rst_sent);
        gtk_box_append(GTK_BOX(st->qsl_pane), rst_row);

        auto* rcvd_pair = new std::pair<GtkAppState*, bool>(st, true);
        auto* sent_pair = new std::pair<GtkAppState*, bool>(st, false);
        GtkEventController* k_rcvd = gtk_event_controller_key_new();
        g_signal_connect(k_rcvd, "key-pressed", G_CALLBACK(on_smart_rst_key), rcvd_pair);
        gtk_widget_add_controller(st->entry_rst_rcvd, k_rcvd);
        GtkEventController* k_sent = gtk_event_controller_key_new();
        g_signal_connect(k_sent, "key-pressed", G_CALLBACK(on_smart_rst_key), sent_pair);
        gtk_widget_add_controller(st->entry_rst_sent, k_sent);

        st->entry_notes = gtk_entry_new();
        gtk_entry_set_placeholder_text(GTK_ENTRY(st->entry_notes), "Name / QTH / Notes (Enter logs)");
        gtk_box_append(GTK_BOX(st->qsl_pane), st->entry_notes);

        GtkWidget* btn_log = gtk_button_new_with_label("Log QSO (ADIF 3.1.4)");
        gtk_box_append(GTK_BOX(st->qsl_pane), btn_log);

        GtkWidget* qso_scroll = gtk_scrolled_window_new();
        gtk_widget_set_vexpand(qso_scroll, TRUE);
        st->qso_list = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
        gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(qso_scroll), st->qso_list);
        gtk_box_append(GTK_BOX(st->qsl_pane), qso_scroll);
        st->refresh_qso_list();

        st->lbl_status = gtk_label_new("KiloCW v1.1.1-Alpha Ready — Ctrl+I: Focus TX | Ctrl+L: QSL | Hold Shift on launcher for CLI");
        gtk_label_set_xalign(GTK_LABEL(st->lbl_status), 0.0f);
        gtk_box_append(GTK_BOX(root), st->lbl_status);

        auto on_bw_selected = +[](GObject* obj, GParamSpec*, gpointer data) {
            auto* s = static_cast<GtkAppState*>(data);
            static constexpr float kPresets[] = {200, 300, 400, 500, 600, 650, 700, 750};
            const guint sel = gtk_drop_down_get_selected(GTK_DROP_DOWN(obj));
            if (sel < 8) {
                s->engine.set_filter_bandwidth_hz(kPresets[sel]);
                if (s->wf_area) gtk_widget_queue_draw(s->wf_area);
            }
        };
        g_signal_connect(st->combo_pitch, "notify::selected", G_CALLBACK(on_bw_selected), st);

        auto on_snap_clicked = +[](GtkButton*, gpointer data) {
            auto* s = static_cast<GtkAppState*>(data);
            float snapped_hz = s->lock_hz;
            if (s->engine.snap_to_nearest_signal(snapped_hz)) {
                s->lock_hz = snapped_hz;
                s->engine.set_sidetone_frequency(snapped_hz);
                if (s->wf_area) gtk_widget_queue_draw(s->wf_area);
            }
        };
        g_signal_connect(st->btn_snap, "clicked", G_CALLBACK(on_snap_clicked), st);

        auto on_mon_clicked = +[](GtkButton*, gpointer data) {
            auto* s = static_cast<GtkAppState*>(data);
            s->monitor_on = !s->monitor_on;
            s->engine.set_speaker_monitor_enabled(s->monitor_on);
            s->sync_output_stream();
            gtk_button_set_label(GTK_BUTTON(s->btn_mon), s->monitor_on ? "Mon ON" : "Mon OFF");
        };
        g_signal_connect(st->btn_mon, "clicked", G_CALLBACK(on_mon_clicked), st);

        auto on_out_selected = +[](GObject* obj, GParamSpec*, gpointer data) {
            auto* s = static_cast<GtkAppState*>(data);
            const guint idx = gtk_drop_down_get_selected(GTK_DROP_DOWN(obj));
            if (idx < s->output_devices.size()) {
                s->audio->set_output_device(s->output_devices[idx].id);
                if (s->audio->is_output_running()) {
                    s->audio->stop_output();
                    s->sync_output_stream();
                }
            }
        };
        g_signal_connect(st->combo_out_audio, "notify::selected", G_CALLBACK(on_out_selected), st);

        auto on_mon_vol_changed = +[](GtkRange* r, gpointer data) {
            auto* s = static_cast<GtkAppState*>(data);
            s->engine.set_speaker_monitor_volume(static_cast<float>(gtk_range_get_value(r)));
        };
        g_signal_connect(st->scale_mon, "value-changed", G_CALLBACK(on_mon_vol_changed), st);

        auto on_test_clicked = +[](GtkButton*, gpointer data) {
            auto* s = static_cast<GtkAppState*>(data);
            const bool next = !s->engine.is_test_signal_enabled();
            if (next) s->engine.configure_test_signal(s->lock_hz, 20.0f, "CQ CQ DE KD8UFZ KD8UFZ K   ");
            s->engine.set_test_signal_enabled(next);
            s->sync_output_stream();
            gtk_button_set_label(GTK_BUTTON(s->btn_test), next ? "Test ON" : "Test 700Hz");
        };
        g_signal_connect(st->btn_test, "clicked", G_CALLBACK(on_test_clicked), st);

        auto on_sim_clicked = +[](GtkButton*, gpointer data) {
            auto* s = static_cast<GtkAppState*>(data);
            const bool next = !s->engine.is_simulated_kilocw_keyer();
            s->engine.set_simulated_kilocw_keyer(next);
            gtk_button_set_label(GTK_BUTTON(s->btn_sim), next ? "Sim ON" : "Sim Keyer");
            s->update_tx_bar_sensitivity();
        };
        g_signal_connect(st->btn_sim, "clicked", G_CALLBACK(on_sim_clicked), st);

        auto on_qsl_toggle_clicked = +[](GtkButton*, gpointer data) {
            auto* s = static_cast<GtkAppState*>(data);
            s->qsl_visible = !s->qsl_visible;
            gtk_widget_set_visible(s->qsl_pane, s->qsl_visible);
            gtk_button_set_label(GTK_BUTTON(s->btn_qsl_toggle), s->qsl_visible ? "Hide QSL" : "Show QSL");
        };
        g_signal_connect(st->btn_qsl_toggle, "clicked", G_CALLBACK(on_qsl_toggle_clicked), st);

        auto on_settings_clicked = +[](GtkButton*, gpointer data) {
            open_gtk_settings_dialog(static_cast<GtkAppState*>(data));
        };
        g_signal_connect(btn_settings, "clicked", G_CALLBACK(on_settings_clicked), st);

        auto on_sait_toggled = +[](GtkCheckButton* cb, gpointer data) {
            auto* s = static_cast<GtkAppState*>(data);
            s->sait_on = gtk_check_button_get_active(cb);
            s->engine.set_tx_mode(s->sait_on ? kilocw::TxSendMode::SendAsYouType : kilocw::TxSendMode::SendOnEnter);
            s->update_tx_bar_sensitivity();
        };
        g_signal_connect(st->chk_sait, "toggled", G_CALLBACK(on_sait_toggled), st);

        auto send_tx = +[](GtkWidget*, gpointer data) {
            auto* s = static_cast<GtkAppState*>(data);
            const std::string line = gtk_editable_get_text(GTK_EDITABLE(s->entry_tx));
            if (!line.empty() && s->engine.tx_enqueue_line(line) > 0) {
                s->sync_output_stream();
                gtk_editable_set_text(GTK_EDITABLE(s->entry_tx), "");
            }
        };
        g_signal_connect(st->btn_tx_send, "clicked", G_CALLBACK(send_tx), st);
        g_signal_connect(st->entry_tx, "activate", G_CALLBACK(send_tx), st);

        auto on_tx_abort_clicked = +[](GtkButton*, gpointer data) {
            static_cast<GtkAppState*>(data)->engine.tx_abort();
        };
        g_signal_connect(st->btn_tx_abort, "clicked", G_CALLBACK(on_tx_abort_clicked), st);

        auto log_qso_cb = +[](GtkWidget*, gpointer data) {
            auto* s = static_cast<GtkAppState*>(data);
            const std::string call = gtk_editable_get_text(GTK_EDITABLE(s->entry_call));
            if (call.empty()) return;
            kilocw::QsoRecord rec{};
            rec.callsign = call;
            rec.freq_mhz = sanitize_cut_number(gtk_editable_get_text(GTK_EDITABLE(s->entry_freq)), true, 10);
            rec.rst_rcvd = sanitize_cut_number(gtk_editable_get_text(GTK_EDITABLE(s->entry_rst_rcvd)), false, 3);
            rec.rst_sent = sanitize_cut_number(gtk_editable_get_text(GTK_EDITABLE(s->entry_rst_sent)), false, 3);
            rec.contest_id = gtk_editable_get_text(GTK_EDITABLE(s->entry_contest));
            rec.comment = gtk_editable_get_text(GTK_EDITABLE(s->entry_notes));
            if (s->engine.log_qso(rec)) {
                gtk_editable_set_text(GTK_EDITABLE(s->entry_call), "");
                gtk_editable_set_text(GTK_EDITABLE(s->entry_notes), "");
                gtk_editable_set_text(GTK_EDITABLE(s->entry_rst_rcvd), "599");
                gtk_editable_set_text(GTK_EDITABLE(s->entry_rst_sent), "599");
                gtk_widget_grab_focus(s->entry_call);
                s->refresh_qso_list();
            }
        };
        g_signal_connect(btn_log, "clicked", G_CALLBACK(log_qso_cb), st);
        g_signal_connect(st->entry_notes, "activate", G_CALLBACK(log_qso_cb), st);

        // Global shortcuts: Ctrl+I (TX), Ctrl+L (QSL), Ctrl+, (Settings), Esc (abort TX).
        GtkEventController* win_keys = gtk_event_controller_key_new();
        auto on_window_key = +[](GtkEventControllerKey*, guint keyval, guint, GdkModifierType mod, gpointer data) -> gboolean {
            auto* s = static_cast<GtkAppState*>(data);
            if ((mod & GDK_CONTROL_MASK) != 0) {
                if (keyval == GDK_KEY_i || keyval == GDK_KEY_I) {
                    if (s->engine.is_text_tx_unlocked()) gtk_widget_grab_focus(s->entry_tx);
                    return TRUE;
                }
                if (keyval == GDK_KEY_l || keyval == GDK_KEY_L) {
                    s->qsl_visible = !s->qsl_visible;
                    gtk_widget_set_visible(s->qsl_pane, s->qsl_visible);
                    return TRUE;
                }
                if (keyval == GDK_KEY_comma) {
                    open_gtk_settings_dialog(s);
                    return TRUE;
                }
            }
            if (keyval == GDK_KEY_Escape && s->engine.tx_is_transmitting()) {
                s->engine.tx_abort();
                return TRUE;
            }
            return FALSE;
        };
        g_signal_connect(win_keys, "key-pressed", G_CALLBACK(on_window_key), st);
        gtk_widget_add_controller(st->window, win_keys);

        // Start output only on demand (Mon ON, Test ON, or TX active) so Mon OFF keeps the output stream torn down.
        st->sync_output_stream();
        (void)st->audio->start_input(st->opt.audio_dev, kilocw::kDefaultSampleRate, [st](const float* buf, size_t n, int sr) {
            st->engine.set_sample_rate(sr);
            st->engine.process_rx_audio(buf, n);
        });

        st->poll_timer_id = g_timeout_add(16, on_gtk_poll_timer, st);
        gtk_window_present(GTK_WINDOW(st->window));
    };
    g_signal_connect(app, "activate", G_CALLBACK(on_app_activate), state.get());

    // Pass only argv[0] so GApplication does not reject KiloCW's CLI flags.
    char* gtk_argv[2] = {argv[0], nullptr};
    (void)argc;
    const int status = g_application_run(G_APPLICATION(app), 1, gtk_argv);
    if (state->poll_timer_id != 0) {
        g_source_remove(state->poll_timer_id);
    }
    state->audio->stop_input();
    state->audio->stop_output();
    state->engine.close_serial_keyer();
    g_object_unref(app);
    return status;
}
#endif  // defined(KILOCW_HAS_GTK4)

}  // namespace

/// @brief Linux entry point: GTK4 GUI by default, or CLI mode via --cli / Shift+Alt.
int main(int argc, char** argv) {
    LaunchOptions opt{};
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--cli" || arg == "--tui") {
            opt.force_cli = true;
        } else if (arg == "--test-signal") {
            opt.test_signal = true;
        } else if (arg == "--sim-keyer") {
            opt.sim_keyer = true;
        } else if (arg == "--list-devices") {
            opt.list_only = true;
            opt.force_cli = true;
        } else if (arg == "--freq" && i + 1 < argc) {
            opt.lock_hz = std::stof(argv[++i]);
        } else if (arg == "--backend" && i + 1 < argc) {
            opt.backend = argv[++i];
        } else if (arg == "--device" && i + 1 < argc) {
            opt.audio_dev = argv[++i];
        } else if (arg == "--serial" && i + 1 < argc) {
            opt.serial_path = argv[++i];
        } else if (arg == "--keyer-profile" && i + 1 < argc) {
            opt.keyer_profile = argv[++i];
        } else if (arg == "--help" || arg == "-h") {
            print_usage(argv[0]);
            return 0;
        }
    }

    // Holding Shift/Alt/Super on a desktop launcher opens CLI mode (spawning a terminal if no TTY).
    if (!opt.force_cli && is_secret_cli_modifier_held()) {
#if !defined(_WIN32)
        if (!::isatty(STDIN_FILENO)) {
            if (spawn_terminal_cli(argv[0])) {
                return 0;
            }
        }
#endif
        opt.force_cli = true;
    }

#if defined(KILOCW_HAS_GTK4)
    if (!opt.force_cli) {
        return run_gtk4_gui(opt, argc, argv);
    }
#endif
    return run_cli_mode(opt);
}
