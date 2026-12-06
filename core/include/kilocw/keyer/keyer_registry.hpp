//---------------------------------------------
// @file: core/include/kilocw/keyer/keyer_registry.hpp
// @author: John Durham (KD8UFZ)
// @date: 2026-12-06
// @description: Declarative USB hardware keyer profile definitions and VID/PID/name matching registry.
// @license: SPDX-License-Identifier: GPL-3.0-or-later
//---------------------------------------------

#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "kilocw/types.hpp"

namespace kilocw::keyer {

/// @brief Declarative profile describing a supported USB hardware CW keyer interface.
/// @details Captures serial framing, USB VID/PID matching criteria, optional handshake probes,
/// modem line wiring, and paired USB audio hints. Adding support for a new third-party keyer
/// only requires registering one `KeyerProfile` entry in `KeyerProfileRegistry`.
struct KeyerProfile {
    /// @brief Unique machine-readable profile identifier (e.g., `"kilocw_native"`, `"k1el_winkeyer"`).
    std::string id;
    /// @brief Human-readable hardware name shown in device pickers and status banners.
    std::string display_name;
    /// @brief Wire protocol family implemented by this hardware keyer.
    KeyerProtocol protocol = KeyerProtocol::SerialDtrRts;
    /// @brief Serial port baud rate in bits per second (e.g., 115200 for KiloCW, 1200 for WinKeyer).
    int baud_rate = 115200;
    /// @brief Number of serial stop bits (`1` for 8N1, `2` for K1EL WinKeyer 1200 8N2).
    int stop_bits = 1;                 // 1 for 8N1, 2 for K1EL WinKeyer (1200 8N2)
    /// @brief USB Vendor ID for automatic matching (`0` acts as a wildcard / manual match).
    uint16_t usb_vid = 0;              // 0 = wildcard / match by name or manual select
    /// @brief USB Product ID for automatic matching (`0` acts as a wildcard).
    uint16_t usb_pid = 0;
    /// @brief Optional case-insensitive substring matched against product name or serial port path.
    std::string port_name_hint;        // optional case-insensitive substring hint
    /// @brief Optional ASCII probe string transmitted during handshake (e.g., `"ID?\n"`).
    std::string handshake_cmd;         // optional ASCII probe (e.g., "ID?\n")
    /// @brief Expected prefix in the firmware handshake response (e.g., `"KILOCW"`).
    std::string handshake_expect;      // expected response prefix (e.g., "KILOCW")
    /// @brief True if RS-232/USB-serial DTR controls straight-key output on this hardware.
    bool use_dtr_key = true;
    /// @brief True if RS-232/USB-serial RTS asserts transmitter PTT on this hardware.
    bool use_rts_ptt = false;
    /// @brief True if the keyer integrates a paired 3.5 mm TRS-to-USB audio codec.
    bool has_integrated_trs_audio = false;
    /// @brief Case-insensitive substring hint used to auto-pair the matching USB audio capture device.
    std::string paired_audio_hint;     // substring hint for auto-pairing USB audio device
};

/// @brief Registry of built-in and runtime-registered USB hardware keyer profiles.
/// @details Provides deterministic lookup by profile ID and prioritized USB device matching
/// where the proprietary KiloCW Hardware Keyer always receives top priority over generic adapters.
class KeyerProfileRegistry {
public:
    /// @brief Initializes the registry with all built-in supported keyer profiles.
    KeyerProfileRegistry();

    /// @brief Returns a read-only view of all registered keyer profiles in priority order.
    /// @return Const reference to the internal profile table.
    const std::vector<KeyerProfile>& profiles() const noexcept { return profiles_; }

    /// @brief Looks up a keyer profile by its unique string identifier.
    /// @param id Profile identifier (e.g., `"kilocw_native"`, `"k1el_winkeyer"`, `"generic_dtr_rts"`).
    /// @return Matching `KeyerProfile` if found, or `std::nullopt` otherwise.
    std::optional<KeyerProfile> find_by_id(const std::string& id) const;

    /// @brief Matches an attached USB serial device against registered profiles by VID/PID, product name, or port path.
    /// @note Proprietary KiloCW Hardware Keyer profiles always take top priority over generic serial adapters.
    /// @param vid Attached USB device Vendor ID.
    /// @param pid Attached USB device Product ID.
    /// @param product_name USB product descriptor string reported by the OS.
    /// @param port_path OS serial device node path (e.g., `"/dev/cu.usbmodem..."` or `"/dev/ttyACM0"`).
    /// @return Best-matching `KeyerProfile` if recognized, or `std::nullopt` if unmatched.
    std::optional<KeyerProfile> match_usb_device(uint16_t vid,
                                                 uint16_t pid,
                                                 const std::string& product_name,
                                                 const std::string& port_path) const;

    /// @brief Registers or replaces a custom user/OEM keyer profile at runtime.
    /// @param profile Declarative keyer profile to add to the registry.
    void register_profile(KeyerProfile profile);

    /// @brief Canonical proprietary KiloCW USB Vendor ID (pid.codes `0x1209`).
    static constexpr uint16_t kKiloCwVid = 0x1209;
    /// @brief Canonical proprietary KiloCW USB Product ID (`0x4B43`, ASCII `"KC"`).
    static constexpr uint16_t kKiloCwPid = 0x4B43;
    /// @brief Espressif Systems ESP32-S3 native USB Vendor ID (`0x303A`) used on KiloCW dev boards.
    static constexpr uint16_t kEspressifVid = 0x303A;

private:
    /// @brief Priority-ordered collection of built-in and custom `KeyerProfile` entries.
    std::vector<KeyerProfile> profiles_;
};

}  // namespace kilocw::keyer
