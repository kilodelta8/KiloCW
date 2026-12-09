//---------------------------------------------
// @file: platform/windows/include/kilocw_windows/serial_win32.hpp
// @author: John Durham (KD8UFZ)
// @date: 2026-12-06
// @description: Native Windows SetupAPI COM port discovery and non-blocking OVERLAPPED serial keyer driver supporting KiloCW Keyer Hub protocol and DTR/RTS fallback keying.
// @license: SPDX-License-Identifier: GPL-3.0-or-later
//---------------------------------------------
// Copyright (c) 2026 John Durham (KD8UFZ)

#pragma once

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

#include "kilocw/keyer/keyer_hal.hpp"

namespace kilocw::windows_hal {

/// @brief Metadata descriptor for a Windows COM serial port discovered via SetupAPI (`GUID_DEVINTERFACE_COMPORT`).
struct Win32SerialPortInfo {
    /// @brief Short Win32 port name (e.g. `"COM3"`).
    std::string port_name;
    /// @brief Full Win32 device namespace path suitable for `CreateFileW` (e.g. `"\\\\.\\COM3"`).
    std::string device_path;
    /// @brief Windows Device Manager friendly name (e.g. `"USB Serial Device (COM3)"`).
    std::string friendly_name;
    /// @brief Raw PNP hardware ID string (used to extract `VID_xxxx` & `PID_xxxx`).
    std::string hardware_id;
    /// @brief Parsed USB Vendor ID (`0x303A` for Espressif ESP32-S3, `0` if unavailable).
    uint16_t usb_vid = 0;
    /// @brief Parsed USB Product ID (`0` if unavailable).
    uint16_t usb_pid = 0;
    /// @brief True if the port matches Espressif ESP32-S3 (`VID_303A`) or a KiloCW Keyer descriptor.
    bool is_espressif_esp32s3 = false;
};

/// @brief Enumerates active Windows COM ports via SetupAPI (`GUID_DEVINTERFACE_COMPORT`).
/// @return Vector of discovered `Win32SerialPortInfo` entries sorted with Espressif ESP32-S3 ports first.
std::vector<Win32SerialPortInfo> list_win32_com_ports();

/// @brief Native Windows `hal::KeyerDriver` using non-blocking Win32 `OVERLAPPED` serial I/O (`115200 8N1`).
/// @details
/// Supports:
/// - **KiloCW Keyer Hub Protocol** (`\x01ID?` -> `KILOCW_KEYER_V1:HB1B`, `\x01WPM:<wpm>\n`, `\x02<char>` live
///   TX character framing with hardware echo, `\x01K1\n`/`\x01K0\n`, and `0x18` instant hardware abort).
/// - **DTR/RTS Fallback Keying** via `EscapeCommFunction` (`SETDTR`/`CLRDTR`, `SETRTS`/`CLRRTS`) for generic
///   USB-to-Serial optocoupler / Digirig straight-key adapters.
class Win32SerialKeyer final : public hal::KeyerDriver {
public:
    /// @brief Constructs a closed `Win32SerialKeyer`.
    Win32SerialKeyer() = default;

    /// @brief Safely releases key-down/PTT and closes any open COM handle.
    ~Win32SerialKeyer() override;

    Win32SerialKeyer(const Win32SerialKeyer&) = delete;
    Win32SerialKeyer& operator=(const Win32SerialKeyer&) = delete;

    /// @brief Returns the human-readable driver name (`"Win32 OVERLAPPED Serial Keyer"`).
    const char* name() const noexcept override { return "Win32 OVERLAPPED Serial Keyer"; }

    /// @brief Opens a COM port (`"COM3"` or `"\\\\.\\COM3"`) at `115200 8N1`, probing KiloCW handshake with DTR/RTS fallback.
    /// @param target COM port name or full Win32 device path.
    /// @return `true` if opened cleanly; `false` on Win32 error.
    bool open(const std::string& target) override;

