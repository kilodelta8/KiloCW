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

/// @brief Enumerates USB-serial TTY character devices present in /dev.
///
/// Uses non-throwing std::filesystem calls so missing or restricted /dev entries
/// never abort the host process. Matches standard Linux USB-UART (`ttyUSB*`) and
/// USB-CDC ACM (`ttyACM*`) naming prefixes and sorts results deterministically.
///
/// @return Sorted list of LinuxSerialPort descriptors (empty if none are found).
std::vector<LinuxSerialPort> list_serial_ports() {
    std::vector<LinuxSerialPort> ports;
    std::error_code ec;
    const std::filesystem::path dev_dir("/dev");

    // Guard against environments where /dev is unavailable or inaccessible
    if (!std::filesystem::exists(dev_dir, ec)) {
        return ports;
    }

    // Iterate over top-level entries in /dev and filter for USB serial / CDC ACM nodes
    for (const auto& entry : std::filesystem::directory_iterator(dev_dir, ec)) {
        const std::string name = entry.path().filename().string();
        // Match prefix "ttyUSB" (FTDI/CP210x/CH340) or "ttyACM" (ESP32-S3/RP2040 native USB CDC)
        if (name.rfind("ttyUSB", 0) == 0 || name.rfind("ttyACM", 0) == 0) {
            ports.push_back({entry.path().string(), name});
        }
    }

    // Sort ports lexicographically by full path so device ordering is stable across runs
    std::sort(ports.begin(), ports.end(),
              [](const LinuxSerialPort& a, const LinuxSerialPort& b) { return a.path < b.path; });
    return ports;
}

}  // namespace kilocw::linux_hal
