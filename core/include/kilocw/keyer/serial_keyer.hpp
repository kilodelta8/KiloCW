// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 John Durham (KD8UFZ)

#pragma once

#include <atomic>
#include <mutex>
#include <string>

#include "kilocw/keyer/keyer_hal.hpp"

namespace kilocw::keyer {

// Cross-platform POSIX serial USB Straight-Key Controller driver.
// Supports:
//   - 115200 baud 8N1 command protocol (ESP32-S3 / RP2040 + optocoupler)
//       "K1\n" -> key down
//       "K0\n" -> key up
//       "W<n>\n" -> WPM sync
//       "X\n" -> immediate abort / key up
//   - Direct hardware DTR and/or RTS modem-control line keying
//     for driving a transceiver's straight-key jack (e.g., YouKits HB-1B Mk3).
class SerialKeyer final : public hal::KeyerDriver {
public:
    SerialKeyer() = default;
    ~SerialKeyer() override;

    SerialKeyer(const SerialKeyer&) = delete;
    SerialKeyer& operator=(const SerialKeyer&) = delete;

    const char* name() const noexcept override { return "External USB Serial Keyer"; }

    void set_backend(KeyerBackend backend);
    KeyerBackend backend() const noexcept { return backend_.load(std::memory_order_relaxed); }

    // Open POSIX serial device (e.g. "/dev/cu.usbmodem1101" or "/dev/ttyUSB0") at 115200 baud.
    bool open(const std::string& device_path) override;
    void close() override;
    bool is_open() const noexcept override { return fd_.load(std::memory_order_relaxed) >= 0; }

    std::string device_path() const;
    std::string last_error() const;

    void set_key_down(bool down) override;
    void set_wpm(float wpm) override;
    void abort() override;

private:
    void set_modem_line_locked(int bit, bool high);
    void write_command_locked(const char* cmd);

    mutable std::mutex mu_;
    std::atomic<int> fd_{-1};
    std::atomic<KeyerBackend> backend_{KeyerBackend::SerialCombined};
    bool last_key_down_ = false;
    std::string device_path_;
    std::string last_error_;
};

}  // namespace kilocw::keyer