    /// @brief Opens a COM port with explicit handshake requirement and baud rate.
    /// @param target COM port name (e.g. `"COM4"`).
    /// @param require_kilocw_handshake If `true`, fails when `\x01ID?` does not return `KILOCW_KEYER_V1`.
    /// @param baud_rate Serial baud rate (default `115200`).
    /// @return `true` if opened and verified cleanly; `false` otherwise.
    bool open_port(const std::string& target, bool require_kilocw_handshake, int baud_rate = 115200);

    /// @brief Cleanly aborts active keying, clears DTR/RTS, and closes the Win32 COM handle.
    void close() override;

    /// @brief Returns whether the Win32 COM port handle is currently open.
    bool is_open() const noexcept override;

    /// @brief Asserts or releases CW key-down using KiloCW protocol (`\x01K1\n`/`\x01K0\n`) and/or DTR/RTS lines.
    /// @param down `true` for key-down (mark), `false` for key-up (space).
    void set_key_down(bool down) override;

    /// @brief Synchronizes WPM speed to a connected KiloCW Keyer Hub (`\x01WPM:<wpm>\n`).
    /// @param wpm Active transmit speed (`5`–`45` WPM).
    void set_wpm(float wpm) override;

    /// @brief Sends `0x18` instant hardware abort byte, `\x01ABORT\n`, purges TX buffers, and drops DTR/RTS immediately.
    void abort() override;

    /// @brief Sends a single live character using the KiloCW Keyer Hub `\x02<char>` frame.
    /// @param ch Uppercase ASCII character to transmit via hardware keyer.
    /// @return `true` if written cleanly to a verified KiloCW Keyer Hub.
    bool send_live_char(char ch);

    /// @brief Non-blockingly drains any echoed TX characters or status bytes returned by the hardware keyer.
    /// @return Newly received UTF-8/ASCII bytes (empty if none available).
    std::string poll_rx_echo();

    /// @brief Non-blockingly drains `\x03<char>` locally hand-keyed paddle echo characters.
    /// @return Decoded physical paddle characters emitted by the KiloCW Keyer Hub.
    std::string poll_paddle_echo();

    /// @brief Sends a single SOH-framed (`\x01<command>\n`) control command to the KiloCW Keyer Hub.
    bool send_hub_control(const std::string& command);

    /// @brief Returns whether the active connection passed the `KILOCW_KEYER_V1` hardware handshake.
    bool is_kilocw_native() const noexcept { return kilocw_native_.load(std::memory_order_acquire); }

    /// @brief Returns the active COM port name (e.g. `"COM4"`).
    std::string port_name() const;

    /// @brief Returns the hardware firmware banner returned by `\x01ID?` (e.g. `"KILOCW_KEYER_V1:HB1B"`).
    std::string firmware_banner() const;

    /// @brief Returns the last diagnostic error string recorded by serial open/handshake/write operations.
    std::string last_error() const;

private:
    /// @brief Writes bytes non-blockingly using Win32 `OVERLAPPED` I/O with a bounded wait timeout (caller holds `mu_`).
    bool write_overlapped_locked(const void* data, size_t len, uint32_t timeout_ms);

    /// @brief Reads up to @p max_bytes using Win32 `OVERLAPPED` I/O within @p timeout_ms (caller holds `mu_`).
    std::string read_overlapped_locked(size_t max_bytes, uint32_t timeout_ms);

    /// @brief Sets or clears hardware DTR/RTS modem control lines (caller holds `mu_`).
    void set_dtr_rts_locked(bool dtr, bool rts);

    mutable std::mutex mu_;
    void* handle_ = nullptr;          // Win32 HANDLE (INVALID_HANDLE_VALUE stored as nullptr)
    void* read_event_ = nullptr;      // Win32 manual-reset OVERLAPPED read event
    void* write_event_ = nullptr;     // Win32 manual-reset OVERLAPPED write event
    std::atomic<bool> open_{false};
    std::atomic<bool> kilocw_native_{false};
    std::string port_name_;
    std::string firmware_banner_;
    std::string last_error_;
    uint8_t prev_echo_prefix_ = 0;
    std::string pending_paddle_echo_;
};

}  // namespace kilocw::windows_hal
