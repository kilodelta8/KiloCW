// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 John Durham (KD8UFZ)

#pragma once

#include <string>
#include <vector>

namespace kilocw::linux_hal {

struct LinuxSerialPort {
    std::string path;  // e.g. /dev/ttyUSB0 or /dev/ttyACM0
    std::string name;
};

// Scans /dev/ttyUSB* and /dev/ttyACM* for external USB straight-key controllers
// (ESP32-S3, RP2040, FTDI, CP210x, CH340).
std::vector<LinuxSerialPort> list_serial_ports();

}  // namespace kilocw::linux_hal
