//---------------------------------------------
// @file: platform/linux/src/serial_linux.cpp
// @author: John Durham (KD8UFZ)
// @date: 2026-12-06
// @description: Linux /dev filesystem scanner for USB CDC and USB-UART hardware CW keyer ports.
// @license: SPDX-License-Identifier: GPL-3.0-or-later
//---------------------------------------------
// Copyright (c) 2026 John Durham (KD8UFZ)

#include "kilocw_linux/serial_linux.hpp"

#include <algorithm>
#include <filesystem>

namespace kilocw::linux_hal {

/// @brief Enumerates USB-serial TTY devices in /dev.
///
/// Uses error_code overloads so restricted or missing /dev entries never throw.
///
/// @return Sorted list of LinuxSerialPort descriptors.
std::vector<LinuxSerialPort> list_serial_ports() {
    std::vector<LinuxSerialPort> ports;
    std::error_code ec;
    const std::filesystem::path dev_dir("/dev");

    if (!std::filesystem::exists(dev_dir, ec)) {
        return ports;
    }

    for (const auto& entry : std::filesystem::directory_iterator(dev_dir, ec)) {
        const std::string name = entry.path().filename().string();
        // ttyUSB* = FTDI/CP210x/CH340 bridges; ttyACM* = native USB CDC (ESP32-S3, RP2040).
        if (name.rfind("ttyUSB", 0) == 0 || name.rfind("ttyACM", 0) == 0) {
            ports.push_back({entry.path().string(), name});
        }
    }

    std::sort(ports.begin(), ports.end(),
              [](const LinuxSerialPort& a, const LinuxSerialPort& b) { return a.path < b.path; });
    return ports;
}

}  // namespace kilocw::linux_hal
