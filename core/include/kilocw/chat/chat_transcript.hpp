//---------------------------------------------
// @file: core/include/kilocw/chat/chat_transcript.hpp
// @author: John Durham (KD8UFZ)
// @date: 2026-12-06
// @description: Thread-safe ephemeral RAM-only RX/TX chat-room transcript buffer with automatic bubble segmentation and ADIF <NOTES> formatting.
// @license: SPDX-License-Identifier: GPL-3.0-or-later
//---------------------------------------------

#pragma once

#include <chrono>
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

#include "kilocw/types.hpp"

namespace kilocw::chat {

/// @brief Ephemeral, RAM-only chat-room transcript buffer for the active operating session.
/// @details Groups live decoded RX text and keyed TX characters into timestamped conversational
/// bubbles (`ChatMessage`). Raw chat history is intentionally never persisted on application exit;
/// only the slice accumulated since the previous QSO boundary is formatted into ADIF 3.1.4 `<NOTES>`
/// when the operator explicitly commits a QSO record.
class ChatTranscript {
public:
    /// @brief Constructs an empty session chat transcript.
    ChatTranscript() = default;

    /// @brief Appends live decoded RX text onto the active RX bubble.
    /// @details Automatically opens a new `[HH:MMZ RX]` bubble if the previous bubble was TX,
    /// the transcript is empty, or more than `kRxPauseSplitSeconds` have elapsed since the prior RX chunk.
    /// @param text Newly decoded Morse text chunk.
    /// @param freq_mhz Current operating frequency string in MHz (e.g. `"7.030"`).
    /// @param band Current amateur band designation (e.g. `"40m"`).
    void append_rx(const std::string& text,
                   const std::string& freq_mhz,
                   const std::string& band);

    /// @brief Appends a single live keyed TX character onto the active TX bubble.
    /// @details Opens a fresh `[HH:MMZ TX]` bubble if the previous bubble was RX, the transcript is empty,
    /// or `begin_tx_turn()` was called to mark the start of a new queued transmission line.
    /// @param ch Transmitted ASCII character currently being keyed.
    /// @param freq_mhz Current operating frequency string in MHz.
    /// @param band Current amateur band designation.
    void append_tx_char(char ch,
                        const std::string& freq_mhz,
                        const std::string& band);

    /// @brief Forces the next TX character to open a fresh `[HH:MMZ TX]` bubble (e.g., for a new FIFO line).
    void begin_tx_turn();

    /// @brief Marks the current end of the transcript as the boundary starting the next QSO.
    /// @note Subsequent calls to `format_active_qso_notes()` will include only messages added after this point.
    void mark_qso_boundary();

    /// @brief Formats all chat bubbles accumulated since the last QSO boundary for ADIF 3.1.4 `<NOTES>`.
    /// @return Multi-line transcript snippet with UTC timestamps and RX/TX tags, or empty string if none exist.
    std::string format_active_qso_notes() const;

    /// @brief Clears all session messages and resets QSO boundary and RX pause tracking.
    void clear();

    /// @brief Returns a thread-safe copy of all chat bubbles currently buffered in RAM.
    /// @return Vector of `ChatMessage` entries in chronological order.
    std::vector<ChatMessage> snapshot() const;

    /// @brief Returns the number of chat bubbles currently stored in the session buffer.
    /// @return Current message count.
    size_t size() const;

private:
    /// @brief Formats the current UTC wall-clock time as `"HH:MMZ"`.
    /// @return Six-character UTC timestamp string.
    static std::string current_utc_hhmmz();

    /// @brief Mutex protecting all transcript state across RX DSP, TX audio, and UI threads.
    mutable std::mutex mu_;
    /// @brief Chronological buffer of session chat bubbles (bounded by `kMaxSessionMessages`).
    std::vector<ChatMessage> messages_;
    /// @brief Index into `messages_` denoting the start of the active unlogged QSO conversation.
    size_t qso_start_index_ = 0;
    /// @brief Monotonically increasing identifier generator for new `ChatMessage` entries.
    uint64_t next_id_ = 1;
    /// @brief When `true`, the next `append_tx_char()` starts a new TX bubble instead of appending.
    bool force_new_tx_bubble_ = false;
    /// @brief Steady-clock timestamp of the most recent RX append for silence-based bubble splitting.
    std::chrono::steady_clock::time_point last_rx_time_{};
    /// @brief Indicates whether `last_rx_time_` holds a valid prior RX timestamp.
    bool has_rx_time_ = false;

    /// @brief Quiet interval in seconds after which incoming RX text splits into a new chat bubble.
    static constexpr double kRxPauseSplitSeconds = 4.5;
    /// @brief Maximum number of chat bubbles retained in RAM before oldest entries are evicted.
    static constexpr size_t kMaxSessionMessages = 500;
};

}  // namespace kilocw::chat
