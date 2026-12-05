// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 John Durham (KD8UFZ)

#include "kilocw/keyer/serial_keyer.hpp"

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstring>

#if !defined(_WIN32)
#include <fcntl.h>
#include <sys/ioctl.h>
#include <termios.h>
#include <unistd.h>
#endif

namespace kilocw::keyer {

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

std::string SerialKeyer::last_error() const {
    std::lock_guard<std::mutex> lock(mu_);
    return last_error_;
}

bool SerialKeyer::open(const std::string& device_path) {
    std::lock_guard<std::mutex> lock(mu_);
    last_error_.clear();

#if defined(_WIN32)
    (void)device_path;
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

    termios tty{};
    if (::tcgetattr(fd, &tty) != 0) {
        last_error_ = std::string("tcgetattr failed: ") + std::strerror(errno);
        ::close(fd);
        return false;
    }

    ::cfmakeraw(&tty);
    ::cfsetispeed(&tty, B115200);
    ::cfsetospeed(&tty, B115200);

    tty.c_cflag &= ~static_cast<tcflag_t>(PARENB | CSTOPB | CRTSCTS);
    tty.c_cflag |= static_cast<tcflag_t>(CS8 | CLOCAL | CREAD);
    tty.c_cc[VMIN] = 0;
    tty.c_cc[VTIME] = 0;

    if (::tcsetattr(fd, TCSANOW, &tty) != 0) {
        last_error_ = std::string("tcsetattr failed: ") + std::strerror(errno);
        ::close(fd);
        return false;
    }

    device_path_ = device_path;
    fd_.store(fd, std::memory_order_relaxed);
    last_key_down_ = false;

    // Ensure transceiver straight-key line starts safely key-UP
    set_modem_line_locked(TIOCM_DTR, false);
    set_modem_line_locked(TIOCM_RTS, false);
    write_command_locked("K0\n");
    return true;
#endif
}

void SerialKeyer::close() {
    std::lock_guard<std::mutex> lock(mu_);
#if !defined(_WIN32)
    const int fd = fd_.load(std::memory_order_relaxed);
    if (fd >= 0) {
        set_modem_line_locked(TIOCM_DTR, false);
        set_modem_line_locked(TIOCM_RTS, false);
        write_command_locked("X\n");
        fd_.store(-1, std::memory_order_relaxed);
        ::close(fd);
    }
#endif
    last_key_down_ = false;
    device_path_.clear();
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

void SerialKeyer::write_command_locked(const char* cmd) {
#if !defined(_WIN32)
    const int fd = fd_.load(std::memory_order_relaxed);
    if (fd < 0 || cmd == nullptr) {
        return;
    }
    const size_t len = std::strlen(cmd);
    const ssize_t written = ::write(fd, cmd, len);
    (void)written;
#else
    (void)cmd;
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
            set_modem_line_locked(TIOCM_RTS, down);
            write_command_locked(down ? "K1\n" : "K0\n");
            break;
        case KeyerBackend::SidetoneOnly:
            break;
    }
#endif
}

void SerialKeyer::set_wpm(float wpm) {
    if (fd_.load(std::memory_order_relaxed) < 0) {
        return;
    }
    std::lock_guard<std::mutex> lock(mu_);
    const KeyerBackend mode = backend_.load(std::memory_order_relaxed);
    if (mode == KeyerBackend::SerialProtocol || mode == KeyerBackend::SerialCombined) {
        char buf[32];
        const int rounded = static_cast<int>(std::clamp(wpm, kMinWpm, kMaxWpm) + 0.5f);
        std::snprintf(buf, sizeof(buf), "W%d\n", rounded);
        write_command_locked(buf);
    }
}

void SerialKeyer::abort() {
    if (fd_.load(std::memory_order_relaxed) < 0) {
        return;
    }
    std::lock_guard<std::mutex> lock(mu_);
    last_key_down_ = false;
#if !defined(_WIN32)
    set_modem_line_locked(TIOCM_DTR, false);
    set_modem_line_locked(TIOCM_RTS, false);
    write_command_locked("X\n");
#endif
}

}  // namespace kilocw::keyer
