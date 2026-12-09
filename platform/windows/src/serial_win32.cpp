//---------------------------------------------
// @file: platform/windows/src/serial_win32.cpp
// @author: John Durham (KD8UFZ)
// @date: 2026-12-06
// @description: Native Windows SetupAPI COM port enumerator and OVERLAPPED serial keyer driver for KiloCW Keyer Hub and DTR/RTS adapters.
// @license: SPDX-License-Identifier: GPL-3.0-or-later
//---------------------------------------------
// Copyright (c) 2026 John Durham (KD8UFZ)

#include "kilocw_windows/serial_win32.hpp"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <devguid.h>
#include <initguid.h>
#include <ntddser.h>
#include <setupapi.h>
#endif

namespace kilocw::windows_hal {

namespace {

#if defined(_WIN32)
/// @brief Parses a 4-digit hex USB ID token (e.g. `"VID_303A"` or `"PID_1001"`) from a PNP hardware ID string.
uint16_t parse_hex_tag(const std::string& hwid_upper, const char* prefix) {
    const size_t pos = hwid_upper.find(prefix);
    if (pos == std::string::npos) {
        return 0;
    }
    const size_t start = pos + std::strlen(prefix);
    if (start + 4 > hwid_upper.size()) {
        return 0;
    }
    unsigned int value = 0;
    for (size_t i = 0; i < 4; ++i) {
        const char ch = hwid_upper[start + i];
        value <<= 4;
        if (ch >= '0' && ch <= '9') {
            value |= static_cast<unsigned int>(ch - '0');
        } else if (ch >= 'A' && ch <= 'F') {
            value |= static_cast<unsigned int>(10 + (ch - 'A'));
        } else {
            return 0;
        }
    }
    return static_cast<uint16_t>(value);
}

/// @brief Converts a UTF-16 `LPCWSTR` string to UTF-8 `std::string`.
std::string wide_to_utf8(LPCWSTR wstr) {
    if (!wstr || wstr[0] == L'\0') {
        return {};
    }
    const int n = ::WideCharToMultiByte(CP_UTF8, 0, wstr, -1, nullptr, 0, nullptr, nullptr);
    if (n <= 1) {
        return {};
    }
    std::string out(static_cast<size_t>(n - 1), '\0');
    ::WideCharToMultiByte(CP_UTF8, 0, wstr, -1, out.data(), n, nullptr, nullptr);
    return out;
}

/// @brief Converts a UTF-8 `std::string` to UTF-16 `std::wstring`.
std::wstring utf8_to_wide(const std::string& str) {
    if (str.empty()) {
        return {};
    }
    const int n = ::MultiByteToWideChar(CP_UTF8, 0, str.c_str(), -1, nullptr, 0);
    if (n <= 1) {
        return {};
    }
    std::wstring out(static_cast<size_t>(n - 1), L'\0');
    ::MultiByteToWideChar(CP_UTF8, 0, str.c_str(), -1, out.data(), n);
    return out;
}

/// @brief Queries a string device registry property (`SPDRP_FRIENDLYNAME`, `SPDRP_HARDWAREID`, etc.) via SetupAPI.
std::string query_dev_reg_string(HDEVINFO dev_info, SP_DEVINFO_DATA* dev_data, DWORD prop) {
    DWORD type = 0;
    DWORD needed = 0;
    ::SetupDiGetDeviceRegistryPropertyW(dev_info, dev_data, prop, &type, nullptr, 0, &needed);
    if (needed == 0) {
        return {};
    }
    std::vector<BYTE> buf(needed + sizeof(wchar_t), 0);
    if (!::SetupDiGetDeviceRegistryPropertyW(dev_info, dev_data, prop, &type, buf.data(), needed, nullptr)) {
        return {};
    }
    return wide_to_utf8(reinterpret_cast<LPCWSTR>(buf.data()));
}

/// @brief Reads the Windows `PortName` registry value (`"COM3"`, `"COM12"`, ...) for a COM port device node.
std::string query_port_name(HDEVINFO dev_info, SP_DEVINFO_DATA* dev_data) {
    HKEY key = ::SetupDiOpenDevRegKey(dev_info, dev_data, DICS_FLAG_GLOBAL, 0, DIREG_DEV, KEY_READ);
    if (key == INVALID_HANDLE_VALUE) {
        return {};
    }
    wchar_t name_buf[64] = {};
    DWORD type = 0;
    DWORD bytes = sizeof(name_buf);
    std::string result;
    if (::RegQueryValueExW(key, L"PortName", nullptr, &type, reinterpret_cast<LPBYTE>(name_buf), &bytes) == ERROR_SUCCESS &&
        (type == REG_SZ || type == REG_EXPAND_SZ)) {
        result = wide_to_utf8(name_buf);
    }
    ::RegCloseKey(key);
    return result;
}

/// @brief Normalizes a COM port string into Win32 device namespace form (`"\\\\.\\COMx"`).
std::string normalize_com_device_path(const std::string& target) {
    if (target.rfind("\\\\.\\", 0) == 0) {
        return target;
    }
    return "\\\\.\\" + target;
}

#endif  // defined(_WIN32)

}  // namespace

std::vector<Win32SerialPortInfo> list_win32_com_ports() {
    std::vector<Win32SerialPortInfo> ports;
#if defined(_WIN32)
    // Enumerate active COM port device interfaces via SetupAPI GUID_DEVINTERFACE_COMPORT.
    HDEVINFO dev_info = ::SetupDiGetClassDevsW(
        &GUID_DEVINTERFACE_COMPORT, nullptr, nullptr, DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
    if (dev_info == INVALID_HANDLE_VALUE) {
        return ports;
    }

    SP_DEVINFO_DATA dev_data{};
    dev_data.cbSize = sizeof(SP_DEVINFO_DATA);
    for (DWORD i = 0; ::SetupDiEnumDeviceInfo(dev_info, i, &dev_data); ++i) {
        std::string port_name = query_port_name(dev_info, &dev_data);
        if (port_name.empty()) {
            continue;
        }
        Win32SerialPortInfo info{};
        info.port_name = port_name;
        info.device_path = normalize_com_device_path(port_name);
        info.friendly_name = query_dev_reg_string(dev_info, &dev_data, SPDRP_FRIENDLYNAME);
        info.hardware_id = query_dev_reg_string(dev_info, &dev_data, SPDRP_HARDWAREID);

        std::string upper_hw = info.hardware_id;
        for (char& c : upper_hw) {
            c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
        }
        std::string upper_name = info.friendly_name;
        for (char& c : upper_name) {
            c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
        }

        info.usb_vid = parse_hex_tag(upper_hw, "VID_");
        info.usb_pid = parse_hex_tag(upper_hw, "PID_");
        info.is_espressif_esp32s3 =
            (info.usb_vid == 0x303A) || (upper_name.find("KILOCW") != std::string::npos);

        ports.push_back(std::move(info));
    }

    ::SetupDiDestroyDeviceInfoList(dev_info);

    // Prioritize Espressif ESP32-S3 / KiloCW Keyer Hub ports first, then sort alphabetically by COM name.
    std::sort(ports.begin(), ports.end(), [](const Win32SerialPortInfo& a, const Win32SerialPortInfo& b) {
        if (a.is_espressif_esp32s3 != b.is_espressif_esp32s3) {
            return a.is_espressif_esp32s3;
        }
        return a.port_name < b.port_name;
    });
#endif
    return ports;
}

Win32SerialKeyer::~Win32SerialKeyer() {
    close();
}

bool Win32SerialKeyer::open(const std::string& target) {
    return open_port(target, false, 115200);
}

bool Win32SerialKeyer::open_port(const std::string& target, bool require_kilocw_handshake, int baud_rate) {
    close();
#if defined(_WIN32)
    std::lock_guard<std::mutex> lock(mu_);
    if (target.empty()) {
        last_error_ = "No COM port specified";
        return false;
    }

    const std::string dev_path = normalize_com_device_path(target);
    const std::wstring wpath = utf8_to_wide(dev_path);

    HANDLE h = ::CreateFileW(
        wpath.c_str(),
        GENERIC_READ | GENERIC_WRITE,
        0,
        nullptr,
        OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OVERLAPPED,
        nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        char buf[160];
        std::snprintf(buf, sizeof(buf), "CreateFileW(%s) failed (Win32 error %lu)",
                      target.c_str(), static_cast<unsigned long>(::GetLastError()));
        last_error_ = buf;
        return false;
    }

    // Configure 115200 8N1 raw framing without hardware flow control so DTR/RTS stay manually controllable.
    DCB dcb{};
    dcb.DCBlength = sizeof(DCB);
    if (!::GetCommState(h, &dcb)) {
        ::CloseHandle(h);
        last_error_ = "GetCommState failed";
        return false;
    }
    dcb.BaudRate = static_cast<DWORD>(baud_rate > 0 ? baud_rate : 115200);
    dcb.ByteSize = 8;
    dcb.Parity = NOPARITY;
    dcb.StopBits = ONESTOPBIT;
    dcb.fBinary = TRUE;
    dcb.fParity = FALSE;
    dcb.fOutxCtsFlow = FALSE;
    dcb.fOutxDsrFlow = FALSE;
    dcb.fDtrControl = DTR_CONTROL_DISABLE;
    dcb.fRtsControl = RTS_CONTROL_DISABLE;
    dcb.fOutX = FALSE;
    dcb.fInX = FALSE;
    if (!::SetCommState(h, &dcb)) {
        ::CloseHandle(h);
        last_error_ = "SetCommState(115200 8N1) failed";
        return false;
    }

    // Non-blocking overlapped timeouts (return immediately on queued reads; timed waits handled via OVERLAPPED events).
    COMMTIMEOUTS to{};
    to.ReadIntervalTimeout = MAXDWORD;
    to.ReadTotalTimeoutMultiplier = 0;
    to.ReadTotalTimeoutConstant = 0;
    to.WriteTotalTimeoutMultiplier = 0;
    to.WriteTotalTimeoutConstant = 200;
    ::SetCommTimeouts(h, &to);
    ::PurgeComm(h, PURGE_RXCLEAR | PURGE_TXCLEAR);

    HANDLE r_ev = ::CreateEventW(nullptr, TRUE, FALSE, nullptr);
    HANDLE w_ev = ::CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!r_ev || !w_ev) {
        if (r_ev) ::CloseHandle(r_ev);
        if (w_ev) ::CloseHandle(w_ev);
        ::CloseHandle(h);
        last_error_ = "CreateEventW failed for OVERLAPPED serial I/O";
        return false;
    }

    handle_ = h;
    read_event_ = r_ev;
    write_event_ = w_ev;
    port_name_ = target;
    set_dtr_rts_locked(false, false);

    // Probe proprietary KiloCW Keyer Hub handshake (\x01ID?\n -> KILOCW_KEYER_V1:HB1B).
    static constexpr char kProbe[] = "\x01" "ID?\n";
    (void)write_overlapped_locked(kProbe, sizeof(kProbe) - 1, 200);
    const std::string reply = read_overlapped_locked(96, 550);

    if (reply.find("KILOCW_KEYER_V1") != std::string::npos || reply.find("KILOCW") != std::string::npos) {
        std::string clean = reply;
        while (!clean.empty() && (clean.back() == '\r' || clean.back() == '\n' || clean.back() == ' ')) {
            clean.pop_back();
        }
        firmware_banner_ = clean;
        kilocw_native_.store(true, std::memory_order_release);
        open_.store(true, std::memory_order_release);
        last_error_.clear();
        return true;
    }

    if (require_kilocw_handshake) {
        ::CloseHandle(r_ev);
        ::CloseHandle(w_ev);
        ::CloseHandle(h);
        handle_ = nullptr;
        read_event_ = nullptr;
        write_event_ = nullptr;
        port_name_.clear();
        firmware_banner_.clear();
        kilocw_native_.store(false, std::memory_order_release);
        open_.store(false, std::memory_order_release);
        last_error_ = "No KILOCW_KEYER_V1 handshake response on " + target;
        return false;
    }

    // Fallback: DTR/RTS straight-key adapter mode on generic USB-to-Serial COM port.
    firmware_banner_ = "DTR/RTS Keyer (" + target + ")";
    kilocw_native_.store(false, std::memory_order_release);
    open_.store(true, std::memory_order_release);
    last_error_.clear();
    return true;
#else
    (void)target;
    (void)require_kilocw_handshake;
    (void)baud_rate;
    last_error_ = "Win32SerialKeyer is only available on Windows";
    return false;
#endif
}

void Win32SerialKeyer::close() {
#if defined(_WIN32)
    std::lock_guard<std::mutex> lock(mu_);
    if (handle_) {
        if (kilocw_native_.load(std::memory_order_acquire)) {
            const uint8_t can = 0x18;
            (void)write_overlapped_locked(&can, 1, 50);
        }
        set_dtr_rts_locked(false, false);
        ::PurgeComm(static_cast<HANDLE>(handle_), PURGE_RXABORT | PURGE_TXABORT | PURGE_RXCLEAR | PURGE_TXCLEAR);
        ::CloseHandle(static_cast<HANDLE>(handle_));
        handle_ = nullptr;
    }
    if (read_event_) {
        ::CloseHandle(static_cast<HANDLE>(read_event_));
        read_event_ = nullptr;
    }
    if (write_event_) {
        ::CloseHandle(static_cast<HANDLE>(write_event_));
        write_event_ = nullptr;
    }
    open_.store(false, std::memory_order_release);
    kilocw_native_.store(false, std::memory_order_release);
    port_name_.clear();
    firmware_banner_.clear();
#else
    (void)handle_;
    (void)read_event_;
    (void)write_event_;
#endif
}

bool Win32SerialKeyer::is_open() const noexcept {
    return open_.load(std::memory_order_acquire);
}

void Win32SerialKeyer::set_key_down(bool down) {
#if defined(_WIN32)
    if (!open_.load(std::memory_order_acquire)) {
        return;
    }
    std::lock_guard<std::mutex> lock(mu_);
    if (!handle_) {
        return;
    }
    if (kilocw_native_.load(std::memory_order_acquire)) {
        const char* cmd = down ? "\x01" "K1\n" : "\x01" "K0\n";
        (void)write_overlapped_locked(cmd, 4, 25);
    } else {
        // Generic DTR/RTS straight-key adapter fallback (asserts both DTR & RTS for optocoupler compatibility).
        set_dtr_rts_locked(down, down);
    }
#else
    (void)down;
#endif
}

void Win32SerialKeyer::set_wpm(float wpm) {
#if defined(_WIN32)
    if (!open_.load(std::memory_order_acquire) || !kilocw_native_.load(std::memory_order_acquire)) {
        return;
    }
    std::lock_guard<std::mutex> lock(mu_);
    if (!handle_) {
        return;
    }
    const int clamped = std::clamp(static_cast<int>(wpm + 0.5f), 5, 60);
    char cmd[24];
    const int n = std::snprintf(cmd, sizeof(cmd), "\x01" "WPM:%d\n", clamped);
    if (n > 0) {
        (void)write_overlapped_locked(cmd, static_cast<size_t>(n), 50);
    }
#else
    (void)wpm;
#endif
}

void Win32SerialKeyer::abort() {
#if defined(_WIN32)
    if (!open_.load(std::memory_order_acquire)) {
        return;
    }
    std::lock_guard<std::mutex> lock(mu_);
    if (!handle_) {
        return;
    }
    // Instant hardware abort: 0x18 (CAN) + explicit \x01ABORT\n + DTR/RTS release + TX buffer purge.
    ::PurgeComm(static_cast<HANDLE>(handle_), PURGE_TXABORT | PURGE_TXCLEAR);
    if (kilocw_native_.load(std::memory_order_acquire)) {
        static constexpr char kAbortSeq[] = "\x18\x01" "ABORT\n";
        (void)write_overlapped_locked(kAbortSeq, sizeof(kAbortSeq) - 1, 50);
    }
    set_dtr_rts_locked(false, false);
#endif
}

bool Win32SerialKeyer::send_live_char(char ch) {
#if defined(_WIN32)
    if (!open_.load(std::memory_order_acquire) || !kilocw_native_.load(std::memory_order_acquire)) {
        return false;
    }
    std::lock_guard<std::mutex> lock(mu_);
    if (!handle_) {
        return false;
    }
    const char frame[2] = { '\x02', ch };
    return write_overlapped_locked(frame, 2, 50);
#else
    (void)ch;
    return false;
#endif
}

std::string Win32SerialKeyer::poll_rx_echo() {
#if defined(_WIN32)
    if (!open_.load(std::memory_order_acquire)) {
        return {};
    }
    std::lock_guard<std::mutex> lock(mu_);
    if (!handle_) {
        return {};
    }
    const std::string raw = read_overlapped_locked(128, 0);
    std::string tx_echo;
    for (unsigned char b : raw) {
        if (prev_echo_prefix_ == 0x02) {
            tx_echo.push_back(static_cast<char>(b));
            prev_echo_prefix_ = 0;
        } else if (prev_echo_prefix_ == 0x03) {
            pending_paddle_echo_.push_back(static_cast<char>(b));
            prev_echo_prefix_ = 0;
        } else if (b == 0x02 || b == 0x03) {
            prev_echo_prefix_ = b;
        }
    }
    return tx_echo;
#else
    (void)prev_echo_prefix_;
    return {};
#endif
}

std::string Win32SerialKeyer::poll_paddle_echo() {
    (void)poll_rx_echo();
    std::lock_guard<std::mutex> lock(mu_);
    std::string out;
    out.swap(pending_paddle_echo_);
    return out;
}

bool Win32SerialKeyer::send_hub_control(const std::string& command) {
#if defined(_WIN32)
    if (command.empty() || !open_.load(std::memory_order_acquire) || !kilocw_native_.load(std::memory_order_acquire)) {
        return false;
    }
    std::lock_guard<std::mutex> lock(mu_);
    if (!handle_) {
        return false;
    }
    std::string frame;
    frame.reserve(command.size() + 2);
    frame.push_back('\x01');
    frame.append(command);
    frame.push_back('\n');
    return write_overlapped_locked(frame.data(), frame.size(), 50);
#else
    (void)command;
    return false;
#endif
}

std::string Win32SerialKeyer::port_name() const {
    std::lock_guard<std::mutex> lock(mu_);
    return port_name_;
}

std::string Win32SerialKeyer::firmware_banner() const {
    std::lock_guard<std::mutex> lock(mu_);
    return firmware_banner_;
}

std::string Win32SerialKeyer::last_error() const {
    std::lock_guard<std::mutex> lock(mu_);
    return last_error_;
}

bool Win32SerialKeyer::write_overlapped_locked(const void* data, size_t len, uint32_t timeout_ms) {
#if defined(_WIN32)
    if (!handle_ || !write_event_ || !data || len == 0) {
        return false;
    }
    ::ResetEvent(static_cast<HANDLE>(write_event_));
    OVERLAPPED ov{};
    ov.hEvent = static_cast<HANDLE>(write_event_);

    DWORD written = 0;
    if (::WriteFile(static_cast<HANDLE>(handle_), data, static_cast<DWORD>(len), &written, &ov)) {
        return written == len;
    }
    if (::GetLastError() != ERROR_IO_PENDING) {
        return false;
    }
    const DWORD wait_rc = ::WaitForSingleObject(ov.hEvent, timeout_ms);
    if (wait_rc != WAIT_OBJECT_0) {
        ::CancelIo(static_cast<HANDLE>(handle_));
        return false;
    }
    return ::GetOverlappedResult(static_cast<HANDLE>(handle_), &ov, &written, FALSE) != 0 && written == len;
#else
    (void)data;
    (void)len;
    (void)timeout_ms;
    return false;
#endif
}

std::string Win32SerialKeyer::read_overlapped_locked(size_t max_bytes, uint32_t timeout_ms) {
#if defined(_WIN32)
    if (!handle_ || !read_event_ || max_bytes == 0) {
        return {};
    }
    std::string out;
    out.reserve(max_bytes);

    const DWORD deadline = ::GetTickCount() + timeout_ms;
    char chunk[64];

    for (;;) {
        const size_t want = std::min(sizeof(chunk), max_bytes - out.size());
        if (want == 0) {
            break;
        }
        ::ResetEvent(static_cast<HANDLE>(read_event_));
        OVERLAPPED ov{};
        ov.hEvent = static_cast<HANDLE>(read_event_);

        DWORD got = 0;
        if (!::ReadFile(static_cast<HANDLE>(handle_), chunk, static_cast<DWORD>(want), &got, &ov)) {
            if (::GetLastError() == ERROR_IO_PENDING) {
                const DWORD now = ::GetTickCount();
                const DWORD rem = (deadline > now) ? (deadline - now) : 0;
                if (::WaitForSingleObject(ov.hEvent, rem) == WAIT_OBJECT_0) {
                    (void)::GetOverlappedResult(static_cast<HANDLE>(handle_), &ov, &got, FALSE);
                } else {
                    ::CancelIo(static_cast<HANDLE>(handle_));
                    got = 0;
                }
            } else {
                got = 0;
            }
        }
        if (got > 0) {
            out.append(chunk, got);
            if (out.find('\n') != std::string::npos || timeout_ms == 0) {
                break;
            }
        } else {
            if (timeout_ms == 0 || ::GetTickCount() >= deadline) {
                break;
            }
            ::Sleep(10);
        }
    }
    return out;
#else
    (void)max_bytes;
    (void)timeout_ms;
    return {};
#endif
}

void Win32SerialKeyer::set_dtr_rts_locked(bool dtr, bool rts) {
#if defined(_WIN32)
    if (!handle_) {
        return;
    }
    ::EscapeCommFunction(static_cast<HANDLE>(handle_), dtr ? SETDTR : CLRDTR);
    ::EscapeCommFunction(static_cast<HANDLE>(handle_), rts ? SETRTS : CLRRTS);
#else
    (void)dtr;
    (void)rts;
#endif
}

}  // namespace kilocw::windows_hal
