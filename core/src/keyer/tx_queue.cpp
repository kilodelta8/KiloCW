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

void TxQueue::set_farnsworth_wpm(float eff_wpm) {
    std::lock_guard<std::mutex> lock(mu_);
    if (eff_wpm <= 0.0f) {
        farnsworth_wpm_ = 0.0f;
    } else {
        farnsworth_wpm_ = std::clamp(eff_wpm, kMinWpm, kMaxWpm);
    }
}

float TxQueue::farnsworth_wpm() const {
    std::lock_guard<std::mutex> lock(mu_);
    return farnsworth_wpm_;
}

void TxQueue::set_char_keyed_callback(CharKeyedCallback cb) {
    std::lock_guard<std::mutex> lock(mu_);
    char_keyed_cb_ = std::move(cb);
}

double TxQueue::dit_ms_locked() const noexcept {
    return 1200.0 / static_cast<double>(std::clamp(wpm_, kMinWpm, kMaxWpm));
}

double TxQueue::spacing_dit_ms_locked() const noexcept {
    // Standard ARRL Farnsworth spacing: when farnsworth_wpm_ < wpm_, stretch inter-char/word gaps
    const double char_wpm = static_cast<double>(std::clamp(wpm_, kMinWpm, kMaxWpm));
    if (farnsworth_wpm_ <= 0.0f || static_cast<double>(farnsworth_wpm_) >= char_wpm) {
        return 1200.0 / char_wpm;
    }
    const double eff = static_cast<double>(farnsworth_wpm_);
    const double ta = (60.0 * char_wpm - 37.2 * eff) / (char_wpm * eff);
    return std::max(1200.0 / char_wpm, (ta * 1000.0) / 19.0);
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

    TxQueueItem item{};
    item.id = next_id_++;
    item.text.push_back(upper);
    item.state = (active_index_ == kNoActive) ? TxItemState::Sending : TxItemState::Queued;
    item.chars_sent = 0;
    items_.push_back(std::move(item));

    if (active_index_ == kNoActive) {
        active_index_ = items_.size() - 1;
        active_is_live_ = true;
        pending_new_line_event_ = true;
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
    pending_new_line_event_ = false;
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
            pending_new_line_event_ = true;
            if (need_inter_item_space_) {
                seg_queue_.push_back({false, 4.0 * spacing_dit_ms_locked(), false});
                need_inter_item_space_ = false;
            }
            return;
        }
    }
}

void TxQueue::load_next_char_segments_locked(std::vector<std::pair<char, bool>>& keyed_events) {
    if (active_index_ == kNoActive) {
        return;
    }
    auto& item = items_[active_index_];
    const double dit = dit_ms_locked();
    const double space_dit = spacing_dit_ms_locked();

    while (item.chars_sent < item.text.size()) {
        const char ch = item.text[item.chars_sent];
        if (ch == ' ') {
            keyed_events.emplace_back(' ', pending_new_line_event_);
            pending_new_line_event_ = false;
            seg_queue_.push_back({false, 4.0 * space_dit, true});
            return;
        }

        const std::string_view code = dsp::MorseTable::encode(ch);
        if (code.empty()) {
            ++item.chars_sent;
            continue;
        }

        keyed_events.emplace_back(ch, pending_new_line_event_);
        pending_new_line_event_ = false;

        for (size_t s = 0; s < code.size(); ++s) {
            const double mark_ms = (code[s] == '-') ? (3.0 * dit) : dit;
            seg_queue_.push_back({true, mark_ms, false});
            if (s + 1 < code.size()) {
                seg_queue_.push_back({false, dit, false});
            }
        }
        seg_queue_.push_back({false, 3.0 * space_dit, true});
        return;
    }
}

bool TxQueue::advance_ms(double dt_ms) {
    std::vector<std::pair<char, bool>> keyed_events;
    CharKeyedCallback cb_copy;
    bool result_key_down = false;

    {
        std::lock_guard<std::mutex> lock(mu_);
        cb_copy = char_keyed_cb_;
        if (dt_ms <= 0.0) {
            return key_down_;
        }

        double remaining = dt_ms;
        while (remaining > 0.0) {
            if (seg_queue_.empty()) {
                if (active_index_ != kNoActive) {
                    auto& item = items_[active_index_];
                    if (item.chars_sent < item.text.size()) {
                        load_next_char_segments_locked(keyed_events);
                    } else if (!active_is_live_) {
                        item.state = TxItemState::Sent;
                        active_index_ = kNoActive;
                        need_inter_item_space_ = true;
                        start_next_item_locked();
                    }
                }
                if (seg_queue_.empty()) {
                    key_down_ = false;
                    result_key_down = false;
                    break;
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
            result_key_down = key_down_;
        }
    }

    // Emit live TX characters outside mutex lock so chat transcript stays deadlock-free
    if (cb_copy) {
        for (const auto& [ch, is_new] : keyed_events) {
            cb_copy(ch, is_new);
        }
    }

    return result_key_down;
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
