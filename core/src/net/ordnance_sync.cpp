// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 John Durham (KD8UFZ)

#include "kilocw/net/ordnance_sync.hpp"

namespace kilocw::net {

void OrdnanceSyncClient::configure(const OrdnanceSyncConfig& config) {
    std::lock_guard<std::mutex> lock(mu_);
    config_ = config;
    if (!config_.enabled) {
        state_ = OrdnanceSyncState::Disabled;
        status_message_ = "Sync disabled";
        return;
    }
    if (config_.endpoint_url.empty()) {
        state_ = OrdnanceSyncState::Error;
        status_message_ = "Missing OrdnanceOS Team Node endpoint URL";
        return;
    }
    state_ = OrdnanceSyncState::ReadyStub;
    status_message_ = "Scaffold armed for " + config_.endpoint_url + " (transport stub)";
}

OrdnanceSyncConfig OrdnanceSyncClient::config() const {
    std::lock_guard<std::mutex> lock(mu_);
    return config_;
}

OrdnanceSyncState OrdnanceSyncClient::state() const {
    std::lock_guard<std::mutex> lock(mu_);
    return state_;
}

std::string OrdnanceSyncClient::status_message() const {
    std::lock_guard<std::mutex> lock(mu_);
    return status_message_;
}

bool OrdnanceSyncClient::test_connection() {
    std::lock_guard<std::mutex> lock(mu_);
    if (!config_.enabled) {
        state_ = OrdnanceSyncState::Disabled;
        status_message_ = "Enable OrdnanceOS sync to test node handoff";
        return false;
    }
    if (config_.endpoint_url.empty() || config_.node_callsign.empty()) {
        state_ = OrdnanceSyncState::Error;
        status_message_ = "Configure both Endpoint URL and Node Callsign";
        return false;
    }
    state_ = OrdnanceSyncState::ReadyStub;
    status_message_ = "OrdnanceOS node stub ready (" + config_.node_callsign + " -> " + config_.endpoint_url + ")";
    return true;
}

bool OrdnanceSyncClient::publish_qso(const QsoRecord& record) {
    std::lock_guard<std::mutex> lock(mu_);
    if (!config_.enabled || record.callsign.empty()) {
        return false;
    }
    ++queued_events_;
    state_ = OrdnanceSyncState::ReadyStub;
    status_message_ = "Queued QSO " + record.callsign + " for OrdnanceOS mesh sync (" +
                      std::to_string(queued_events_) + " pending)";
    return true;
}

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

uint64_t OrdnanceSyncClient::queued_events() const {
    std::lock_guard<std::mutex> lock(mu_);
    return queued_events_;
}

}  // namespace kilocw::net
