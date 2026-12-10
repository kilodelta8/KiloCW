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

/// @brief Metadata for a Windows COM port discovered via SetupAPI (GUID_DEVINTERFACE_COMPORT).
struct Win32SerialPortInfo {
    /// @brief Short COM port name (e.g. "COM3").
    std::string port_name;
    /// @brief Win32 device namespace path for CreateFileW (e.g. "\\\\.\\COM3").
    std::string device_path;
    /// @brief Device Manager friendly name (e.g. "USB Serial Device (COM3)").
    std::string friendly_name;
    /// @brief Raw PnP hardware ID string (used to parse VID_xxxx / PID_xxxx).
    std::string hardware_id;
    /// @brief USB Vendor ID (0x303A for Espressif ESP32-S3, 0 if unknown).
    uint16_t usb_vid = 0;
    /// @brief USB Product ID (0 if unknown).
    uint16_t usb_pid = 0;
    /// @brief True if VID is 0x303A (Espressif) or the friendly name mentions KiloCW.
    bool is_espressif_esp32s3 = false;
};

/// @brief Enumerates active Windows COM ports via SetupAPI (GUID_DEVINTERFACE_COMPORT).
/// @return Discovered ports, sorted with Espressif ESP32-S3 ports first.
std::vector<Win32SerialPortInfo> list_win32_com_ports();

/// @brief Windows hal::KeyerDriver using non-blocking OVERLAPPED serial I/O (115200 8N1).
/// @details
/// Supports the KiloCW Keyer Hub protocol (\x01ID?, \x01WPM, \x02<char>, \x01K1/\x01K0, 0x18 abort)
/// and falls back to DTR/RTS keying via EscapeCommFunction for generic USB-serial optocouplers.
class Win32SerialKeyer final : public hal::KeyerDriver {
public:
    /// @brief Constructs a closed Win32SerialKeyer.
    Win32SerialKeyer() = default;

    /// @brief Releases key-down/PTT and closes any open COM handle.
    ~Win32SerialKeyer() override;

    Win32SerialKeyer(const Win32SerialKeyer&) = delete;
    Win32SerialKeyer& operator=(const Win32SerialKeyer&) = delete;

    /// @brief Returns the driver name ("Win32 OVERLAPPED Serial Keyer").
    const char* name() const noexcept override { return "Win32 OVERLAPPED Serial Keyer"; }

    /// @brief Opens a COM port at 115200 8N1, probing KiloCW handshake with DTR/RTS fallback.
    /// @param target COM port name or Win32 device path.
    /// @return True if opened.
    bool open(const std::string& target) override;

    /// @brief Opens a COM port with explicit handshake requirement and baud rate.
    /// @param target COM port name (e.g. "COM4").
    /// @param require_kilocw_handshake If true, fails unless \x01ID? returns KILOCW_KEYER_V1.
    /// @param baud_rate Serial baud rate (default 115200).
    /// @return True if opened and verified.
    bool open_port(const std::string& target, bool require_kilocw_handshake, int baud_rate = 115200);

    /// @brief Aborts active keying, clears DTR/RTS, and closes the COM handle.
    void close() override;

    /// @brief Returns whether the COM handle is open.
    bool is_open() const noexcept override;

    /// @brief Asserts or releases CW key-down via KiloCW protocol (\x01K1/\x01K0) or DTR/RTS.
    /// @param down True for key-down (mark), false for key-up (space).
    void set_key_down(bool down) override;

    /// @brief Sends WPM speed (\x01WPM:<wpm>\n) to a connected KiloCW Keyer Hub.
    /// @param wpm Transmit speed in WPM (clamped to 5-60).
    void set_wpm(float wpm) override;

    /// @brief Sends 0x18 abort + \x01ABORT\n, purges TX buffers, and drops DTR/RTS.
    void abort() override;

    /// @brief Sends a single live character framed as \x02<char>.
    /// @param ch ASCII character to transmit.
    /// @return True if written to a verified KiloCW Keyer Hub.
    bool send_live_char(char ch);

    /// @brief Non-blockingly drains echoed TX characters (\x02<char>) from the keyer.
    /// @return Newly received TX echo bytes.
    std::string poll_rx_echo();

    /// @brief Non-blockingly drains \x03<char> hand-keyed paddle echo characters.
    /// @return Decoded physical paddle characters.
    std::string poll_paddle_echo();

    /// @brief Sends a single SOH-framed (\x01<command>\n) control command to the KiloCW Keyer Hub.
    bool send_hub_control(const std::string& command);

    /// @brief Returns whether the active port passed the KILOCW_KEYER_V1 handshake.
    bool is_kilocw_native() const noexcept { return kilocw_native_.load(std::memory_order_acquire); }

    /// @brief Returns the active COM port name (e.g. "COM4").
    std::string port_name() const;

    /// @brief Returns the firmware banner returned by \x01ID? (e.g. "KILOCW_KEYER_V1:HB1B").
    std::string firmware_banner() const;

    /// @brief Returns the last diagnostic error string.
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
