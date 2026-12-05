// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 John Durham (KD8UFZ)

#include "kilocw_linux/serial_linux.hpp"

#include <algorithm>
#include <filesystem>

namespace kilocw::linux_hal {

std::vector<LinuxSerialPort> list_serial_ports() {
    std::vector<LinuxSerialPort> ports;
    std::error_code ec;
    const std::filesystem::path dev_dir("/dev");
    if (!std::filesystem::exists(dev_dir, ec)) {
        return ports;
    }

    for (const auto& entry : std::filesystem::directory_iterator(dev_dir, ec)) {
        const std::string name = entry.path().filename().string();
        if (name.rfind("ttyUSB", 0) == 0 || name.rfind("ttyACM", 0) == 0) {
            ports.push_back({entry.path().string(), name});
        }
    }

    std::sort(ports.begin(), ports.end(),
              [](const LinuxSerialPort& a, const LinuxSerialPort& b) { return a.path < b.path; });
    return ports;
}

}  // namespace kilocw::linux_hal
