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
/// @brief Discovered Linux USB serial device node.
struct LinuxSerialPort {
    std::string path;  ///< Full device path (e.g. "/dev/ttyUSB0", "/dev/ttyACM0").
    std::string name;  ///< Basename under /dev (e.g. "ttyUSB0", "ttyACM0").
};

/// @brief Scans /dev for USB serial keyer ports (/dev/ttyUSB* and /dev/ttyACM*).
/// @return Lexicographically sorted list of discovered serial ports.
std::vector<LinuxSerialPort> list_serial_ports();

}  // namespace kilocw::linux_hal
