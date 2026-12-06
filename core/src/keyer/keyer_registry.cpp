//---------------------------------------------
// @file: core/src/keyer/keyer_registry.cpp
// @author: John Durham (KD8UFZ)
// @date: 2026-12-06
// @description: Built-in hardware USB/serial CW keyer profile registry with prioritized VID/PID and descriptor matching.
// @license: SPDX-License-Identifier: GPL-3.0-or-later
//---------------------------------------------

#include "kilocw/keyer/keyer_registry.hpp"

#include <algorithm>
#include <cctype>

namespace kilocw::keyer {

namespace {

/// @brief Converts an ASCII string to lowercase for case-insensitive USB descriptor matching.
/// @param s Input string taken by value for in-place lowercasing.
/// @return Lowercase copy of @p s.
std::string to_lower(std::string s) {
    // Cast to unsigned char before std::tolower to avoid signed-char undefined behavior.
    for (char& c : s) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return s;
}

/// @brief Performs a case-insensitive substring search.
/// @param haystack Full string to search within (e.g. USB product name or device path).
/// @param needle Substring hint to search for.
/// @return True if @p needle is non-empty and appears anywhere inside @p haystack ignoring ASCII case.
bool contains_ci(const std::string& haystack, const std::string& needle) {
    // Treat empty hints as non-matching so generic wildcard profiles never match accidentally.
    if (needle.empty()) {
        return false;
    }
    return to_lower(haystack).find(to_lower(needle)) != std::string::npos;
}

}  // namespace

/// @brief Constructs the KeyerProfileRegistry pre-populated with supported native and third-party keyer profiles.
KeyerProfileRegistry::KeyerProfileRegistry() {
    // 1. Proprietary KiloCW Hardware Keyer Hub (Seeed XIAO ESP32-S3 + 3.5mm TRS-to-USB Audio Hub).
    // Uses 115200 8N1 serial framing, SOH-prefixed ID probe ("\x01ID?\n"), and integrated USB audio hint.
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

    // 2. K1EL WinKeyer USB / WKUSB-AF / WKmini (FTDI FT232R USB-UART bridge).
    // K1EL WinKeyer protocol mandates 1200 baud, 8 data bits, no parity, 2 stop bits (1200 8N2).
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

    // 3. K1EL WinKeyer clone / WKmini using WCH CH340 USB-serial chip (1200 8N2).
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

    // 4. Digirig Mobile / Lite USB-Serial DTR/RTS Keyer (Silicon Labs CP210x) + paired USB PnP sound card.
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

    // 5. Generic USB-Serial DTR/RTS Optocoupler Keyer Cable (CP210x / FTDI / CH340 / RP2040 / ESP32).
    // Zero VID/PID and empty hint prevent auto-connect false positives; selected explicitly by the operator.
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

/// @brief Looks up a registered keyer profile by its unique string identifier.
/// @param id Profile ID (e.g. `"kilocw_native"`, `"digirig_dtr_rts"`).
/// @return Matching KeyerProfile copy, or `std::nullopt` if not found.
std::optional<KeyerProfile> KeyerProfileRegistry::find_by_id(const std::string& id) const {
    // Linear scan over the small profile list (< 10 entries).
    for (const auto& p : profiles_) {
        if (p.id == id) {
            return p;
        }
    }
    return std::nullopt;
}

/// @brief Matches an enumerated USB serial device to the highest-priority registered KeyerProfile.
/// @param vid USB Vendor ID (0 if unavailable).
/// @param pid USB Product ID (0 if unavailable).
/// @param product_name OS USB product description string.
/// @param port_path Serial device node path (e.g. `"/dev/cu.usbmodem..."`).
/// @return Best-matching KeyerProfile, or `std::nullopt` if no built-in or custom profile matches.
std::optional<KeyerProfile> KeyerProfileRegistry::match_usb_device(
    uint16_t vid,
    uint16_t pid,
    const std::string& product_name,
    const std::string& port_path) const {
    // Priority 1: Proprietary KiloCW Keyer Hub by exact VID/PID, Espressif ESP32-S3 VID, or descriptor banner.
    if ((vid == kKiloCwVid && pid == kKiloCwPid) ||
        vid == kEspressifVid ||
        contains_ci(product_name, "kilocw") ||
        contains_ci(product_name, "kd8ufz") ||
        contains_ci(port_path, "kilocw")) {
        return find_by_id("kilocw_native");
    }

    // Priority 2: Explicit product-name or port-name substring match (e.g., "WinKeyer", "Digirig")
    // takes precedence over generic USB-UART bridge VID/PIDs shared across unrelated devices.
    for (const auto& p : profiles_) {
        if (!p.port_name_hint.empty() &&
            (contains_ci(product_name, p.port_name_hint) || contains_ci(port_path, p.port_name_hint))) {
            return p;
        }
    }

    // Priority 3: Exact USB VID/PID match against registered 3rd-party profiles (ignores 0/0 wildcard profiles).
    if (vid != 0 && pid != 0) {
        for (const auto& p : profiles_) {
            if (p.usb_vid == vid && p.usb_pid == pid) {
                return p;
            }
        }
    }

    // Device does not match any known CW keyer profile.
    return std::nullopt;
}

/// @brief Registers a new keyer profile or replaces an existing profile with the same `id`.
/// @param profile Profile definition to add or update (ignored if `profile.id` is empty).
void KeyerProfileRegistry::register_profile(KeyerProfile profile) {
    // Reject profiles lacking an identifier key.
    if (profile.id.empty()) {
        return;
    }
    // Upsert by profile ID so callers can override built-in defaults or append custom hardware.
    auto it = std::find_if(profiles_.begin(), profiles_.end(),
                           [&](const KeyerProfile& p) { return p.id == profile.id; });
    if (it != profiles_.end()) {
        *it = std::move(profile);
    } else {
        profiles_.push_back(std::move(profile));
    }
}

}  // namespace kilocw::keyer
