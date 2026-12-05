// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 John Durham (KD8UFZ)

#include "kilocw/keyer/tx_queue.hpp"

#include <algorithm>
#include <cctype>

#include "kilocw/dsp/morse_table.hpp"

namespace kilocw::keyer {

namespace {
constexpr size_t kNoActive = static_cast<size_t>(-1);
}

void TxQueue::set_mode(TxSendMode mode) {
    std::lock_guard<std::mutex> lock(mu_);
    mode_ = mode;
    // If switching away from live mode while a live item is active and caught up, mark it Sent
    if (mode_ == TxSendMode::SendOnEnter && active_index_ != kNoActive && active_is_live_) {
        active_is_live_ = false;
        auto& item = items_[active_index_];
        if (item.chars_sent >= item.text.size() && seg_queue_.empty()) {
            item.state = TxItemState::Sent;
            active_index_ = kNoActive;
            start_next_item_locked();
        }
    }
}

TxSendMode TxQueue::mode() const {
    std::lock_guard<std::mutex> lock(mu_);
    return mode_;
}

void TxQueue::set_wpm(float wpm) {
    std::lock_guard<std::mutex> lock(mu_);
    wpm_ = std::clamp(wpm, kMinWpm, kMaxWpm);
}

float TxQueue::wpm() const {
    std::lock_guard<std::mutex> lock(mu_);
    return wpm_;
}

double TxQueue::dit_ms_locked() const noexcept {
    return 1200.0 / static_cast<double>(std::clamp(wpm_, kMinWpm, kMaxWpm));
}

uint64_t TxQueue::enqueue_line(const std::string& text) {
    std::string cleaned;
    cleaned.reserve(text.size());
    for (char c : text) {
        if (c == '\r' || c == '\n' || c == '\t') {
            cleaned.push_back(' ');
        } else {
            cleaned.push_back(static_cast<char>(std::toupper(static_cast<unsigned char>(c))));
        }
    }
    while (!cleaned.empty() && cleaned.front() == ' ') {
        cleaned.erase(cleaned.begin());
    }
    while (!cleaned.empty() && cleaned.back() == ' ') {
        cleaned.pop_back();
    }
    if (cleaned.empty()) {
        return 0;
    }

    std::lock_guard<std::mutex> lock(mu_);

    // Close out any idle live item so queued lines run sequentially
    if (active_index_ != kNoActive && active_is_live_) {
        active_is_live_ = false;
        auto& active = items_[active_index_];
        if (active.chars_sent >= active.text.size() && seg_queue_.empty()) {
            active.state = TxItemState::Sent;
            active_index_ = kNoActive;
            need_inter_item_space_ = true;
        }
    }

    TxQueueItem item{};
    item.id = next_id_++;
    item.text = std::move(cleaned);
    item.state = TxItemState::Queued;
    item.chars_sent = 0;
    items_.push_back(std::move(item));

    if (items_.size() > kMaxHistoryItems && active_index_ > 0) {
        // Trim oldest completed history entry
        if (items_.front().state == TxItemState::Sent || items_.front().state == TxItemState::Aborted) {
            items_.erase(items_.begin());
            if (active_index_ != kNoActive) {
                --active_index_;
            }
        }
    }

    if (active_index_ == kNoActive) {
        start_next_item_locked();
    }
    return items_.back().id;
}

uint64_t TxQueue::append_live_char(char ch) {
    if (ch == '\r' || ch == '\n') {
        ch = ' ';
    }
    const char upper = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
    if (upper != ' ' && dsp::MorseTable::encode(upper).empty()) {
        return 0;
    }

    std::lock_guard<std::mutex> lock(mu_);
    if (active_index_ != kNoActive && active_is_live_) {
        items_[active_index_].text.push_back(upper);
        return items_[active_index_].id;
    }

    // Start a new live item (or append to the latest queued item if none active)
    TxQueueItem item{};
    item.id = next_id_++;
    item.text.push_back(upper);
    item.state = (active_index_ == kNoActive) ? TxItemState::Sending : TxItemState::Queued;
    item.chars_sent = 0;
    items_.push_back(std::move(item));

    if (active_index_ == kNoActive) {
        active_index_ = items_.size() - 1;
        active_is_live_ = true;
        load_next_char_segments_locked();
    }
    return items_.back().id;
}

void TxQueue::abort() {
    std::lock_guard<std::mutex> lock(mu_);
    for (auto& item : items_) {
        if (item.state == TxItemState::Sending || item.state == TxItemState::Queued) {
            item.state = TxItemState::Aborted;
        }
    }
    active_index_ = kNoActive;
    active_is_live_ = false;
    need_inter_item_space_ = false;
    seg_queue_.clear();
    key_down_ = false;
}

void TxQueue::clear_history() {
    std::lock_guard<std::mutex> lock(mu_);
    std::vector<TxQueueItem> kept;
    size_t new_active = kNoActive;
    for (size_t i = 0; i < items_.size(); ++i) {
        if (items_[i].state == TxItemState::Sending || items_[i].state == TxItemState::Queued) {
            if (i == active_index_) {
                new_active = kept.size();
            }
            kept.push_back(std::move(items_[i]));
        }
    }
    items_ = std::move(kept);
    active_index_ = new_active;
}

void TxQueue::start_next_item_locked() {
    active_index_ = kNoActive;
    active_is_live_ = false;

    for (size_t i = 0; i < items_.size(); ++i) {
        if (items_[i].state == TxItemState::Queued) {
            items_[i].state = TxItemState::Sending;
            active_index_ = i;
            active_is_live_ = (mode_ == TxSendMode::SendAsYouType && i + 1 == items_.size());
            if (need_inter_item_space_) {
                // Ensure a clean word-space (4 additional dits beyond trailing 3-dit char gap)
                // between sequential FIFO messages
                seg_queue_.push_back({false, 4.0 * dit_ms_locked(), false});
                need_inter_item_space_ = false;
            }
            load_next_char_segments_locked();
            return;
        }
    }
}

void TxQueue::load_next_char_segments_locked() {
    if (active_index_ == kNoActive) {
        return;
    }
    auto& item = items_[active_index_];
    const double dit = dit_ms_locked();

    while (item.chars_sent < item.text.size()) {
        const char ch = item.text[item.chars_sent];
        if (ch == ' ') {
            // 4 extra dits beyond previous 3-dit inter-char gap = 7-dit word space
            seg_queue_.push_back({false, 4.0 * dit, true});
            return;
        }

        const std::string_view code = dsp::MorseTable::encode(ch);
        if (code.empty()) {
            ++item.chars_sent;
            continue;
        }

        for (size_t s = 0; s < code.size(); ++s) {
            const double mark_ms = (code[s] == '-') ? (3.0 * dit) : dit;
            seg_queue_.push_back({true, mark_ms, false});
            if (s + 1 < code.size()) {
                seg_queue_.push_back({false, dit, false});  // 1-dit intra-char gap
            }
        }
        // 3-dit inter-character gap marks completion of this character
        seg_queue_.push_back({false, 3.0 * dit, true});
        return;
    }
}

bool TxQueue::advance_ms(double dt_ms) {
    std::lock_guard<std::mutex> lock(mu_);
    if (dt_ms <= 0.0) {
        return key_down_;
    }

    double remaining = dt_ms;
    while (remaining > 0.0) {
        if (seg_queue_.empty()) {
            if (active_index_ != kNoActive) {
                auto& item = items_[active_index_];
                if (item.chars_sent < item.text.size()) {
                    load_next_char_segments_locked();
                } else if (!active_is_live_) {
                    item.state = TxItemState::Sent;
                    active_index_ = kNoActive;
                    need_inter_item_space_ = true;
                    start_next_item_locked();
                }
            }
            if (seg_queue_.empty()) {
                key_down_ = false;
                return false;
            }
        }

        auto& seg = seg_queue_.front();
        key_down_ = seg.key_down;
        if (remaining < seg.duration_ms) {
            seg.duration_ms -= remaining;
            remaining = 0.0;
        } else {
            remaining -= seg.duration_ms;
            const bool adv = seg.advances_char;
            seg_queue_.pop_front();
            if (adv && active_index_ != kNoActive) {
                auto& item = items_[active_index_];
                if (item.chars_sent < item.text.size()) {
                    ++item.chars_sent;
                }
            }
        }
    }

    return key_down_;
}

bool TxQueue::is_transmitting() const {
    std::lock_guard<std::mutex> lock(mu_);
    if (active_index_ == kNoActive) {
        return false;
    }
    if (!seg_queue_.empty()) {
        return true;
    }
    const auto& item = items_[active_index_];
    return item.chars_sent < item.text.size();
}

bool TxQueue::is_key_down() const {
    std::lock_guard<std::mutex> lock(mu_);
    return key_down_;
}

std::vector<TxQueueItem> TxQueue::snapshot() const {
    std::lock_guard<std::mutex> lock(mu_);
    return items_;
}

}  // namespace kilocw::keyer
