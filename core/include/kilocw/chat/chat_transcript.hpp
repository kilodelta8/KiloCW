// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 John Durham (KD8UFZ)

#pragma once

#include <chrono>
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

#include "kilocw/types.hpp"

namespace kilocw::chat {

// Ephemeral, RAM-only chat-room transcript buffer for the active session.
// Never persisted as raw chat history on exit; only linked QSO snippets are
// embedded into ADIF 3.1.4 <NOTES> when a QSO is explicitly committed.
class ChatTranscript {
public:
    ChatTranscript() = default;

    // Append live decoded RX text onto the active RX bubble (starts a new bubble
    // after a pause timeout or if the previous bubble was TX).
    void append_rx(const std::string& text,
                   const std::string& freq_mhz,
                   const std::string& band);

    // Append live keyed TX character onto the active TX bubble (starts a new bubble
    // if the previous bubble was RX or a new TX turn began).
    void append_tx_char(char ch,
                        const std::string& freq_mhz,
                        const std::string& band);

    // Force next TX character to open a fresh [HH:MMZ TX] bubble (e.g., new FIFO line).
    void begin_tx_turn();

    // Mark the current transcript position as the start of the next QSO.
    void mark_qso_boundary();

    // Format all chat lines accumulated since the last QSO boundary for ADIF <NOTES>.
    std::string format_active_qso_notes() const;

    // Clear all session messages (e.g., user Clear button or shutdown wipe).
    void clear();

    std::vector<ChatMessage> snapshot() const;
    size_t size() const;

private:
    static std::string current_utc_hhmmz();

    mutable std::mutex mu_;
    std::vector<ChatMessage> messages_;
    size_t qso_start_index_ = 0;
    uint64_t next_id_ = 1;
    bool force_new_tx_bubble_ = false;
    std::chrono::steady_clock::time_point last_rx_time_{};
    bool has_rx_time_ = false;

    static constexpr double kRxPauseSplitSeconds = 4.5;
    static constexpr size_t kMaxSessionMessages = 500;
};

}  // namespace kilocw::chat
