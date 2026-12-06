//---------------------------------------------
// @file: core/src/chat/chat_transcript.cpp
// @author: John Durham (KD8UFZ)
// @date: 2026-12-06
// @description: Thread-safe RX/TX CW chat transcript buffer with bubble grouping and ADIF notes formatting.
// @license: SPDX-License-Identifier: GPL-3.0-or-later
//---------------------------------------------

#include "kilocw/chat/chat_transcript.hpp"

#include <cstdio>
#include <ctime>
#include <sstream>

namespace kilocw::chat {

/// @brief Formats the current UTC wall-clock time as `"HH:MMZ"` for chat bubble timestamps.
/// @return UTC timestamp string in 24-hour Zulu format (e.g. `"21:05Z"`).
std::string ChatTranscript::current_utc_hhmmz() {
    // Fetch current system epoch time and convert using thread-safe UTC breakdown.
    const std::time_t now = std::time(nullptr);
    std::tm utc{};
#if defined(_WIN32)
    if (gmtime_s(&utc, &now) != 0) {
        utc = std::tm{};
    }
#else
    gmtime_r(&now, &utc);
#endif
    char buf[16];
    std::snprintf(buf, sizeof(buf), "%02d:%02dZ", utc.tm_hour, utc.tm_min);
    return std::string(buf);
}

/// @brief Appends decoded RX text to the transcript, splitting into a new RX bubble on direction change or pause.
/// @param text Newly decoded Morse character(s) or word spaces from the RX pipeline.
/// @param freq_mhz Active operating frequency string in MHz attached to newly opened bubbles.
/// @param band Active amateur band label attached to newly opened bubbles.
void ChatTranscript::append_rx(const std::string& text,
                               const std::string& freq_mhz,
                               const std::string& band) {
    // Ignore empty payloads without acquiring the transcript mutex.
    if (text.empty()) {
        return;
    }

    // Lock transcript state; RX audio thread and UI/TX threads access messages_ concurrently.
    std::lock_guard<std::mutex> lock(mu_);
    const auto now = std::chrono::steady_clock::now();
    // Start a fresh bubble if transcript is empty or the previous bubble was TX.
    bool start_new = messages_.empty() || (messages_.back().direction != ChatDirection::Rx);

    // Also split consecutive RX streams into a new bubble after an extended silence gap.
    if (!start_new && has_rx_time_) {
        const double elapsed =
            std::chrono::duration<double>(now - last_rx_time_).count();
        if (elapsed >= kRxPauseSplitSeconds) {
            start_new = true;
        }
    }

    if (start_new) {
        // Trim leading spaces when starting a fresh RX bubble so bubbles never start blank.
        size_t first_non_space = 0;
        while (first_non_space < text.size() && text[first_non_space] == ' ') {
            ++first_non_space;
        }
        // If the chunk consisted solely of spaces, suppress creating an empty bubble.
        if (first_non_space == text.size()) {
            return;
        }
        // Construct and append the new RX chat bubble with monotonic ID and current metadata.
        ChatMessage msg{};
        msg.id = next_id_++;
        msg.direction = ChatDirection::Rx;
        msg.utc_time = current_utc_hhmmz();
        msg.text = text.substr(first_non_space);
        msg.freq_mhz = freq_mhz;
        msg.band = band;
        messages_.push_back(std::move(msg));
        // Enforce bounded ring capacity by evicting the oldest bubble and adjusting the QSO watermark.
        if (messages_.size() > kMaxSessionMessages) {
            messages_.erase(messages_.begin());
            if (qso_start_index_ > 0) {
                --qso_start_index_;
            }
        }
    } else {
        // Coalesce contiguous RX output onto the active RX bubble.
        messages_.back().text += text;
    }

    // Record monotonic timestamp of the latest RX activity for future pause-split checks.
    last_rx_time_ = now;
    has_rx_time_ = true;
}

/// @brief Marks the beginning of a new operator transmission so the next TX character opens a fresh bubble.
void ChatTranscript::begin_tx_turn() {
    // Protect flag mutation shared with the keyer worker thread calling append_tx_char().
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
    // Filter non-printable control delimiters that should not appear inside chat bubbles.
    if (ch == '\0' || ch == '\r' || ch == '\n') {
        return;
    }

    // Lock transcript state shared across keyer worker, RX decoder, and UI snapshot readers.
    std::lock_guard<std::mutex> lock(mu_);
    const bool start_new = messages_.empty() ||
                           (messages_.back().direction != ChatDirection::Tx) ||
                           force_new_tx_bubble_;

    if (start_new) {
        // Do not start a new TX bubble on a leading word space.
        if (ch == ' ') {
            return;
        }
        // Open a new TX bubble and clear the one-shot turn-split flag.
        ChatMessage msg{};
        msg.id = next_id_++;
        msg.direction = ChatDirection::Tx;
        msg.utc_time = current_utc_hhmmz();
        msg.text.push_back(ch);
        msg.freq_mhz = freq_mhz;
        msg.band = band;
        messages_.push_back(std::move(msg));
        force_new_tx_bubble_ = false;
        // Evict oldest message if session limit is exceeded, shifting QSO boundary index to match.
        if (messages_.size() > kMaxSessionMessages) {
            messages_.erase(messages_.begin());
            if (qso_start_index_ > 0) {
                --qso_start_index_;
            }
        }
    } else {
        // Append character directly to the active TX bubble.
        messages_.back().text.push_back(ch);
    }
}

/// @brief Advances the active QSO boundary to the current end of the transcript.
void ChatTranscript::mark_qso_boundary() {
    // Subsequent format_active_qso_notes() calls will only export messages appended after this point.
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
    // Iterate only over bubbles belonging to the currently active QSO window.
    for (size_t i = qso_start_index_; i < messages_.size(); ++i) {
        const auto& m = messages_[i];
        // Trim trailing spaces and tabs for tidy ADIF <NOTES> output.
        size_t end = m.text.size();
        while (end > 0 && (m.text[end - 1] == ' ' || m.text[end - 1] == '\t')) {
            --end;
        }
        // Skip bubbles that contain only whitespace.
        if (end == 0) {
            continue;
        }
        if (!first) {
            oss << '\n';
        }
        first = false;
        // Emit timestamped directional line for each bubble.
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
    has_rx_time_ = false;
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
