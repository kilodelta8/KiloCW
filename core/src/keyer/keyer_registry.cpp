// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 John Durham (KD8UFZ)

#include "kilocw/keyer/keyer_registry.hpp"

#include <algorithm>
#include <cctype>

namespace kilocw::keyer {

namespace {

std::string to_lower(std::string s) {
    for (char& c : s) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return s;
}

bool contains_ci(const std::string& haystack, const std::string& needle) {
    if (needle.empty()) {
        return false;
    }
    return to_lower(haystack).find(to_lower(needle)) != std::string::npos;
}

}  // namespace

KeyerProfileRegistry::KeyerProfileRegistry() {
    // 1. Proprietary KiloCW Hardware Keyer Hub (Seeed XIAO ESP32-S3 + 3.5mm TRS-to-USB Audio Hub)
    profiles_.push_back(KeyerProfile{
        "kilocw_native",
        "KiloCW Keyer Hub (ESP32-S3 TRS-USB)",
        KeyerProtocol::KiloCwNative,
        115200,
        1,
        kKiloCwVid,
        kKiloCwPid,
        "kilocw",
        "\x01ID?\n",
        "KILOCW",
        false,
        false,
        true,
        "KiloCW",
    });

    // 2. K1EL WinKeyer USB / WKUSB-AF / WKmini (FTDI FT232R)
    profiles_.push_back(KeyerProfile{
        "k1el_winkeyer_ftdi",
        "K1EL WinKeyer USB / WKmini (FTDI)",
        KeyerProtocol::WinKeyer,
        1200,
        2,
        0x0403,
        0x6001,
        "winkeyer",
        "",
        "",
        false,
        false,
        false,
        "USB Audio",
    });

    // 3. K1EL WinKeyer clone / WKmini (CH340)
    profiles_.push_back(KeyerProfile{
        "k1el_winkeyer_ch340",
        "K1EL WinKeyer Compatible (CH340)",
        KeyerProtocol::WinKeyer,
        1200,
        2,
        0x1A86,
        0x7523,
        "winkeyer",
        "",
        "",
        false,
        false,
        false,
        "USB Audio",
    });

    // 4. Digirig Mobile / Lite USB-Serial DTR/RTS Keyer + Paired USB Audio
    profiles_.push_back(KeyerProfile{
        "digirig_dtr_rts",
        "Digirig USB Keyer (DTR Key / RTS PTT)",
        KeyerProtocol::SerialDtrRts,
        115200,
        1,
        0x10C4,
        0xEA60,
        "digirig",
        "",
        "",
        true,
        true,
        false,
        "USB PnP Sound",
    });

    // 5. Generic USB-Serial DTR/RTS Optocoupler Keyer Cable (CP210x / FTDI / CH340 / RP2040 / ESP32)
    profiles_.push_back(KeyerProfile{
        "generic_dtr_rts",
        "Generic USB-Serial Keyer (DTR Key / RTS PTT)",
        KeyerProtocol::SerialDtrRts,
        115200,
        1,
        0,
        0,
        "",
        "",
        "",
        true,
        true,
        false,
        "USB",
    });
}

std::optional<KeyerProfile> KeyerProfileRegistry::find_by_id(const std::string& id) const {
    for (const auto& p : profiles_) {
        if (p.id == id) {
            return p;
        }
    }
    return std::nullopt;
}

std::optional<KeyerProfile> KeyerProfileRegistry::match_usb_device(
    uint16_t vid,
    uint16_t pid,
    const std::string& product_name,
    const std::string& port_path) const {
    // Priority 1: Proprietary KiloCW Keyer Hub by exact VID/PID, Espressif ESP32-S3 VID, or descriptor banner
    if ((vid == kKiloCwVid && pid == kKiloCwPid) ||
        vid == kEspressifVid ||
        contains_ci(product_name, "kilocw") ||
        contains_ci(product_name, "kd8ufz") ||
        contains_ci(port_path, "kilocw")) {
        return find_by_id("kilocw_native");
    }

    // Priority 2: Explicit product-name match (e.g., "WinKeyer", "Digirig")
    for (const auto& p : profiles_) {
        if (!p.port_name_hint.empty() &&
            (contains_ci(product_name, p.port_name_hint) || contains_ci(port_path, p.port_name_hint))) {
            return p;
        }
    }

    // Priority 3: Exact USB VID/PID match against registered 3rd-party profiles
    if (vid != 0 && pid != 0) {
        for (const auto& p : profiles_) {
            if (p.usb_vid == vid && p.usb_pid == pid) {
                return p;
            }
        }
    }

    return std::nullopt;
}

void KeyerProfileRegistry::register_profile(KeyerProfile profile) {
    if (profile.id.empty()) {
        return;
    }
    auto it = std::find_if(profiles_.begin(), profiles_.end(),
                           [&](const KeyerProfile& p) { return p.id == profile.id; });
    if (it != profiles_.end()) {
        *it = std::move(profile);
    } else {
        profiles_.push_back(std::move(profile));
    }
}

}  // namespace kilocw::keyer
