// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 John Durham (KD8UFZ)

#include "kilocw/chat/chat_transcript.hpp"

#include <cstdio>
#include <ctime>
#include <sstream>

namespace kilocw::chat {

std::string ChatTranscript::current_utc_hhmmz() {
    const std::time_t now = std::time(nullptr);
    std::tm utc{};
#if defined(_WIN32)
    gmtime_s(&utc, &now);
#else
    gmtime_r(&now, &utc);
#endif
    char buf[16];
    std::snprintf(buf, sizeof(buf), "%02d:%02dZ", utc.tm_hour, utc.tm_min);
    return std::string(buf);
}

void ChatTranscript::append_rx(const std::string& text,
                               const std::string& freq_mhz,
                               const std::string& band) {
    if (text.empty()) {
        return;
    }

    std::lock_guard<std::mutex> lock(mu_);
    const auto now = std::chrono::steady_clock::now();
    bool start_new = messages_.empty() || (messages_.back().direction != ChatDirection::Rx);

    if (!start_new && has_rx_time_) {
        const double elapsed =
            std::chrono::duration<double>(now - last_rx_time_).count();
        if (elapsed >= kRxPauseSplitSeconds) {
            start_new = true;
        }
    }

    if (start_new) {
        // Trim leading spaces when starting a fresh RX bubble
        size_t first_non_space = 0;
        while (first_non_space < text.size() && text[first_non_space] == ' ') {
            ++first_non_space;
        }
        if (first_non_space == text.size()) {
            return;
        }
        ChatMessage msg{};
        msg.id = next_id_++;
        msg.direction = ChatDirection::Rx;
        msg.utc_time = current_utc_hhmmz();
        msg.text = text.substr(first_non_space);
        msg.freq_mhz = freq_mhz;
        msg.band = band;
        messages_.push_back(std::move(msg));
        if (messages_.size() > kMaxSessionMessages) {
            messages_.erase(messages_.begin());
            if (qso_start_index_ > 0) {
                --qso_start_index_;
            }
        }
    } else {
        messages_.back().text += text;
    }

    last_rx_time_ = now;
    has_rx_time_ = true;
}

void ChatTranscript::begin_tx_turn() {
    std::lock_guard<std::mutex> lock(mu_);
    force_new_tx_bubble_ = true;
}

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

void ChatTranscript::mark_qso_boundary() {
    std::lock_guard<std::mutex> lock(mu_);
    qso_start_index_ = messages_.size();
}

std::string ChatTranscript::format_active_qso_notes() const {
    std::lock_guard<std::mutex> lock(mu_);
    if (qso_start_index_ >= messages_.size()) {
        return {};
    }

    std::ostringstream oss;
    bool first = true;
    for (size_t i = qso_start_index_; i < messages_.size(); ++i) {
        const auto& m = messages_[i];
        // Trim trailing whitespace for tidy ADIF <NOTES>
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

void ChatTranscript::clear() {
    std::lock_guard<std::mutex> lock(mu_);
    messages_.clear();
    qso_start_index_ = 0;
    force_new_tx_bubble_ = false;
    has_rx_time_ = false;
}

std::vector<ChatMessage> ChatTranscript::snapshot() const {
    std::lock_guard<std::mutex> lock(mu_);
    return messages_;
}

size_t ChatTranscript::size() const {
    std::lock_guard<std::mutex> lock(mu_);
    return messages_.size();
}

}  // namespace kilocw::chat
