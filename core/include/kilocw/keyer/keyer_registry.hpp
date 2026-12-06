// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 John Durham (KD8UFZ)

#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "kilocw/types.hpp"

namespace kilocw::keyer {

// Declarative profile describing a supported USB hardware keyer.
// Adding a new 3rd-party keyer only requires appending one entry to the registry table.
struct KeyerProfile {
    std::string id;
    std::string display_name;
    KeyerProtocol protocol = KeyerProtocol::SerialDtrRts;
    int baud_rate = 115200;
    int stop_bits = 1;                 // 1 for 8N1, 2 for K1EL WinKeyer (1200 8N2)
    uint16_t usb_vid = 0;              // 0 = wildcard / match by name or manual select
    uint16_t usb_pid = 0;
    std::string port_name_hint;        // optional case-insensitive substring hint
    std::string handshake_cmd;         // optional ASCII probe (e.g., "ID?\n")
    std::string handshake_expect;      // expected response prefix (e.g., "KILOCW")
    bool use_dtr_key = true;
    bool use_rts_ptt = false;
    bool has_integrated_trs_audio = false;
    std::string paired_audio_hint;     // substring hint for auto-pairing USB audio device
};

class KeyerProfileRegistry {
public:
    KeyerProfileRegistry();

    const std::vector<KeyerProfile>& profiles() const noexcept { return profiles_; }

    // Look up a profile by ID (e.g., "kilocw_native", "k1el_winkeyer", "generic_dtr_rts").
    std::optional<KeyerProfile> find_by_id(const std::string& id) const;

    // Match an attached USB serial device by VID/PID and/or device/product name.
    // Proprietary KiloCW Hardware Keyer always takes top priority.
    std::optional<KeyerProfile> match_usb_device(uint16_t vid,
                                                 uint16_t pid,
                                                 const std::string& product_name,
                                                 const std::string& port_path) const;

    // Register a custom user/OEM keyer profile at runtime.
    void register_profile(KeyerProfile profile);

    // Canonical proprietary KiloCW USB VID/PID (pid.codes 0x1209:0x4B43) & Espressif ESP32-S3 VID (0x303A)
    static constexpr uint16_t kKiloCwVid = 0x1209;
    static constexpr uint16_t kKiloCwPid = 0x4B43;
    static constexpr uint16_t kEspressifVid = 0x303A;

private:
    std::vector<KeyerProfile> profiles_;
};

}  // namespace kilocw::keyer
