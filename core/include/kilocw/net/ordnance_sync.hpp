// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 John Durham (KD8UFZ)

#pragma once

#include <mutex>
#include <string>

#include "kilocw/types.hpp"

namespace kilocw::net {

enum class OrdnanceSyncState : int {
    Disabled = 0,
    ReadyStub = 1,
    Connected = 2,
    Error = 3,
};

struct OrdnanceSyncConfig {
    bool enabled = false;
    std::string endpoint_url = "https://ordnance.local:8443/api/v1/cw";
    std::string node_callsign;
    std::string team_channel = "CW-OPS";
};

// Scaffold interface for OrdnanceOS Team Node integration (mesh/TAK/shared logbook).
// Pure C++20 zero-dependency stub ready to bind to OrdnanceOS transport once finalized.
class OrdnanceSyncClient {
public:
    OrdnanceSyncClient() = default;
    virtual ~OrdnanceSyncClient() = default;

    virtual void configure(const OrdnanceSyncConfig& config);
    virtual OrdnanceSyncConfig config() const;

    virtual OrdnanceSyncState state() const;
    virtual std::string status_message() const;

    // Validates configuration and prepares stub payload handoff.
    virtual bool test_connection();

    // Hook invoked automatically when a QSO is logged (no-op when disabled; queues stub event when enabled).
    virtual bool publish_qso(const QsoRecord& record);

    // Hook for sharing decoded callsign/frequency spots with team nodes.
    virtual bool publish_spot(const std::string& callsign,
                              const std::string& freq_mhz,
                              float wpm,
                              float snr_db);

    virtual uint64_t queued_events() const;

private:
    mutable std::mutex mu_;
    OrdnanceSyncConfig config_{};
    OrdnanceSyncState state_ = OrdnanceSyncState::Disabled;
    std::string status_message_ = "Sync disabled";
    uint64_t queued_events_ = 0;
};

}  // namespace kilocw::net
