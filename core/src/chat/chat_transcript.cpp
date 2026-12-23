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
        end_of_turn_prosigns_ = {"K", "KN", "AR", "SK", "EE", "BK"};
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
            tx_turn_closed_ = false;
            pending_tx_word_space_ = false;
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

/// @brief Marks a TX line boundary: closes the active TX bubble ONLY if it ended with an End-of-Turn ProSign;
///        otherwise schedules a single word-space separator so consecutive TX fragments coalesce into one bubble.
void ChatTranscript::begin_tx_turn() {
    std::lock_guard<std::mutex> lock(mu_);
    if (messages_.empty() || messages_.back().direction != ChatDirection::Tx) {
        return;
    }
    const auto& cur = messages_.back().text;
    size_t end = cur.size();
    while (end > 0 && std::isspace(static_cast<unsigned char>(cur[end - 1]))) {
        --end;
    }
    size_t start = end;
    while (start > 0 && !std::isspace(static_cast<unsigned char>(cur[start - 1]))) {
        --start;
    }
    if (end > start && is_end_of_turn_token_locked(cur.substr(start, end - start))) {
        tx_turn_closed_ = true;
        pending_tx_word_space_ = false;
    } else if (!cur.empty() && !std::isspace(static_cast<unsigned char>(cur.back()))) {
        pending_tx_word_space_ = true;
    }
}

/// @brief Closes the active RX turn so subsequent decoded RX text opens a fresh bubble (e.g., after tuning or SNAP).
void ChatTranscript::begin_new_rx_turn() {
    std::lock_guard<std::mutex> lock(mu_);
    if (!messages_.empty() && messages_.back().direction == ChatDirection::Rx) {
        rx_turn_closed_ = true;
    }
}

