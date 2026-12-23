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
    /// @details Keeps appending across multiple lines inside the same single RX bubble regardless of
    /// short pauses; only opens a new `[HH:MMZ RX]` bubble when the previous bubble was TX, the
    /// transcript is empty, or the previous RX bubble ended with an end-of-turn ProSign (`K`, `KN`,
    /// `AR`, `SK`, `EE`, or custom operator-configured ProSigns).
    /// @param text Newly decoded Morse text chunk.
    /// @param freq_mhz Current operating frequency string in MHz (e.g. `"7.030"`).
    /// @param band Current amateur band designation (e.g. `"40m"`).
    void append_rx(const std::string& text,
                   const std::string& freq_mhz,
                   const std::string& band);

    /// @brief Configures the list of uppercase CW ProSigns/tokens that mark end-of-turn for RX bubbles.
    /// @param markers Token codes such as `{"K", "KN", "AR", "SK", "EE"}` (defaults restored if empty).
    void set_end_of_turn_prosigns(const std::vector<std::string>& markers);

    /// @brief Returns the active list of uppercase End-of-Turn ProSign tokens.
    std::vector<std::string> end_of_turn_prosigns() const;

    /// @brief Appends a single live keyed TX character onto the active TX bubble.
    /// @details Opens a fresh `[HH:MMZ TX]` bubble if the previous bubble was RX, the transcript is empty,
    /// or `begin_tx_turn()` was called to mark the start of a new queued transmission line.
    /// @param ch Transmitted ASCII character currently being keyed.
    /// @param freq_mhz Current operating frequency string in MHz.
    /// @param band Current amateur band designation.
    void append_tx_char(char ch,
                        const std::string& freq_mhz,
                        const std::string& band);

    /// @brief Marks a line boundary between queued TX lines; only closes the active TX bubble if
    ///        the previous line ended with a configured End-of-Turn ProSign (`EE`, `BK`, `K`, `KN`, `AR`, `SK`, or custom).
    void begin_tx_turn();

    /// @brief Closes the active RX bubble so the next incoming RX text opens a fresh bubble (e.g., on retune/SNAP).
    void begin_new_rx_turn();

    /// @brief Marks the current end of the transcript as the boundary starting the next QSO.
    /// @note Subsequent calls to `format_active_qso_notes()` will include only messages added after this point.
    void mark_qso_boundary();

    /// @brief Formats all chat bubbles accumulated since the last QSO boundary for ADIF 3.1.4 `<NOTES>`.
    /// @return Multi-line transcript snippet with UTC timestamps and RX/TX tags, or empty string if none exist.
    std::string format_active_qso_notes() const;

    /// @brief Hides all currently visible messages from the viewport without deleting underlying session history.
    void hide_visible_messages();

    /// @brief Clears all session messages and resets QSO boundary, viewport filter, and turn tracking.
    void clear();

    /// @brief Returns a thread-safe copy of all chat bubbles currently buffered in RAM.
    /// @return Vector of `ChatMessage` entries in chronological order.
    std::vector<ChatMessage> snapshot() const;

    /// @brief Returns only chat bubbles visible after the most recent viewport-only clear (`hide_visible_messages`).
    std::vector<ChatMessage> visible_snapshot() const;

    /// @brief Validates whether a decoded token matches an ITU amateur radio callsign (including portable `/P`, `/M`, `/QRP`, `/MM`).
    /// @param raw_token Raw token string from the RX chat stream.
    /// @return `true` if the token is a valid callsign and not a CW ProSign or common abbreviation.
    static bool is_valid_callsign(const std::string& raw_token);

    /// @brief Returns the number of chat bubbles currently stored in the session buffer.
    /// @return Current message count.
    size_t size() const;

private:
    /// @brief Formats the current UTC wall-clock time as `"HH:MMZ"`.
    /// @return Six-character UTC timestamp string.
    static std::string current_utc_hhmmz();

    /// @brief Checks whether @p token matches any configured End-of-Turn ProSign (caller holds `mu_`).
    bool is_end_of_turn_token_locked(const std::string& raw_token) const;

    /// @brief Mutex protecting all transcript state across RX DSP, TX audio, and UI threads.
    mutable std::mutex mu_;
    /// @brief Chronological buffer of session chat bubbles (bounded by `kMaxSessionMessages`).
    std::vector<ChatMessage> messages_;
    /// @brief Index into `messages_` denoting the start of the active unlogged QSO conversation.
    size_t qso_start_index_ = 0;
    /// @brief Monotonically increasing identifier generator for new `ChatMessage` entries.
    uint64_t next_id_ = 1;
    /// @brief Minimum `ChatMessage::id` shown in `visible_snapshot()` (advanced by viewport-only clear).
    uint64_t visible_start_id_ = 0;
    /// @brief When `true`, the next non-space TX character inserts a single space separator inside the same TX bubble.
    bool pending_tx_word_space_ = false;
    /// @brief When `true`, the previous TX bubble ended with an explicit End-of-Turn ProSign (`K`/`KN`/`AR`/`SK`/`EE`/`BK`).
    bool tx_turn_closed_ = false;
    /// @brief When `true`, the previous RX bubble ended with an explicit End-of-Turn ProSign (`K`/`KN`/`AR`/`SK`/`EE`/`BK`).
    bool rx_turn_closed_ = false;
    /// @brief Uppercase ProSign tokens that close an RX or TX conversational turn upon word-boundary completion.
    std::vector<std::string> end_of_turn_prosigns_{"K", "KN", "AR", "SK", "EE", "BK"};

    /// @brief Maximum number of chat bubbles retained in RAM before oldest entries are evicted.
    static constexpr size_t kMaxSessionMessages = 500;
};

}  // namespace kilocw::chat
