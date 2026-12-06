// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 John Durham (KD8UFZ)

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

std::string read_with_timeout(int fd, int timeout_ms, size_t max_bytes) {
    std::string out;
    out.reserve(max_bytes);
    pollfd pfd{};
    pfd.fd = fd;
    pfd.events = POLLIN;

    int remaining_ms = timeout_ms;
    while (remaining_ms > 0 && out.size() < max_bytes) {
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
        if (out.find('\n') != std::string::npos) {
            break;
        }
        remaining_ms = 40;  // short follow-up window for rest of line
    }
    return out;
}
#endif

}  // namespace

SerialKeyer::~SerialKeyer() {
    close();
}

void SerialKeyer::set_backend(KeyerBackend backend) {
    backend_.store(backend, std::memory_order_relaxed);
}

std::string SerialKeyer::device_path() const {
    std::lock_guard<std::mutex> lock(mu_);
    return device_path_;
}

std::string SerialKeyer::firmware_banner() const {
    std::lock_guard<std::mutex> lock(mu_);
    return firmware_banner_;
}

std::string SerialKeyer::last_error() const {
    std::lock_guard<std::mutex> lock(mu_);
    return last_error_;
}

KeyerProfile SerialKeyer::active_profile() const {
    std::lock_guard<std::mutex> lock(mu_);
    return active_profile_;
}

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

    ::cfmakeraw(&tty);
    const speed_t spd = baud_to_speed(baud_rate);
    ::cfsetispeed(&tty, spd);
    ::cfsetospeed(&tty, spd);

    tty.c_cflag &= ~static_cast<tcflag_t>(PARENB | CSTOPB | CRTSCTS);
    tty.c_cflag |= static_cast<tcflag_t>(CS8 | CLOCAL | CREAD);
    if (stop_bits == 2) {
        tty.c_cflag |= static_cast<tcflag_t>(CSTOPB);
    }
    tty.c_cc[VMIN] = 0;
    tty.c_cc[VTIME] = 0;

    if (::tcsetattr(fd, TCSANOW, &tty) != 0) {
        last_error_ = std::string("tcsetattr failed: ") + std::strerror(errno);
        return false;
    }
    ::tcflush(fd, TCIOFLUSH);
    return true;
#endif
}

bool SerialKeyer::perform_kilocw_handshake_locked(int fd, const KeyerProfile& profile) {
#if defined(_WIN32)
    (void)fd;
    (void)profile;
    return false;
#else
    const std::string probe = profile.handshake_cmd.empty() ? std::string("\x01ID?\n") : profile.handshake_cmd;
    const ssize_t w = ::write(fd, probe.data(), probe.size());
    (void)w;
    const std::string resp = read_with_timeout(fd, 250, 96);
    if (!resp.empty()) {
        std::string trimmed = resp;
        while (!trimmed.empty() && (trimmed.back() == '\r' || trimmed.back() == '\n' || trimmed.back() == ' ')) {
            trimmed.pop_back();
        }
        firmware_banner_ = trimmed;
        if (profile.handshake_expect.empty() ||
            trimmed.find(profile.handshake_expect) != std::string::npos) {
            return true;
        }
    }
    last_error_ = "KiloCW hardware handshake (\\x01ID?) did not return expected KILOCW banner";
    return false;
#endif
}

