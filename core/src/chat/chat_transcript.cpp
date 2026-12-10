//---------------------------------------------
// @file: core/src/chat/chat_transcript.cpp
// @author: John Durham (KD8UFZ)
// @date: 2026-12-06
// @description: Thread-safe RX/TX CW chat transcript buffer with bubble grouping and ADIF notes formatting.
// @license: SPDX-License-Identifier: GPL-3.0-or-later
//---------------------------------------------

#include "kilocw/chat/chat_transcript.hpp"

#include <cctype>
#include <cstdio>
#include <ctime>
#include <sstream>

namespace kilocw::chat {

namespace {

/// @brief Strips optional angle-bracket ProSign wrappers (e.g. `<AR>` -> `AR`) and uppercases ASCII.
std::string normalize_prosign_token(const std::string& raw) {
    size_t s = 0;
    size_t e = raw.size();
    while (s < e && (raw[s] == '<' || raw[s] == '[' || raw[s] == '(' || raw[s] == ' ')) {
        ++s;
    }
    while (e > s && (raw[e - 1] == '>' || raw[e - 1] == ']' || raw[e - 1] == ')' || raw[e - 1] == ' ' || raw[e - 1] == '.' || raw[e - 1] == ',')) {
        --e;
    }
    std::string out;
    out.reserve(e - s);
    for (size_t i = s; i < e; ++i) {
        out.push_back(static_cast<char>(std::toupper(static_cast<unsigned char>(raw[i]))));
    }
    return out;
}

}  // namespace

/// @brief Formats the current UTC wall-clock time as `"HH:MMZ"` for chat bubble timestamps.
/// @return UTC timestamp string in 24-hour Zulu format (e.g. `"21:05Z"`).
std::string ChatTranscript::current_utc_hhmmz() {
    const std::time_t now = std::time(nullptr);
    std::tm utc{};
#if defined(_WIN32)
    if (gmtime_s(&utc, &now) != 0) {
        utc = std::tm{};
    }
#else
    gmtime_r(&now, &utc);
#endif
    char buf[64];
    std::snprintf(buf, sizeof(buf), "%02d:%02dZ", utc.tm_hour, utc.tm_min);
    return std::string(buf);
}

/// @brief Configures the uppercase CW ProSigns/tokens that mark end-of-turn for RX chat bubbles.
void ChatTranscript::set_end_of_turn_prosigns(const std::vector<std::string>& markers) {
    std::lock_guard<std::mutex> lock(mu_);
    end_of_turn_prosigns_.clear();
    for (const auto& m : markers) {
        const std::string clean = normalize_prosign_token(m);
        if (!clean.empty()) {
            end_of_turn_prosigns_.push_back(clean);
        }
    }
    if (end_of_turn_prosigns_.empty()) {
        end_of_turn_prosigns_ = {"K", "KN", "AR", "SK", "EE"};
    }
}

/// @brief Returns a copy of the configured End-of-Turn ProSign tokens.
std::vector<std::string> ChatTranscript::end_of_turn_prosigns() const {
    std::lock_guard<std::mutex> lock(mu_);
    return end_of_turn_prosigns_;
}

/// @brief Returns true if @p raw_token matches any configured End-of-Turn ProSign (caller holds `mu_`).
bool ChatTranscript::is_end_of_turn_token_locked(const std::string& raw_token) const {
    const std::string norm = normalize_prosign_token(raw_token);
    if (norm.empty()) {
        return false;
    }
    for (const auto& m : end_of_turn_prosigns_) {
        if (norm == m) {
            return true;
        }
    }
    return false;
}

/// @brief Appends decoded RX text to the active RX turn bubble, splitting only on TX switch or End-of-Turn ProSign.
/// @param text Newly decoded Morse character(s) or word spaces from the RX pipeline.
/// @param freq_mhz Active operating frequency string in MHz attached to newly opened bubbles.
/// @param band Active amateur band label attached to newly opened bubbles.
void ChatTranscript::append_rx(const std::string& text,
                               const std::string& freq_mhz,
                               const std::string& band) {
    if (text.empty()) {
        return;
    }

    std::lock_guard<std::mutex> lock(mu_);

    // Process character-by-character so multi-word chunks containing an End-of-Turn ProSign
    // (e.g. "CQ DE KD8UFZ K  W1AW DE K7RAT") split cleanly right after the turn marker.
    for (char ch : text) {
        const bool is_space = (ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n');
        const bool need_new = messages_.empty() ||
                              (messages_.back().direction != ChatDirection::Rx) ||
                              rx_turn_closed_;

        if (need_new) {
            if (is_space) {
                continue;
            }
            ChatMessage msg{};
            msg.id = next_id_++;
            msg.direction = ChatDirection::Rx;
            msg.utc_time = current_utc_hhmmz();
            msg.text.push_back(ch);
            msg.freq_mhz = freq_mhz;
            msg.band = band;
            messages_.push_back(std::move(msg));
            rx_turn_closed_ = false;
            if (messages_.size() > kMaxSessionMessages) {
                messages_.erase(messages_.begin());
                if (qso_start_index_ > 0) {
                    --qso_start_index_;
                }
            }
        } else {
            auto& cur = messages_.back().text;
            cur.push_back(ch);
            // When whitespace completes a word token, check if that completed token is an End-of-Turn ProSign.
            if (is_space && cur.size() >= 2) {
                size_t end = cur.size() - 1;
                while (end > 0 && std::isspace(static_cast<unsigned char>(cur[end - 1]))) {
                    --end;
                }
                size_t start = end;
                while (start > 0 && !std::isspace(static_cast<unsigned char>(cur[start - 1]))) {
                    --start;
                }
                if (end > start) {
                    const std::string last_token = cur.substr(start, end - start);
                    if (is_end_of_turn_token_locked(last_token)) {
                        rx_turn_closed_ = true;
                    }
                }
            }
        }
    }
}

/// @brief Marks the beginning of a new operator transmission so the next TX character opens a fresh bubble.
void ChatTranscript::begin_tx_turn() {
    std::lock_guard<std::mutex> lock(mu_);
    force_new_tx_bubble_ = true;
}

/// @brief Appends a single transmitted CW character to the transcript as it is keyed on the air.
/// @param ch Transmitted ASCII character reported by the TX keyer callback.
/// @param freq_mhz Active operating frequency string in MHz for newly opened TX bubbles.
/// @param band Active amateur band label for newly opened TX bubbles.
void ChatTranscript::append_tx_char(char ch,
                                    const std::string& freq_mhz,
                                    const std::string& band) {
    if (ch == '\0' || ch == '\r' || ch == '\n') {
        return;
    }

    std::lock_guard<std::mutex> lock(mu_);
    const bool start_new = messages_.empty() ||
                           (messages_.back().direction != ChatDirection::Tx) ||
                           force_new_tx_bubble_;

    if (start_new) {
        if (ch == ' ') {
            return;
        }
        ChatMessage msg{};
        msg.id = next_id_++;
        msg.direction = ChatDirection::Tx;
        msg.utc_time = current_utc_hhmmz();
        msg.text.push_back(ch);
        msg.freq_mhz = freq_mhz;
        msg.band = band;
        messages_.push_back(std::move(msg));
        force_new_tx_bubble_ = false;
        rx_turn_closed_ = false;
        // Shift qso_start_index_ when evicting oldest message so the active QSO window stays aligned.
        if (messages_.size() > kMaxSessionMessages) {
            messages_.erase(messages_.begin());
            if (qso_start_index_ > 0) {
                --qso_start_index_;
            }
        }
    } else {
        messages_.back().text.push_back(ch);
    }
}

/// @brief Advances the active QSO boundary to the current end of the transcript.
void ChatTranscript::mark_qso_boundary() {
    std::lock_guard<std::mutex> lock(mu_);
    qso_start_index_ = messages_.size();
}

/// @brief Formats all messages since the last QSO boundary into multi-line ADIF `<NOTES>` text.
/// @return Newline-delimited transcript lines formatted as `[HH:MMZ RX|TX] <text>`, or empty if none.
std::string ChatTranscript::format_active_qso_notes() const {
    std::lock_guard<std::mutex> lock(mu_);
    if (qso_start_index_ >= messages_.size()) {
        return {};
    }

    std::ostringstream oss;
    bool first = true;
    for (size_t i = qso_start_index_; i < messages_.size(); ++i) {
        const auto& m = messages_[i];
        size_t end = m.text.size();
        while (end > 0 && (m.text[end - 1] == ' ' || m.text[end - 1] == '\t')) {
            --end;
        }
        if (end == 0) {
            continue;
        }
        if (!first) {
            oss << '\n';
        }
        first = false;
        oss << '[' << m.utc_time << ' ' << (m.direction == ChatDirection::Rx ? "RX" : "TX") << "] "
            << m.text.substr(0, end);
    }
    return oss.str();
}

/// @brief Clears all chat bubbles and resets QSO boundary and pause-tracking state.
void ChatTranscript::clear() {
    std::lock_guard<std::mutex> lock(mu_);
    messages_.clear();
    qso_start_index_ = 0;
    force_new_tx_bubble_ = false;
    rx_turn_closed_ = false;
}

/// @brief Returns a thread-safe value copy of all messages currently in the session transcript.
/// @return Snapshot vector of ChatMessage entries.
std::vector<ChatMessage> ChatTranscript::snapshot() const {
    std::lock_guard<std::mutex> lock(mu_);
    return messages_;
}

/// @brief Returns the number of chat bubbles currently stored in the transcript.
/// @return Current message count.
size_t ChatTranscript::size() const {
    std::lock_guard<std::mutex> lock(mu_);
    return messages_.size();
}

}  // namespace kilocw::chat