/// @brief Appends a single transmitted CW character to the active TX bubble, opening a new bubble ONLY on
///        a direction change or after a completed End-of-Turn ProSign (`EE`, `BK`, `K`, `KN`, `AR`, `SK`, or custom).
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
    const bool is_space = (ch == ' ' || ch == '\t');
    const bool start_new = messages_.empty() ||
                           (messages_.back().direction != ChatDirection::Tx) ||
                           tx_turn_closed_;

    if (start_new) {
        if (is_space) {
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
        tx_turn_closed_ = false;
        pending_tx_word_space_ = false;
        rx_turn_closed_ = false;
        // Shift qso_start_index_ when evicting oldest message so the active QSO window stays aligned.
        if (messages_.size() > kMaxSessionMessages) {
            messages_.erase(messages_.begin());
            if (qso_start_index_ > 0) {
                --qso_start_index_;
            }
        }
    } else {
        auto& cur = messages_.back().text;
        if (pending_tx_word_space_) {
            pending_tx_word_space_ = false;
            if (!is_space && !cur.empty() && !std::isspace(static_cast<unsigned char>(cur.back()))) {
                cur.push_back(' ');
            }
        }
        // Collapse repeated consecutive whitespace inside TX bubbles.
        if (is_space && !cur.empty() && std::isspace(static_cast<unsigned char>(cur.back()))) {
            return;
        }
        cur.push_back(is_space ? ' ' : ch);

        // When whitespace completes a TX word token, check whether it is an End-of-Turn ProSign.
        if (is_space && cur.size() >= 2) {
            size_t end = cur.size() - 1;
            while (end > 0 && std::isspace(static_cast<unsigned char>(cur[end - 1]))) {
                --end;
            }
            size_t start = end;
            while (start > 0 && !std::isspace(static_cast<unsigned char>(cur[start - 1]))) {
                --start;
            }
            if (end > start && is_end_of_turn_token_locked(cur.substr(start, end - start))) {
                tx_turn_closed_ = true;
            }
        }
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

/// @brief Hides all currently visible messages from the viewport without wiping in-memory session history.
void ChatTranscript::hide_visible_messages() {
    std::lock_guard<std::mutex> lock(mu_);
    visible_start_id_ = next_id_;
}

/// @brief Clears all chat bubbles and resets QSO boundary, viewport filter, and turn-tracking state.
void ChatTranscript::clear() {
    std::lock_guard<std::mutex> lock(mu_);
    messages_.clear();
    qso_start_index_ = 0;
    visible_start_id_ = 0;
    pending_tx_word_space_ = false;
    tx_turn_closed_ = false;
    rx_turn_closed_ = false;
}

/// @brief Returns a thread-safe value copy of all messages currently in the session transcript.
/// @return Snapshot vector of ChatMessage entries.
std::vector<ChatMessage> ChatTranscript::snapshot() const {
    std::lock_guard<std::mutex> lock(mu_);
    return messages_;
}

/// @brief Returns only messages with `id >= visible_start_id_` for the live chat viewport.
std::vector<ChatMessage> ChatTranscript::visible_snapshot() const {
    std::lock_guard<std::mutex> lock(mu_);
    if (visible_start_id_ == 0) {
        return messages_;
    }
    std::vector<ChatMessage> out;
    out.reserve(messages_.size());
    for (const auto& m : messages_) {
        if (m.id >= visible_start_id_) {
            out.push_back(m);
        }
    }
    return out;
}

/// @brief Validates whether a decoded token matches an ITU amateur radio callsign (including portable modifiers).
bool ChatTranscript::is_valid_callsign(const std::string& raw_token) {
    // Strip surrounding punctuation/brackets and normalize to uppercase ASCII.
    size_t s = 0;
    size_t e = raw_token.size();
    auto is_trim = [](char c) {
        return c == ' ' || c == '\t' || c == '\r' || c == '\n' ||
               c == '<' || c == '>' || c == '[' || c == ']' ||
               c == '(' || c == ')' || c == '.' || c == ',' ||
               c == '!' || c == '?' || c == ':' || c == ';';
    };
    while (s < e && is_trim(raw_token[s])) ++s;
    while (e > s && is_trim(raw_token[e - 1])) --e;
    if (e <= s) {
        return false;
    }

    std::string tok;
    tok.reserve(e - s);
    for (size_t i = s; i < e; ++i) {
        const unsigned char uc = static_cast<unsigned char>(raw_token[i]);
        const char ch = static_cast<char>(std::toupper(uc));
        if (!((ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') || ch == '/')) {
            return false;
        }
        tok.push_back(ch);
    }

    if (tok.size() < 3 || tok.size() > 16 || tok.front() == '/' || tok.back() == '/') {
        return false;
    }

    // Exclude common CW ProSigns, signal reports, Q-codes, rig models, and operating abbreviations.
    static constexpr const char* kExcluded[] = {
        "CQ", "DE", "RST", "5NN", "599", "579", "559", "449", "339", "589", "569",
        "73", "88", "K", "KN", "AR", "SK", "BK", "BT", "EE", "TU", "TNX", "TKS",
        "FB", "OM", "YL", "XYL", "QTH", "QSL", "QRZ", "QRM", "QRN", "QSB", "QRP",
        "QRO", "QRT", "QRV", "QSY", "AGN", "PSE", "SRI", "HR", "UR", "WX", "RIG",
        "ANT", "PWR", "ES", "HW", "CPI", "CPY", "FER", "TEST", "POTA", "SOTA",
        "CWT", "SST", "WES", "SKS", "NR", "NAME", "OP", "GE", "GM", "GA", "GN",
        "GD", "HI", "RR", "RRR", "OK", "CFM", "GL", "CU", "CUL", "B4", "NW",
        "VY", "HB1B", "IC705", "KX2", "KX3", "FT8", "JS8", "CW", "SSB", "USB",
        "LSB", "AM", "FM", "RTTY", "PSK31", "DATA"
    };
    auto is_excluded = [](const std::string& candidate) -> bool {
        for (const char* ex : kExcluded) {
            if (candidate == ex) {
                return true;
            }
        }
        return false;
    };
    if (is_excluded(tok)) {
        return false;
    }

    // Split on '/' into at most 3 segments (e.g. VE3/W1AW/P, K7RAT/P, G4ABC/QRP).
    std::vector<std::string> parts;
    size_t pos = 0;
    while (pos <= tok.size()) {
        const size_t slash = tok.find('/', pos);
        const std::string seg = (slash == std::string::npos) ? tok.substr(pos) : tok.substr(pos, slash - pos);
        if (seg.empty()) {
            return false;
        }
        parts.push_back(seg);
        if (slash == std::string::npos) {
            break;
        }
        pos = slash + 1;
    }
    if (parts.size() > 3) {
        return false;
    }

    // Check ITU base callsign geometry:
    //   Prefix (1-3 chars containing >=1 letter, e.g. K, W, KD, VE, 2E, 4X, 3DA)
    //   + Separating digit (1 digit, or 2 digits for special-event prefixes like W100AW)
    //   + Suffix (1-4 ASCII letters only; rejects grid squares like EM79, bands like 40M, and 5NN).
    auto is_itu_base = [&](const std::string& base) -> bool {
        if (base.size() < 3 || base.size() > 8 || is_excluded(base)) {
            return false;
        }
        // Suffix must be 1..4 trailing letters.
        size_t suf_start = base.size();
        while (suf_start > 0 && base[suf_start - 1] >= 'A' && base[suf_start - 1] <= 'Z') {
            --suf_start;
        }
        const size_t suf_len = base.size() - suf_start;
        if (suf_len < 1 || suf_len > 4 || suf_start == 0) {
            return false;
        }
        // Separating digit(s) immediately precede the suffix.
        size_t dig_start = suf_start;
        while (dig_start > 0 && base[dig_start - 1] >= '0' && base[dig_start - 1] <= '9') {
            --dig_start;
        }
        const size_t dig_len = suf_start - dig_start;
        if (dig_len < 1 || dig_len > 2 || dig_start == 0) {
            return false;
        }
        // Prefix is [0 .. dig_start): length 1..3, must contain at least one letter.
        if (dig_start > 3) {
            return false;
        }
        bool prefix_has_letter = false;
        for (size_t i = 0; i < dig_start; ++i) {
            if (base[i] >= 'A' && base[i] <= 'Z') {
                prefix_has_letter = true;
            }
        }
        if (!prefix_has_letter) {
            return false;
        }
        // 3-char prefixes only exist when the first char is a digit (e.g. 3DA0AQ) or special ITU block.
        if (dig_start == 3 && !(base[0] >= '0' && base[0] <= '9')) {
            return false;
        }
        return true;
    };

    auto is_valid_modifier = [](const std::string& mod) -> bool {
        if (mod.empty() || mod.size() > 4) {
            return false;
        }
        return true;
    };

    if (parts.size() == 1) {
        return is_itu_base(parts[0]);
    }
    if (parts.size() == 2) {
        // Either BASE/MOD (K7RAT/P, G4ABC/QRP, W1AW/7) or PREFIX/BASE (VE3/W1AW).
        if (is_itu_base(parts[0]) && is_valid_modifier(parts[1])) {
            return true;
        }
        if (is_valid_modifier(parts[0]) && is_itu_base(parts[1])) {
            return true;
        }
        return false;
    }
    // 3 parts: PREFIX/BASE/MOD (e.g. VE3/W1AW/P).
    return is_valid_modifier(parts[0]) && is_itu_base(parts[1]) && is_valid_modifier(parts[2]);
}

/// @brief Returns the number of chat bubbles currently stored in the transcript.
/// @return Current message count.
size_t ChatTranscript::size() const {
    std::lock_guard<std::mutex> lock(mu_);
    return messages_.size();
}

}  // namespace kilocw::chat