bool SerialKeyer::perform_winkeyer_init_locked(int fd) {
#if defined(_WIN32)
    (void)fd;
    return false;
#else
    // K1EL WinKeyer Host Mode Open: <0x00><0x02> -> expects firmware revision byte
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
    if (fd_.load(std::memory_order_relaxed) >= 0) {
        const int old_fd = fd_.exchange(-1, std::memory_order_relaxed);
        ::close(old_fd);
    }

    if (device_path.empty()) {
        last_error_ = "Empty serial device path";
        return false;
    }

    const int fd = ::open(device_path.c_str(), O_RDWR | O_NOCTTY | O_NONBLOCK);
    if (fd < 0) {
        last_error_ = std::string("Failed to open ") + device_path + ": " + std::strerror(errno);
        return false;
    }

    if (!configure_termios_locked(fd, profile.baud_rate, profile.stop_bits)) {
        ::close(fd);
        return false;
    }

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

    device_path_ = device_path;
    last_known_device_path_ = device_path;
    active_profile_ = profile;
    last_known_profile_ = profile;
    had_connection_ = true;
    prev_echo_marker_ = false;
    fd_.store(fd, std::memory_order_relaxed);
    last_key_down_ = false;
    ptt_active_ = false;

    // Ensure straight-key / PTT lines start safely key-UP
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

bool SerialKeyer::open(const std::string& device_path) {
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

    // Manual open allows connecting generic serial interfaces without blocking on firmware probe
    return open_with_profile(device_path, profile, false);
}

void SerialKeyer::close() {
    std::lock_guard<std::mutex> lock(mu_);
#if !defined(_WIN32)
    const int fd = fd_.load(std::memory_order_relaxed);
    if (fd >= 0) {
        if (active_profile_.protocol == KeyerProtocol::WinKeyer) {
            const uint8_t stop_and_close[5] = {0x0A, 0x11, 0x00, 0x00, 0x03};
            write_bytes_locked(stop_and_close, sizeof(stop_and_close));
        } else {
            set_modem_line_locked(TIOCM_DTR, false);
            set_modem_line_locked(TIOCM_RTS, false);
            write_command_locked("X\n");
        }
        fd_.store(-1, std::memory_order_relaxed);
        ::close(fd);
    }
#endif
    last_key_down_ = false;
    ptt_active_ = false;
    had_connection_ = false;
    prev_echo_marker_ = false;
    device_path_.clear();
    firmware_banner_.clear();
    active_profile_ = KeyerProfile{};
}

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

void SerialKeyer::write_command_locked(const char* cmd) {
    if (cmd == nullptr) {
        return;
    }
    write_bytes_locked(cmd, std::strlen(cmd));
}

void SerialKeyer::set_ptt(bool active) {
    if (fd_.load(std::memory_order_relaxed) < 0) {
        return;
    }
    std::lock_guard<std::mutex> lock(mu_);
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

void SerialKeyer::set_key_down(bool down) {
    if (fd_.load(std::memory_order_relaxed) < 0) {
        return;
    }
    std::lock_guard<std::mutex> lock(mu_);
    if (fd_.load(std::memory_order_relaxed) < 0 || down == last_key_down_) {
        return;
    }
    last_key_down_ = down;

#if !defined(_WIN32)
    switch (active_profile_.protocol) {
        case KeyerProtocol::KiloCwNative:
            write_command_locked(down ? "K1\n" : "K0\n");
            break;

        case KeyerProtocol::WinKeyer: {
            // WinKeyer Key Immediate: <0x11><0x01> key-down, <0x11><0x00> key-up
            const uint8_t cmd[2] = {0x11, static_cast<uint8_t>(down ? 0x01 : 0x00)};
            write_bytes_locked(cmd, sizeof(cmd));
            break;
        }

        case KeyerProtocol::SerialDtrRts:
        default: {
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

void SerialKeyer::set_wpm(float wpm) {
    const int rounded = static_cast<int>(std::clamp(wpm, kMinWpm, kMaxWpm) + 0.5f);
    {
        std::lock_guard<std::mutex> lock(mu_);
        last_wpm_ = static_cast<float>(rounded);
        if (fd_.load(std::memory_order_relaxed) < 0) {
            return;
        }
        if (active_profile_.protocol == KeyerProtocol::WinKeyer) {
            const uint8_t cmd[2] = {0x02, static_cast<uint8_t>(rounded)};
            write_bytes_locked(cmd, sizeof(cmd));
        } else if (active_profile_.protocol == KeyerProtocol::KiloCwNative) {
            char buf[32];
            std::snprintf(buf, sizeof(buf), "\x01WPM:%d\n", rounded);
            write_command_locked(buf);
        } else if (backend_.load(std::memory_order_relaxed) == KeyerBackend::SerialProtocol ||
                   backend_.load(std::memory_order_relaxed) == KeyerBackend::SerialCombined) {
            char buf[32];
            std::snprintf(buf, sizeof(buf), "W%d\n", rounded);
            write_command_locked(buf);
        }
    }
}

void SerialKeyer::set_sidetone_hz(float freq_hz) {
    const int hz = static_cast<int>(std::clamp(freq_hz, 200.0f, 1200.0f) + 0.5f);
    std::lock_guard<std::mutex> lock(mu_);
    last_sidetone_hz_ = static_cast<float>(hz);
    if (fd_.load(std::memory_order_relaxed) < 0) {
        return;
    }
    if (active_profile_.protocol == KeyerProtocol::KiloCwNative) {
        char buf[32];
        std::snprintf(buf, sizeof(buf), "\x01TONE:%d\n", hz);
        write_command_locked(buf);
    } else if (active_profile_.protocol == KeyerProtocol::WinKeyer) {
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

void SerialKeyer::abort() {
    if (fd_.load(std::memory_order_relaxed) < 0) {
        return;
    }
    std::lock_guard<std::mutex> lock(mu_);
    last_key_down_ = false;
    ptt_active_ = false;
#if !defined(_WIN32)
    if (active_profile_.protocol == KeyerProtocol::WinKeyer) {
        // Clear Buffer (0x0A) + Key Immediate Up (0x11 0x00)
        const uint8_t cmd[3] = {0x0A, 0x11, 0x00};
        write_bytes_locked(cmd, sizeof(cmd));
    } else if (active_profile_.protocol == KeyerProtocol::KiloCwNative) {
        // Immediate single-byte hardware abort (0x18 CAN) + framed \x01ABORT\n
        const uint8_t can = 0x18;
        write_bytes_locked(&can, 1);
        write_command_locked("\x01" "ABORT\n");
    } else {
        set_modem_line_locked(TIOCM_DTR, false);
        set_modem_line_locked(TIOCM_RTS, false);
        const uint8_t can = 0x18;
        write_bytes_locked(&can, 1);
        write_command_locked("X\n");
    }
#endif
}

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
            // Check POSIX file descriptor health via poll() for POLLERR/POLLHUP/POLLNVAL
            pollfd pfd{};
            pfd.fd = fd;
            pfd.events = POLLIN;
            const int rc = ::poll(&pfd, 1, 0);
            bool dead = (rc < 0) || ((pfd.revents & (POLLERR | POLLHUP | POLLNVAL)) != 0);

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

            // Tear down dead FD cleanly and prepare self-healing reconnect
            last_error_ = "USB keyer link dropped — attempting automatic reconnect";
            fd_.store(-1, std::memory_order_relaxed);
            ::close(fd);
            last_key_down_ = false;
            ptt_active_ = false;
            reconnect_path = last_known_device_path_;
            reconnect_profile = last_known_profile_;
            need_reconnect = !reconnect_path.empty();
        } else if (had_connection_ && !last_known_device_path_.empty()) {
            reconnect_path = last_known_device_path_;
            reconnect_profile = last_known_profile_;
            need_reconnect = true;
        }
    }

    if (!need_reconnect) {
        return false;
    }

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

std::string SerialKeyer::poll_progress_echo() {
    std::string echoed;
#if !defined(_WIN32)
    if (fd_.load(std::memory_order_relaxed) < 0) {
        return echoed;
    }
    std::lock_guard<std::mutex> lock(mu_);
    const int fd = fd_.load(std::memory_order_relaxed);
    if (fd < 0 || active_profile_.protocol != KeyerProtocol::KiloCwNative) {
        return echoed;
    }
    char buf[64];
    const ssize_t n = ::read(fd, buf, sizeof(buf));
    if (n > 0) {
        for (ssize_t i = 0; i < n; ++i) {
            const unsigned char b = static_cast<unsigned char>(buf[i]);
            if (prev_echo_marker_) {
                echoed.push_back(static_cast<char>(b));
                prev_echo_marker_ = false;
            } else if (b == 0x02) {
                prev_echo_marker_ = true;
            }
        }
    }
#endif
    return echoed;
}

}  // namespace kilocw::keyer
