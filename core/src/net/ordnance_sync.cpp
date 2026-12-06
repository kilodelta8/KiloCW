//---------------------------------------------
// @file: core/src/net/ordnance_sync.cpp
// @author: John Durham (KD8UFZ)
// @date: 2026-12-06
// @description: Thread-safe OrdnanceOS team mesh synchronization client scaffold for QSO and CW spot publishing.
// @license: SPDX-License-Identifier: GPL-3.0-or-later
//---------------------------------------------

#include "kilocw/net/ordnance_sync.hpp"

namespace kilocw::net {

/// @brief Updates OrdnanceOS sync configuration and recomputes client readiness state.
/// @param config Desired OrdnanceSyncConfig (enabled toggle, endpoint URL, callsign, team channel).
void OrdnanceSyncClient::configure(const OrdnanceSyncConfig& config) {
    // Guard shared config, state, and status message accessed by UI, logger, and network threads.
    std::lock_guard<std::mutex> lock(mu_);
    config_ = config;
    if (!config_.enabled) {
        // Explicit opt-out resets state cleanly to Disabled.
        state_ = OrdnanceSyncState::Disabled;
        status_message_ = "Sync disabled";
        return;
    }
    if (config_.endpoint_url.empty()) {
        // Reject enabled configuration lacking a target mesh node endpoint URL.
        state_ = OrdnanceSyncState::Error;
        status_message_ = "Missing OrdnanceOS Team Node endpoint URL";
        return;
    }
    // Configuration is structurally valid; mark scaffold armed (transport implementation pending).
    state_ = OrdnanceSyncState::ReadyStub;
    status_message_ = "Scaffold armed for " + config_.endpoint_url + " (transport stub)";
}

/// @brief Returns a thread-safe copy of the active OrdnanceOS sync configuration.
/// @return Current OrdnanceSyncConfig struct.
OrdnanceSyncConfig OrdnanceSyncClient::config() const {
    std::lock_guard<std::mutex> lock(mu_);
    return config_;
}

/// @brief Returns the current OrdnanceOS synchronization state machine value.
/// @return Current OrdnanceSyncState enumerator.
OrdnanceSyncState OrdnanceSyncClient::state() const {
    std::lock_guard<std::mutex> lock(mu_);
    return state_;
}

/// @brief Returns the latest human-readable OrdnanceOS synchronization status string.
/// @return Status description suitable for UI display.
std::string OrdnanceSyncClient::status_message() const {
    std::lock_guard<std::mutex> lock(mu_);
    return status_message_;
}

/// @brief Validates sync settings and verifies readiness for node handoff (transport stub check).
/// @return True if enabled and both endpoint URL and node callsign are configured; false otherwise.
bool OrdnanceSyncClient::test_connection() {
    std::lock_guard<std::mutex> lock(mu_);
    if (!config_.enabled) {
        state_ = OrdnanceSyncState::Disabled;
        status_message_ = "Enable OrdnanceOS sync to test node handoff";
        return false;
    }
    // Both an endpoint URL and an operator callsign are required to identify the transmitting node.
    if (config_.endpoint_url.empty() || config_.node_callsign.empty()) {
        state_ = OrdnanceSyncState::Error;
        status_message_ = "Configure both Endpoint URL and Node Callsign";
        return false;
    }
    state_ = OrdnanceSyncState::ReadyStub;
    status_message_ = "OrdnanceOS node stub ready (" + config_.node_callsign + " -> " + config_.endpoint_url + ")";
    return true;
}

/// @brief Enqueues a newly logged QSO record for asynchronous OrdnanceOS mesh replication.
/// @param record Committed QsoRecord containing at minimum a non-empty callsign.
/// @return True if sync is enabled and the event was queued; false if disabled or callsign is empty.
bool OrdnanceSyncClient::publish_qso(const QsoRecord& record) {
    std::lock_guard<std::mutex> lock(mu_);
    // Ignore publish requests while sync is disabled or when record lacks a callsign.
    if (!config_.enabled || record.callsign.empty()) {
        return false;
    }
    // Increment pending outbound counter and update diagnostic status string.
    ++queued_events_;
    state_ = OrdnanceSyncState::ReadyStub;
    status_message_ = "Queued QSO " + record.callsign + " for OrdnanceOS mesh sync (" +
                      std::to_string(queued_events_) + " pending)";
    return true;
}

/// @brief Enqueues a decoded CW band spot for OrdnanceOS team mesh sharing.
/// @param callsign Spotted station callsign.
/// @param freq_mhz Operating frequency string in MHz.
/// @param wpm Estimated CW speed in WPM (reserved for future transport payload).
/// @param snr_db Measured SNR in dB (reserved for future transport payload).
/// @return True if sync is enabled and the spot was queued; false if disabled or callsign is empty.
bool OrdnanceSyncClient::publish_spot(const std::string& callsign,
                                      const std::string& freq_mhz,
                                      float /*wpm*/,
                                      float /*snr_db*/) {
    std::lock_guard<std::mutex> lock(mu_);
    if (!config_.enabled || callsign.empty()) {
        return false;
    }
    ++queued_events_;
    status_message_ = "Queued spot " + callsign + " @ " + freq_mhz + " MHz (stub)";
    return true;
}

/// @brief Returns the total number of QSO and spot events queued for outbound sync.
/// @return Queued outbound event count.
uint64_t OrdnanceSyncClient::queued_events() const {
    std::lock_guard<std::mutex> lock(mu_);
    return queued_events_;
}

}  // namespace kilocw::net
