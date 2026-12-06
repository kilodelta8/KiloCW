// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 John Durham (KD8UFZ)

#pragma once

#include <atomic>
#include <mutex>
#include <string>

#include "kilocw/keyer/keyer_hal.hpp"
#include "kilocw/keyer/keyer_registry.hpp"

namespace kilocw::keyer {

// Profile-driven cross-platform POSIX serial hardware keyer driver.
// Supports:
//   - Proprietary KiloCW Hardware Keyer (115200 8N1, ID? -> KILOCW handshake,
//     K1/K0/W<n>/X keying + paired 3.5mm TRS-to-USB audio routing)
//   - K1EL WinKeyer USB / WKUSB-AF / WKmini (1200 8N2, Host Mode 0x00 0x02,
//     WPM 0x02, Key Immediate 0x11, Buffer Clear 0x0A, Host Close 0x00 0x03)
//   - Generic USB-Serial DTR-key / RTS-PTT interfaces (Digirig, optocoupler cables)
class SerialKeyer final : public hal::KeyerDriver {
public:
    SerialKeyer() = default;
    ~SerialKeyer() override;

    SerialKeyer(const SerialKeyer&) = delete;
    SerialKeyer& operator=(const SerialKeyer&) = delete;

    const char* name() const noexcept override { return "External USB Hardware Keyer"; }

    void set_backend(KeyerBackend backend);
    KeyerBackend backend() const noexcept { return backend_.load(std::memory_order_relaxed); }

    // Open using a declarative KeyerProfile (runs protocol handshake / Host Mode init).
    bool open_with_profile(const std::string& device_path,
                           const KeyerProfile& profile,
                           bool require_handshake = true);

    // Backward-compatible open using current KeyerBackend at 115200 baud.
    bool open(const std::string& device_path) override;
    void close() override;
    bool is_open() const noexcept override { return fd_.load(std::memory_order_relaxed) >= 0; }

    std::string device_path() const;
    std::string firmware_banner() const;
    std::string last_error() const;
    KeyerProfile active_profile() const;

    void set_key_down(bool down) override;
    void set_ptt(bool active);
    void set_wpm(float wpm) override;
    void set_sidetone_hz(float freq_hz);
    void abort() override;

    // Self-healing link health check (sends \x01PING\n on KiloCW Native, detects dropped FD,
    // and attempts clean close + re-open + \x01ID?\n re-handshake if the port dropped).
    bool check_health_and_reconnect();

    // Non-blocking poll for \x02<char> character progress echoes from KiloCW Keyer Hub.
    std::string poll_progress_echo();

private:
    bool configure_termios_locked(int fd, int baud_rate, int stop_bits);
    bool perform_kilocw_handshake_locked(int fd, const KeyerProfile& profile);
    bool perform_winkeyer_init_locked(int fd);
    void set_modem_line_locked(int bit, bool high);
    void write_bytes_locked(const void* data, size_t len);
    void write_command_locked(const char* cmd);

    mutable std::mutex mu_;
    std::atomic<int> fd_{-1};
    std::atomic<KeyerBackend> backend_{KeyerBackend::SerialCombined};
    KeyerProfile active_profile_{};
    bool last_key_down_ = false;
    bool ptt_active_ = false;
    std::string device_path_;
    std::string last_known_device_path_;
    KeyerProfile last_known_profile_{};
    float last_wpm_ = kDefaultTxWpm;
    float last_sidetone_hz_ = kDefaultSidetoneHz;
    bool had_connection_ = false;
    bool prev_echo_marker_ = false;
    std::string firmware_banner_;
    std::string last_error_;
};

}  // namespace kilocw::keyer
