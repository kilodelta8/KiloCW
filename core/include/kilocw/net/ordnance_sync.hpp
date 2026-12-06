//---------------------------------------------
// @file: core/include/kilocw/net/ordnance_sync.hpp
// @author: John Durham (KD8UFZ)
// @date: 2026-12-06
// @description: Zero-dependency OrdnanceOS team synchronization client scaffold for sharing QSO logs and CW spots across mesh/TAK nodes.
// @license: SPDX-License-Identifier: GPL-3.0-or-later
//---------------------------------------------

#pragma once

#include <mutex>
#include <string>

#include "kilocw/types.hpp"

namespace kilocw::net {

/// @brief Connection and readiness state of the OrdnanceOS team synchronization client.
enum class OrdnanceSyncState : int {
    /// @brief Team synchronization is administratively disabled.
    Disabled = 0,
    /// @brief Configuration validated and local stub queue is ready for transport binding.
    ReadyStub = 1,
    /// @brief Live transport link established with an OrdnanceOS team node.
    Connected = 2,
    /// @brief Configuration validation or transport handoff encountered an error.
    Error = 3,
};

/// @brief Endpoint and identity configuration for OrdnanceOS mesh/TAK team synchronization.
struct OrdnanceSyncConfig {
    /// @brief Master enable switch for team synchronization hooks.
    bool enabled = false;
    /// @brief Target OrdnanceOS HTTPS/REST API endpoint URL.
    std::string endpoint_url = "https://ordnance.local:8443/api/v1/cw";
    /// @brief Local station/node callsign identifying published QSOs and spots.
    std::string node_callsign;
    /// @brief Logical team channel or tactical net name (e.g., `"CW-OPS"`).
    std::string team_channel = "CW-OPS";
};

/// @brief Scaffold interface for OrdnanceOS Team Node integration (mesh/TAK/shared logbook).
/// @details Implemented as a pure C++20 zero-dependency thread-safe stub ready to subclass
/// or bind directly to the OrdnanceOS transport layer once finalized. All hooks safely no-op
/// when disabled and track queued stub payloads when enabled.
class OrdnanceSyncClient {
public:
    /// @brief Constructs a disabled OrdnanceOS sync client with default configuration.
    OrdnanceSyncClient() = default;

    /// @brief Virtual destructor allowing transport-backed subclasses to cleanly tear down links.
    virtual ~OrdnanceSyncClient() = default;

    /// @brief Applies a new `OrdnanceSyncConfig` and updates internal readiness state and status text.
    /// @param config Desired sync endpoint, callsign, team channel, and enable flag.
    virtual void configure(const OrdnanceSyncConfig& config);

    /// @brief Returns a thread-safe copy of the active `OrdnanceSyncConfig`.
    /// @return Current configuration struct.
    virtual OrdnanceSyncConfig config() const;

    /// @brief Returns the current synchronization lifecycle state.
    /// @return Active `OrdnanceSyncState`.
    virtual OrdnanceSyncState state() const;

    /// @brief Returns a human-readable status message describing connection readiness or errors.
    /// @return Status description string.
    virtual std::string status_message() const;

    /// @brief Validates the current configuration and tests or prepares the stub payload handoff.
    /// @return `true` if configuration is valid and ready/connected; `false` on validation or link error.
    virtual bool test_connection();

    /// @brief Hook invoked automatically when a QSO is logged to publish it to team nodes.
    /// @details Safely returns `false` as a no-op when sync is disabled; increments `queued_events_`
    /// in stub mode when enabled.
    /// @param record Newly committed `QsoRecord`.
    /// @return `true` if queued/published for sync; `false` when disabled or invalid.
    virtual bool publish_qso(const QsoRecord& record);

    /// @brief Hook for sharing decoded callsign and frequency spots with OrdnanceOS team nodes.
    /// @param callsign Decoded station callsign.
    /// @param freq_mhz Operating frequency in megahertz (e.g., `"7.030"`).
    /// @param wpm Estimated sender Morse speed in WPM.
    /// @param snr_db Measured signal-to-noise ratio in decibels.
    /// @return `true` if queued/published for sync; `false` when disabled or invalid.
    virtual bool publish_spot(const std::string& callsign,
                              const std::string& freq_mhz,
                              float wpm,
                              float snr_db);

    /// @brief Returns the total number of QSO and spot events queued by this client.
    /// @return Cumulative queued event count.
    virtual uint64_t queued_events() const;

private:
    /// @brief Mutex guarding configuration, state, status message, and queued event counter.
    mutable std::mutex mu_;
    /// @brief Active OrdnanceOS sync configuration.
    OrdnanceSyncConfig config_{};
    /// @brief Current synchronization state.
    OrdnanceSyncState state_ = OrdnanceSyncState::Disabled;
    /// @brief Human-readable diagnostic status string displayed in Settings UI.
    std::string status_message_ = "Sync disabled";
    /// @brief Counter of QSO and spot payloads queued since startup.
    uint64_t queued_events_ = 0;
};

}  // namespace kilocw::net
