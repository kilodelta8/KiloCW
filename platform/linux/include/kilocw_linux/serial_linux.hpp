//---------------------------------------------
// @file: platform/linux/include/kilocw_linux/serial_linux.hpp
// @author: John Durham (KD8UFZ)
// @date: 2026-12-06
// @description: Linux POSIX USB serial port enumeration interface for external hardware CW keyers.
// @license: SPDX-License-Identifier: GPL-3.0-or-later
//---------------------------------------------
// Copyright (c) 2026 John Durham (KD8UFZ)

#pragma once

#include <string>
#include <vector>

namespace kilocw::linux_hal {

/// @struct LinuxSerialPort
/// @brief Represents a discovered Linux character device node for a USB serial keyer.
struct LinuxSerialPort {
    std::string path;  ///< Full filesystem device path (e.g. "/dev/ttyUSB0" or "/dev/ttyACM0").
    std::string name;  ///< Base device filename within /dev (e.g. "ttyUSB0" or "ttyACM0").
};

/// @brief Scans /dev for USB-serial devices (/dev/ttyUSB* and /dev/ttyACM*) matching
///        external CW keyer controllers (ESP32-S3, RP2040, FTDI, CP210x, CH340).
/// @return Lexicographically sorted vector of discovered LinuxSerialPort entries.
std::vector<LinuxSerialPort> list_serial_ports();

}  // namespace kilocw::linux_hal
