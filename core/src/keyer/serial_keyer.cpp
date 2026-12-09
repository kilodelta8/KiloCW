//---------------------------------------------
// @file: core/src/keyer/serial_keyer.cpp
// @author: John Durham (KD8UFZ)
// @date: 2026-12-06
// @description: POSIX serial hardware CW keyer driver supporting KiloCW Native protocol, K1EL WinKeyer, and DTR/RTS keying with auto-reconnect.
// @license: SPDX-License-Identifier: GPL-3.0-or-later
//---------------------------------------------

#include "kilocw/keyer/serial_keyer.hpp"

#include <algorithm>
#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstring>

#if !defined(_WIN32)
#include <fcntl.h>
#include <poll.h>
#include <sys/ioctl.h>
#include <termios.h>
#include <unistd.h>
#endif

namespace kilocw::keyer {

namespace {

#if !defined(_WIN32)
/// @brief Maps an integer baud rate to its POSIX `termios` `speed_t` constant.
/// @param baud_rate Desired serial baud rate (e.g. `1200` for WinKeyer, `115200` for KiloCW Native).
/// @return Corresponding POSIX `speed_t` macro (defaults to `B115200` for unrecognized values).
speed_t baud_to_speed(int baud_rate) {
    switch (baud_rate) {
        case 1200: return B1200;
        case 2400: return B2400;
        case 4800: return B4800;
        case 9600: return B9600;
        case 19200: return B19200;
        case 38400: return B38400;
        case 57600: return B57600;
        case 115200:
        default: return B115200;
    }
}

/// @brief Reads up to @p max_bytes or one newline-terminated banner from a non-blocking FD using `poll()`.
/// @param fd Open POSIX serial file descriptor.
/// @param timeout_ms Initial wait timeout in milliseconds for the first response byte.
/// @param max_bytes Maximum number of bytes to read into the returned buffer.
/// @return Received response string (empty if timed out or EOF/error).
std::string read_with_timeout(int fd, int timeout_ms, size_t max_bytes) {
    std::string out;
    out.reserve(max_bytes);
    pollfd pfd{};
    pfd.fd = fd;
    pfd.events = POLLIN;

    int remaining_ms = timeout_ms;
    while (remaining_ms > 0 && out.size() < max_bytes) {
        // Wait for readable data without blocking indefinitely.
        const int rc = ::poll(&pfd, 1, remaining_ms);
        if (rc <= 0) {
            break;
        }
        char buf[64];
        const ssize_t n = ::read(fd, buf, std::min(sizeof(buf), max_bytes - out.size()));
        if (n <= 0) {
            break;
        }
        out.append(buf, static_cast<size_t>(n));
        // Stop immediately once a complete line-delimited banner has arrived.
        if (out.find('\n') != std::string::npos) {
            break;
        }
        // After receiving the first chunk, tighten timeout to 40 ms to gather any remaining trailing bytes.
        remaining_ms = 40;  // short follow-up window for rest of line
    }
    return out;
}
#endif

}  // namespace

/// @brief Destroys the SerialKeyer, safely releasing key-down/PTT and closing any open serial descriptor.
SerialKeyer::~SerialKeyer() {
    close();
}

/// @brief Selects the fallback KeyerBackend used by legacy `open(device_path)` and generic DTR/RTS profiles.
/// @param backend Desired KeyerBackend enum value.
void SerialKeyer::set_backend(KeyerBackend backend) {
    backend_.store(backend, std::memory_order_relaxed);
}

/// @brief Returns the currently connected serial device path.
/// @return Device path string, or empty if closed.
std::string SerialKeyer::device_path() const {
    std::lock_guard<std::mutex> lock(mu_);
    return device_path_;
}

/// @brief Returns the hardware firmware banner returned during handshake (or profile name for DTR/RTS).
/// @return Firmware banner string.
std::string SerialKeyer::firmware_banner() const {
    std::lock_guard<std::mutex> lock(mu_);
    return firmware_banner_;
}

/// @brief Returns the most recent error message recorded by serial open, handshake, or health checks.
/// @return Error string, or empty if no error occurred.
std::string SerialKeyer::last_error() const {
    std::lock_guard<std::mutex> lock(mu_);
    return last_error_;
}

/// @brief Returns a copy of the active KeyerProfile for the currently open device.
/// @return Active KeyerProfile struct.
KeyerProfile SerialKeyer::active_profile() const {
    std::lock_guard<std::mutex> lock(mu_);
    return active_profile_;
}

/// @brief Configures raw 8N1 or 8N2 serial framing on an open POSIX TTY descriptor (caller holds `mu_`).
/// @param fd Open POSIX file descriptor.
/// @param baud_rate Baud rate in bits per second.
/// @param stop_bits Number of stop bits (1 or 2; WinKeyer requires 2).
/// @return True if termios configuration succeeded; false otherwise (sets `last_error_`).
bool SerialKeyer::configure_termios_locked(int fd, int baud_rate, int stop_bits) {
#if defined(_WIN32)
    (void)fd;
    (void)baud_rate;
    (void)stop_bits;
    return false;
#else
    termios tty{};
    if (::tcgetattr(fd, &tty) != 0) {
        last_error_ = std::string("tcgetattr failed: ") + std::strerror(errno);
        return false;
    }

    // Switch TTY to raw binary mode (disables canonical line buffering, echo, and signal characters).
    ::cfmakeraw(&tty);
    const speed_t spd = baud_to_speed(baud_rate);
    ::cfsetispeed(&tty, spd);
    ::cfsetospeed(&tty, spd);

    // Clear parity, stop-bit, and hardware flow-control bits; enable 8-bit chars, local link, and receiver.
    tty.c_cflag &= ~static_cast<tcflag_t>(PARENB | CSTOPB | CRTSCTS);
    tty.c_cflag |= static_cast<tcflag_t>(CS8 | CLOCAL | CREAD);
    // Apply 2 stop bits when mandated by protocol (e.g. K1EL WinKeyer 1200 8N2).
    if (stop_bits == 2) {
        tty.c_cflag |= static_cast<tcflag_t>(CSTOPB);
    }
    // Pure non-blocking reads; timeouts are explicitly handled via poll().
    tty.c_cc[VMIN] = 0;
    tty.c_cc[VTIME] = 0;

    if (::tcsetattr(fd, TCSANOW, &tty) != 0) {
        last_error_ = std::string("tcsetattr failed: ") + std::strerror(errno);
        return false;
    }
    // Discard any stale kernel RX/TX serial bytes prior to handshake.
    ::tcflush(fd, TCIOFLUSH);
    return true;
#endif
}

/// @brief Sends the KiloCW Native identity probe (`\x01ID?\n`) and verifies the returned firmware banner (caller holds `mu_`).
/// @param fd Open POSIX file descriptor.
/// @param profile KeyerProfile specifying optional custom handshake command and expected substring.
/// @return True if the device replied with the expected banner; false on timeout or mismatch.
bool SerialKeyer::perform_kilocw_handshake_locked(int fd, const KeyerProfile& profile) {
#if defined(_WIN32)
    (void)fd;
    (void)profile;
    return false;
#else
    // Transmit identity probe and wait up to 250 ms for the ESP32-S3 banner line.
    const std::string probe = profile.handshake_cmd.empty() ? std::string("\x01ID?\n") : profile.handshake_cmd;
    const ssize_t w = ::write(fd, probe.data(), probe.size());
    (void)w;
    const std::string resp = read_with_timeout(fd, 250, 96);
    if (!resp.empty()) {
        // Strip trailing CR/LF/space characters before storing firmware_banner_.
        std::string trimmed = resp;
        while (!trimmed.empty() && (trimmed.back() == '\r' || trimmed.back() == '\n' || trimmed.back() == ' ')) {
            trimmed.pop_back();
        }
        firmware_banner_ = trimmed;
        // Accept response if expected marker is empty or appears inside the banner.
        if (profile.handshake_expect.empty() ||
            trimmed.find(profile.handshake_expect) != std::string::npos) {
            return true;
        }
    }
    last_error_ = "KiloCW hardware handshake (\\x01ID?) did not return expected KILOCW banner";
    return false;
#endif
}

/// @brief Initializes K1EL WinKeyer Host Mode (`0x00 0x02`) and reads the firmware revision byte (caller holds `mu_`).
/// @param fd Open POSIX file descriptor configured at 1200 8N2.
/// @return True if a firmware revision byte was received within 300 ms; false on timeout.
bool SerialKeyer::perform_winkeyer_init_locked(int fd) {
#if defined(_WIN32)
    (void)fd;
    return false;
#else
    // K1EL WinKeyer Admin command: Host Open (<0x00><0x02>) -> device responds with 1-byte firmware revision.
    const uint8_t open_cmd[2] = {0x00, 0x02};
    const ssize_t w = ::write(fd, open_cmd, sizeof(open_cmd));
    (void)w;

    const std::string resp = read_with_timeout(fd, 300, 4);
    if (!resp.empty()) {
        const unsigned int rev = static_cast<unsigned char>(resp[0]);
        char buf[48];
        std::snprintf(buf, sizeof(buf), "WinKeyer Host Mode (rev %u)", rev);
        firmware_banner_ = buf;
        return true;
    }
    last_error_ = "WinKeyer Host Mode (0x00 0x02) timed out waiting for revision byte";
    return false;
#endif
}

/// @brief Opens and configures a serial keyer using an explicit KeyerProfile, optionally enforcing protocol handshake.
/// @param device_path POSIX serial port path (e.g. `"/dev/cu.usbmodem101"`).
/// @param profile Hardware profile defining baud rate, stop bits, protocol, and DTR/RTS mapping.
/// @param require_handshake If true, aborts and closes the port when KiloCW/WinKeyer handshake fails.
/// @return True if the keyer is open and ready; false on error (details in `last_error()`).
bool SerialKeyer::open_with_profile(const std::string& device_path,
                                    const KeyerProfile& profile,
                                    bool require_handshake) {
    std::lock_guard<std::mutex> lock(mu_);
    last_error_.clear();
    firmware_banner_.clear();

#if defined(_WIN32)
    (void)device_path;
    (void)profile;
    (void)require_handshake;
    last_error_ = "Windows serial backend will be added in a future phase";
    return false;
#else
    // Close any previously open file descriptor before re-opening.
    if (fd_.load(std::memory_order_relaxed) >= 0) {
        const int old_fd = fd_.exchange(-1, std::memory_order_relaxed);
        ::close(old_fd);
    }

    if (device_path.empty()) {
        last_error_ = "Empty serial device path";
        return false;
    }

    // Open serial port non-blocking and without becoming the process's controlling terminal.
    const int fd = ::open(device_path.c_str(), O_RDWR | O_NOCTTY | O_NONBLOCK);
    if (fd < 0) {
        last_error_ = std::string("Failed to open ") + device_path + ": " + std::strerror(errno);
        return false;
    }

    // Apply baud rate, raw mode, and stop bits from profile.
    if (!configure_termios_locked(fd, profile.baud_rate, profile.stop_bits)) {
        ::close(fd);
        return false;
    }

    // Execute protocol-specific handshake and align backend_ enum with the chosen profile.
    if (profile.protocol == KeyerProtocol::KiloCwNative) {
        if (!perform_kilocw_handshake_locked(fd, profile) && require_handshake) {
            ::close(fd);
            return false;
        }
        backend_.store(KeyerBackend::KiloCwNative, std::memory_order_relaxed);
    } else if (profile.protocol == KeyerProtocol::WinKeyer) {
        if (!perform_winkeyer_init_locked(fd) && require_handshake) {
            ::close(fd);
            return false;
        }
        backend_.store(KeyerBackend::WinKeyer, std::memory_order_relaxed);
    } else {
        // Generic DTR/RTS/ASCII serial keyer requires no handshake; select backend from pin flags.
        firmware_banner_ = profile.display_name;
        if (profile.use_dtr_key && profile.use_rts_ptt) {
            backend_.store(KeyerBackend::SerialCombined, std::memory_order_relaxed);
        } else if (profile.use_dtr_key) {
            backend_.store(KeyerBackend::SerialDtr, std::memory_order_relaxed);
        } else if (profile.use_rts_ptt) {
            backend_.store(KeyerBackend::SerialRts, std::memory_order_relaxed);
        } else {
            backend_.store(KeyerBackend::SerialProtocol, std::memory_order_relaxed);
        }
    }

    // Commit connection metadata and remember last_known_* fields for self-healing auto-reconnect.
    device_path_ = device_path;
    last_known_device_path_ = device_path;
    active_profile_ = profile;
    last_known_profile_ = profile;
    had_connection_ = true;
    prev_echo_prefix_ = 0;
    pending_tx_echo_.clear();
    pending_paddle_echo_.clear();
    fd_.store(fd, std::memory_order_relaxed);
    last_key_down_ = false;
    ptt_active_ = false;

    // Ensure straight-key / PTT lines start safely key-UP so opening a port never keys the transmitter.
    if (profile.protocol == KeyerProtocol::WinKeyer) {
        const uint8_t key_up[2] = {0x11, 0x00};
        write_bytes_locked(key_up, sizeof(key_up));
    } else if (profile.protocol == KeyerProtocol::KiloCwNative) {
        write_command_locked("K0\n");
    } else {
        set_modem_line_locked(TIOCM_DTR, false);
        set_modem_line_locked(TIOCM_RTS, false);
        write_command_locked("K0\n");
    }
    return true;
#endif
}

/// @brief Opens a serial keyer using a synthetic profile derived from the current legacy `backend_` setting.
/// @param device_path POSIX serial port path.
/// @return True if opened successfully; false otherwise.
bool SerialKeyer::open(const std::string& device_path) {
    // Construct an ad-hoc KeyerProfile matching the previously configured KeyerBackend enum.
    KeyerProfile profile{};
    profile.id = "manual_serial";
    profile.display_name = "External USB Serial Keyer";
    profile.baud_rate = 115200;
    profile.stop_bits = 1;

    const KeyerBackend b = backend_.load(std::memory_order_relaxed);
    if (b == KeyerBackend::WinKeyer) {
        profile.protocol = KeyerProtocol::WinKeyer;
        profile.baud_rate = 1200;
        profile.stop_bits = 2;
        profile.display_name = "K1EL WinKeyer USB";
    } else if (b == KeyerBackend::KiloCwNative) {
        profile.protocol = KeyerProtocol::KiloCwNative;
        profile.display_name = "KiloCW Keyer (Native)";
        profile.has_integrated_trs_audio = true;
        profile.handshake_cmd = "ID?\n";
        profile.handshake_expect = "KILOCW";
    } else {
        profile.protocol = KeyerProtocol::SerialDtrRts;
        profile.use_dtr_key = (b == KeyerBackend::SerialDtr || b == KeyerBackend::SerialCombined);
        profile.use_rts_ptt = (b == KeyerBackend::SerialRts || b == KeyerBackend::SerialCombined);
    }

    // Manual open disables strict handshake gating so generic serial interfaces connect without blocking.
    return open_with_profile(device_path, profile, false);
}

/// @brief Safely de-asserts key/PTT lines, exits WinKeyer Host Mode if applicable, closes the FD, and clears state.
void SerialKeyer::close() {
    std::lock_guard<std::mutex> lock(mu_);
#if !defined(_WIN32)
    const int fd = fd_.load(std::memory_order_relaxed);
    if (fd >= 0) {
        if (active_profile_.protocol == KeyerProtocol::WinKeyer) {
            // Clear buffer (0x0A), Key Immediate Up (0x11 0x00), Admin Host Close (0x00 0x03).
            const uint8_t stop_and_close[5] = {0x0A, 0x11, 0x00, 0x00, 0x03};
            write_bytes_locked(stop_and_close, sizeof(stop_and_close));
        } else {
            // Drop DTR/RTS modem control lines and send ASCII abort command.
            set_modem_line_locked(TIOCM_DTR, false);
            set_modem_line_locked(TIOCM_RTS, false);
            write_command_locked("X\n");
        }
        fd_.store(-1, std::memory_order_relaxed);
        ::close(fd);
    }
#endif
    // Clear live connection state and suppress automatic reconnect after an intentional close.
    last_key_down_ = false;
    ptt_active_ = false;
    had_connection_ = false;
    prev_echo_prefix_ = 0;
    pending_tx_echo_.clear();
    pending_paddle_echo_.clear();
    device_path_.clear();
    firmware_banner_.clear();
    active_profile_ = KeyerProfile{};
}

/// @brief Asserts or clears a POSIX modem control signal (`TIOCM_DTR` or `TIOCM_RTS`) via `ioctl` (caller holds `mu_`).
/// @param bit Modem status bitmask (`TIOCM_DTR` or `TIOCM_RTS`).
/// @param high True to assert the line (`TIOCMBIS`); false to clear it (`TIOCMBIC`).
void SerialKeyer::set_modem_line_locked(int bit, bool high) {
#if !defined(_WIN32)
    const int fd = fd_.load(std::memory_order_relaxed);
    if (fd < 0) {
        return;
    }
    const unsigned long req = high ? static_cast<unsigned long>(TIOCMBIS)
                                   : static_cast<unsigned long>(TIOCMBIC);
    (void)::ioctl(fd, req, &bit);
#else
    (void)bit;
    (void)high;
#endif
}

/// @brief Writes raw protocol bytes to the open serial descriptor (caller holds `mu_`).
/// @param data Pointer to byte buffer.
/// @param len Number of bytes to transmit.
void SerialKeyer::write_bytes_locked(const void* data, size_t len) {
#if !defined(_WIN32)
    const int fd = fd_.load(std::memory_order_relaxed);
    if (fd < 0 || data == nullptr || len == 0) {
        return;
    }
    const ssize_t written = ::write(fd, data, len);
    (void)written;
#else
    (void)data;
    (void)len;
#endif
}

/// @brief Writes a NUL-terminated ASCII protocol command string to the serial port (caller holds `mu_`).
/// @param cmd NUL-terminated command string (e.g. `"K1\n"`, `"\x01WPM:20\n"`).
void SerialKeyer::write_command_locked(const char* cmd) {
    if (cmd == nullptr) {
        return;
    }
    write_bytes_locked(cmd, std::strlen(cmd));
}

/// @brief Asserts or releases the hardware Push-To-Talk (RTS) line when using a DTR/RTS keyer profile.
/// @param active True to assert PTT; false to release PTT.
void SerialKeyer::set_ptt(bool active) {
    // Fast lock-free exit when no serial port is open (frequently called from the audio render thread).
    if (fd_.load(std::memory_order_relaxed) < 0) {
        return;
    }
    std::lock_guard<std::mutex> lock(mu_);
    // Deduplicate unchanged PTT state to avoid redundant kernel ioctl syscalls.
    if (fd_.load(std::memory_order_relaxed) < 0 || active == ptt_active_) {
        return;
    }
    ptt_active_ = active;
#if !defined(_WIN32)
    if (active_profile_.protocol == KeyerProtocol::SerialDtrRts && active_profile_.use_rts_ptt) {
        set_modem_line_locked(TIOCM_RTS, active);
    }
#endif
}

/// @brief Drives the hardware CW key line up or down using the active protocol (KiloCW Native, WinKeyer, or DTR/RTS).
/// @param down True for key-down (carrier on); false for key-up (carrier off).
void SerialKeyer::set_key_down(bool down) {
    // Lock-free guard avoids mutex contention on the audio render thread when no hardware keyer is connected.
    if (fd_.load(std::memory_order_relaxed) < 0) {
        return;
    }
    std::lock_guard<std::mutex> lock(mu_);
    // Skip duplicate key state writes to minimize USB serial traffic.
    if (fd_.load(std::memory_order_relaxed) < 0 || down == last_key_down_) {
        return;
    }
    last_key_down_ = down;

#if !defined(_WIN32)
    switch (active_profile_.protocol) {
        case KeyerProtocol::KiloCwNative:
            // KiloCW Native straight-key command: K1 asserts optocoupler key-down, K0 releases.
            write_command_locked(down ? "K1\n" : "K0\n");
            break;

        case KeyerProtocol::WinKeyer: {
            // WinKeyer Key Immediate command: <0x11><0x01> key-down, <0x11><0x00> key-up.
            const uint8_t cmd[2] = {0x11, static_cast<uint8_t>(down ? 0x01 : 0x00)};
            write_bytes_locked(cmd, sizeof(cmd));
            break;
        }

        case KeyerProtocol::SerialDtrRts:
        default: {
            // Dispatch according to configured DTR/RTS/ASCII backend mode.
            const KeyerBackend mode = backend_.load(std::memory_order_relaxed);
            switch (mode) {
                case KeyerBackend::SerialDtr:
                    set_modem_line_locked(TIOCM_DTR, down);
                    break;
                case KeyerBackend::SerialRts:
                    set_modem_line_locked(TIOCM_RTS, down);
                    break;
                case KeyerBackend::SerialProtocol:
                    write_command_locked(down ? "K1\n" : "K0\n");
                    break;
                case KeyerBackend::SerialCombined:
                    // Combined mode keys DTR, engages RTS PTT automatically, and mirrors ASCII K1/K0 commands.
                    set_modem_line_locked(TIOCM_DTR, down);
                    if (active_profile_.use_rts_ptt) {
                        set_modem_line_locked(TIOCM_RTS, true);
                        ptt_active_ = true;
                    }
                    write_command_locked(down ? "K1\n" : "K0\n");
                    break;
                default:
                    break;
            }
            break;
        }
    }
#endif
}

/// @brief Synchronizes the transmit speed in WPM to the hardware keyer firmware (and caches it for reconnect).
/// @param wpm Desired transmit speed in WPM (clamped to `[kMinWpm, kMaxWpm]` and rounded to nearest integer).
void SerialKeyer::set_wpm(float wpm) {
    const float max_hw_wpm = (active_profile_.protocol == KeyerProtocol::KiloCwNative) ? 60.0f : kMaxWpm;
    const int rounded = static_cast<int>(std::clamp(wpm, kMinWpm, max_hw_wpm) + 0.5f);
    {
        std::lock_guard<std::mutex> lock(mu_);
        // Always cache last_wpm_ so an auto-reconnect restores the operator's chosen speed.
        last_wpm_ = static_cast<float>(rounded);
        if (fd_.load(std::memory_order_relaxed) < 0) {
            return;
        }
        if (active_profile_.protocol == KeyerProtocol::WinKeyer) {
            // WinKeyer Set WPM Speed command: <0x02><wpm_byte>.
            const uint8_t cmd[2] = {0x02, static_cast<uint8_t>(rounded)};
            write_bytes_locked(cmd, sizeof(cmd));
        } else if (active_profile_.protocol == KeyerProtocol::KiloCwNative) {
            // KiloCW Native SOH-framed WPM command.
            char buf[32];
            std::snprintf(buf, sizeof(buf), "\x01WPM:%d\n", rounded);
            write_command_locked(buf);
        } else if (backend_.load(std::memory_order_relaxed) == KeyerBackend::SerialProtocol ||
                   backend_.load(std::memory_order_relaxed) == KeyerBackend::SerialCombined) {
            // Legacy ASCII serial protocol speed command.
            char buf[32];
            std::snprintf(buf, sizeof(buf), "W%d\n", rounded);
            write_command_locked(buf);
        }
    }
}

/// @brief Synchronizes the hardware keyer sidetone pitch in Hz (and caches it for reconnect).
/// @param freq_hz Desired sidetone pitch in Hz (clamped to `[200, 1200]` Hz).
void SerialKeyer::set_sidetone_hz(float freq_hz) {
    const int hz = static_cast<int>(std::clamp(freq_hz, 200.0f, 1200.0f) + 0.5f);
    std::lock_guard<std::mutex> lock(mu_);
    last_sidetone_hz_ = static_cast<float>(hz);
    if (fd_.load(std::memory_order_relaxed) < 0) {
        return;
    }
    if (active_profile_.protocol == KeyerProtocol::KiloCwNative) {
        // KiloCW Native accepts exact Hz tone frequency via SOH-framed TONE command.
        char buf[32];
        std::snprintf(buf, sizeof(buf), "\x01TONE:%d\n", hz);
        write_command_locked(buf);
    } else if (active_profile_.protocol == KeyerProtocol::WinKeyer) {
        // Map continuous Hz to discrete K1EL WinKeyer sidetone divider codes (0x04 ~1000 Hz down to 0x08 ~500 Hz).
        uint8_t code = 0x05;
        if (hz >= 900) code = 0x04;
        else if (hz >= 730) code = 0x05;
        else if (hz >= 600) code = 0x06;
        else if (hz >= 520) code = 0x07;
        else code = 0x08;
        const uint8_t cmd[2] = {0x01, code};
        write_bytes_locked(cmd, sizeof(cmd));
    }
}

/// @brief Immediately aborts hardware keying, clears firmware buffers, and drops key-down and PTT lines.
void SerialKeyer::abort() {
    if (fd_.load(std::memory_order_relaxed) < 0) {
        return;
    }
    std::lock_guard<std::mutex> lock(mu_);
    last_key_down_ = false;
    ptt_active_ = false;
#if !defined(_WIN32)
    if (active_profile_.protocol == KeyerProtocol::WinKeyer) {
        // Clear Buffer (0x0A) + Key Immediate Up (0x11 0x00).
        const uint8_t cmd[3] = {0x0A, 0x11, 0x00};
        write_bytes_locked(cmd, sizeof(cmd));
    } else if (active_profile_.protocol == KeyerProtocol::KiloCwNative) {
        // Immediate single-byte hardware abort (0x18 CAN) for instant ISR stop + framed \x01ABORT\n.
        const uint8_t can = 0x18;
        write_bytes_locked(&can, 1);
        write_command_locked("\x01" "ABORT\n");
    } else {
        // Drop both DTR and RTS lines and emit both CAN (0x18) and ASCII abort ("X\n").
        set_modem_line_locked(TIOCM_DTR, false);
        set_modem_line_locked(TIOCM_RTS, false);
        const uint8_t can = 0x18;
        write_bytes_locked(&can, 1);
        write_command_locked("X\n");
    }
#endif
}

/// @brief Polls POSIX serial link health and attempts self-healing automatic reconnection if USB unplugged/dropped.
/// @return True if the keyer link is healthy or was successfully reconnected; false if disconnected.
bool SerialKeyer::check_health_and_reconnect() {
#if defined(_WIN32)
    return false;
#else
    std::string reconnect_path;
    KeyerProfile reconnect_profile{};
    bool need_reconnect = false;

    {
        std::lock_guard<std::mutex> lock(mu_);
        const int fd = fd_.load(std::memory_order_relaxed);
        if (fd >= 0) {
            // Check POSIX file descriptor health via non-blocking poll() for POLLERR/POLLHUP/POLLNVAL.
            pollfd pfd{};
            pfd.fd = fd;
            pfd.events = POLLIN;
            const int rc = ::poll(&pfd, 1, 0);
            bool dead = (rc < 0) || ((pfd.revents & (POLLERR | POLLHUP | POLLNVAL)) != 0);

            // For KiloCW Native USB-CDC links, probe writeability with a lightweight PING frame to catch silent USB resets.
            if (!dead && active_profile_.protocol == KeyerProtocol::KiloCwNative) {
                const char* ping = "\x01PING\n";
                const ssize_t w = ::write(fd, ping, std::strlen(ping));
                if (w < 0 && (errno == EIO || errno == ENXIO || errno == EPIPE || errno == EBADF)) {
                    dead = true;
                }
            }

            if (!dead) {
                return true;
            }

            // Tear down dead FD cleanly and stage parameters for lock-free reconnect attempt below.
            last_error_ = "USB keyer link dropped — attempting automatic reconnect";
            fd_.store(-1, std::memory_order_relaxed);
            ::close(fd);
            last_key_down_ = false;
            ptt_active_ = false;
            reconnect_path = last_known_device_path_;
            reconnect_profile = last_known_profile_;
            need_reconnect = !reconnect_path.empty();
        } else if (had_connection_ && !last_known_device_path_.empty()) {
            // Link previously dropped while had_connection_ stayed true; retry opening the remembered device.
            reconnect_path = last_known_device_path_;
            reconnect_profile = last_known_profile_;
            need_reconnect = true;
        }
    }

    if (!need_reconnect) {
        return false;
    }

    // Attempt reconnect outside the mutex (open_with_profile acquires mu_ itself), then restore cached WPM and tone.
    const bool req_hs = (reconnect_profile.protocol == KeyerProtocol::KiloCwNative ||
                         reconnect_profile.protocol == KeyerProtocol::WinKeyer);
    if (open_with_profile(reconnect_path, reconnect_profile, req_hs)) {
        set_wpm(last_wpm_);
        set_sidetone_hz(last_sidetone_hz_);
        return true;
    }
    return false;
#endif
}

/// @brief Non-blockingly reads from an open KiloCW Native serial port and demultiplexes `\x02` TX and `\x03` paddle echoes.
/// @note Caller must hold `mu_`.
void SerialKeyer::drain_serial_echoes_locked() {
#if !defined(_WIN32)
    const int fd = fd_.load(std::memory_order_relaxed);
    if (fd < 0 || active_profile_.protocol != KeyerProtocol::KiloCwNative) {
        return;
    }
    char buf[128];
    const ssize_t n = ::read(fd, buf, sizeof(buf));
    if (n > 0) {
        for (ssize_t i = 0; i < n; ++i) {
            const uint8_t b = static_cast<uint8_t>(buf[i]);
            if (prev_echo_prefix_ == 0x02) {
                pending_tx_echo_.push_back(static_cast<char>(b));
                prev_echo_prefix_ = 0;
            } else if (prev_echo_prefix_ == 0x03) {
                pending_paddle_echo_.push_back(static_cast<char>(b));
                prev_echo_prefix_ = 0;
            } else if (b == 0x02 || b == 0x03) {
                prev_echo_prefix_ = b;
            }
        }
    }
#endif
}

/// @brief Non-blockingly reads STX-framed (`0x02 <char>`) character-progress echo bytes from a KiloCW Native keyer.
/// @return String of characters echoed by the hardware firmware since the previous poll.
std::string SerialKeyer::poll_progress_echo() {
    if (fd_.load(std::memory_order_relaxed) < 0) {
        return {};
    }
    std::lock_guard<std::mutex> lock(mu_);
    drain_serial_echoes_locked();
    std::string echoed;
    echoed.swap(pending_tx_echo_);
    return echoed;
}

/// @brief Non-blockingly reads ETX-framed (`0x03 <char>`) locally hand-keyed paddle echo characters.
/// @return String of decoded physical paddle/straight-key characters received since the previous poll.
std::string SerialKeyer::poll_paddle_echo() {
    if (fd_.load(std::memory_order_relaxed) < 0) {
        return {};
    }
    std::lock_guard<std::mutex> lock(mu_);
    drain_serial_echoes_locked();
    std::string echoed;
    echoed.swap(pending_paddle_echo_);
    return echoed;
}

/// @brief Sends a single SOH-framed (`\x01<command>\n`) control command to a connected KiloCW Keyer Hub.
bool SerialKeyer::send_hub_control(const std::string& command) {
    if (command.empty() || fd_.load(std::memory_order_relaxed) < 0) {
        return false;
    }
    std::lock_guard<std::mutex> lock(mu_);
    if (fd_.load(std::memory_order_relaxed) < 0 ||
        active_profile_.protocol != KeyerProtocol::KiloCwNative) {
        return false;
    }
    std::string frame;
    frame.reserve(command.size() + 2);
    frame.push_back('\x01');
    frame.append(command);
    frame.push_back('\n');
    write_bytes_locked(frame.data(), frame.size());
    return true;
}

/// @brief Configures the connected ESP32-S3 KiloCW Keyer Hub operating mode, HID profile, paddle mode, swap, and buzzer.
bool SerialKeyer::configure_kilocw_hub(const std::string& usb_mode,
                                       const std::string& hid_profile,
                                       const std::string& paddle_mode,
                                       bool swap_paddles,
                                       bool buzzer_enabled) {
    if (fd_.load(std::memory_order_relaxed) < 0) {
        return false;
    }
    std::lock_guard<std::mutex> lock(mu_);
    if (fd_.load(std::memory_order_relaxed) < 0 ||
        active_profile_.protocol != KeyerProtocol::KiloCwNative) {
        return false;
    }
    auto send_cmd = [&](const std::string& payload) {
        if (payload.empty()) return;
        std::string frame;
        frame.reserve(payload.size() + 2);
        frame.push_back('\x01');
        frame.append(payload);
        frame.push_back('\n');
        write_bytes_locked(frame.data(), frame.size());
    };
    if (!hid_profile.empty()) send_cmd("HID:" + hid_profile);
    if (!paddle_mode.empty()) send_cmd("PADDLE:" + paddle_mode);
    send_cmd(std::string("SWAP:") + (swap_paddles ? "1" : "0"));
    send_cmd(std::string("BUZZER:") + (buzzer_enabled ? "1" : "0"));
    if (!usb_mode.empty()) send_cmd("MODE:" + usb_mode);
    return true;
}

}  // namespace kilocw::keyer
