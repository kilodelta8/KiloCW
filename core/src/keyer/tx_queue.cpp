//---------------------------------------------
// @file: core/src/keyer/tx_queue.cpp
// @author: John Durham (KD8UFZ)
// @date: 2026-12-06
// @description: Thread-safe CW transmit queue and millisecond-accurate Morse segment scheduler supporting line-buffered, live-typing, and ARRL Farnsworth timing.
// @license: SPDX-License-Identifier: GPL-3.0-or-later
//---------------------------------------------

#include "kilocw/keyer/tx_queue.hpp"

#include <algorithm>
#include <cctype>

#include "kilocw/dsp/morse_table.hpp"

namespace kilocw::keyer {

namespace {
/// @brief Sentinel index indicating that no TxQueueItem is currently active.
constexpr size_t kNoActive = static_cast<size_t>(-1);
}

/// @brief Switches the TX queue between SendOnEnter (line-buffered) and SendAsYouType (live character) modes.
/// @param mode Desired TxSendMode.
void TxQueue::set_mode(TxSendMode mode) {
    std::lock_guard<std::mutex> lock(mu_);
    mode_ = mode;
    // When leaving SendAsYouType mode, finalize any already-drained live item so queued lines can advance.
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

/// @brief Returns the active TX send mode.
/// @return Current TxSendMode.
TxSendMode TxQueue::mode() const {
    std::lock_guard<std::mutex> lock(mu_);
    return mode_;
}

/// @brief Sets the character transmit speed in WPM (clamped to `[kMinWpm, kMaxWpm]`).
/// @param wpm Character speed in words per minute.
void TxQueue::set_wpm(float wpm) {
    std::lock_guard<std::mutex> lock(mu_);
    wpm_ = std::clamp(wpm, kMinWpm, kMaxWpm);
}

/// @brief Returns the configured character transmit speed in WPM.
/// @return Current TX speed in WPM.
float TxQueue::wpm() const {
    std::lock_guard<std::mutex> lock(mu_);
    return wpm_;
}

/// @brief Configures ARRL Farnsworth effective speed for stretched inter-character and inter-word spacing.
/// @param eff_wpm Effective overall speed in WPM (`<= 0` disables Farnsworth spacing).
void TxQueue::set_farnsworth_wpm(float eff_wpm) {
    std::lock_guard<std::mutex> lock(mu_);
    if (eff_wpm <= 0.0f) {
        farnsworth_wpm_ = 0.0f;
    } else {
        farnsworth_wpm_ = std::clamp(eff_wpm, kMinWpm, kMaxWpm);
    }
}

/// @brief Returns the configured Farnsworth effective speed in WPM (`0` if disabled).
/// @return Effective Farnsworth WPM.
float TxQueue::farnsworth_wpm() const {
    std::lock_guard<std::mutex> lock(mu_);
    return farnsworth_wpm_;
}

/// @brief Registers a callback notified whenever a character begins keying on the air.
/// @param cb Callback receiving `(char ch, bool new_line)` invoked outside `mu_`.
void TxQueue::set_char_keyed_callback(CharKeyedCallback cb) {
    std::lock_guard<std::mutex> lock(mu_);
    char_keyed_cb_ = std::move(cb);
}

/// @brief Computes the standard PARIS character dit duration in milliseconds (caller holds `mu_`).
/// @return Dit duration `1200.0 / wpm_` in ms.
double TxQueue::dit_ms_locked() const noexcept {
    return 1200.0 / static_cast<double>(std::clamp(wpm_, kMinWpm, kMaxWpm));
}

/// @brief Computes the effective spacing dit unit in milliseconds using the ARRL Farnsworth formula (caller holds `mu_`).
/// @return Spacing unit duration in ms (equal to `dit_ms_locked()` when Farnsworth is disabled or `>= wpm_`).
double TxQueue::spacing_dit_ms_locked() const noexcept {
    // Standard ARRL Farnsworth spacing: when farnsworth_wpm_ < wpm_, stretch inter-char/word gaps
    // while keeping individual character dit/dah/intra-char elements at full character speed (char_wpm).
    // PARIS has 31 character dit units (37.2 / char_wpm seconds) plus 19 inter-char/word spacing units:
    //   ta = (60*char_wpm - 37.2*eff) / (char_wpm * eff) seconds distributed across 19 spacing units.
    const double char_wpm = static_cast<double>(std::clamp(wpm_, kMinWpm, kMaxWpm));
    if (farnsworth_wpm_ <= 0.0f || static_cast<double>(farnsworth_wpm_) >= char_wpm) {
        return 1200.0 / char_wpm;
    }
    const double eff = static_cast<double>(farnsworth_wpm_);
    const double ta = (60.0 * char_wpm - 37.2 * eff) / (char_wpm * eff);
    return std::max(1200.0 / char_wpm, (ta * 1000.0) / 19.0);
}

/// @brief Normalizes and enqueues a complete text line for Morse transmission.
/// @param text Raw ASCII text string (normalized to trimmed uppercase single-line text).
/// @return Monotonic queue item ID, or 0 if sanitized text is empty.
uint64_t TxQueue::enqueue_line(const std::string& text) {
    // Normalize whitespace/newlines to single spaces and uppercase all characters before locking.
    std::string cleaned;
    cleaned.reserve(text.size());
    for (char c : text) {
        if (c == '\r' || c == '\n' || c == '\t') {
            cleaned.push_back(' ');
        } else {
            cleaned.push_back(static_cast<char>(std::toupper(static_cast<unsigned char>(c))));
        }
    }
    // Trim leading and trailing spaces so blank lines are rejected cleanly.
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

    // Close out any open live-typing item so the newly enqueued macro/line begins as a distinct item.
    if (active_index_ != kNoActive && active_is_live_) {
        active_is_live_ = false;
        auto& active = items_[active_index_];
        if (active.chars_sent >= active.text.size() && seg_queue_.empty()) {
            active.state = TxItemState::Sent;
            active_index_ = kNoActive;
            need_inter_item_space_ = true;
        }
    }

    // Append new queued item with monotonic ID.
    TxQueueItem item{};
    item.id = next_id_++;
    item.text = std::move(cleaned);
    item.state = TxItemState::Queued;
    item.chars_sent = 0;
    items_.push_back(std::move(item));

    // Bound queue history length by evicting the oldest completed/aborted item and shifting active_index_.
    if (items_.size() > kMaxHistoryItems && active_index_ > 0) {
        if (items_.front().state == TxItemState::Sent || items_.front().state == TxItemState::Aborted) {
            items_.erase(items_.begin());
            if (active_index_ != kNoActive) {
                --active_index_;
            }
        }
    }

    // Immediately promote the new item if transmitter is currently idle.
    if (active_index_ == kNoActive) {
        start_next_item_locked();
    }
    return items_.back().id;
}

/// @brief Appends a single live-typed character in SendAsYouType mode, creating or extending the active live item.
/// @param ch Typed ASCII character (CR/LF converted to space; unsupported Morse characters ignored).
/// @return ID of the live TxQueueItem receiving the character, or 0 if @p ch is not Morse-encodable.
uint64_t TxQueue::append_live_char(char ch) {
    // Treat Enter/newline during live typing as a word space.
    if (ch == '\r' || ch == '\n') {
        ch = ' ';
    }
    const char upper = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
    // Validate character against MorseTable before locking.
    if (upper != ' ' && dsp::MorseTable::encode(upper).empty()) {
        return 0;
    }

    std::lock_guard<std::mutex> lock(mu_);
    // Append directly onto an already-open live item so typing streams seamlessly into one TX bubble.
    if (active_index_ != kNoActive && active_is_live_) {
        items_[active_index_].text.push_back(upper);
        return items_[active_index_].id;
    }

    // Create a new live item (immediately Sending if idle, or Queued behind an active line item).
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

/// @brief Immediately aborts all active and queued items, flushes Morse segments, and forces key-up.
void TxQueue::abort() {
    std::lock_guard<std::mutex> lock(mu_);
    // Mark all in-flight and queued items as Aborted so history reflects the operator stop.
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

/// @brief Removes all Sent and Aborted historical entries while preserving active and queued items.
void TxQueue::clear_history() {
    std::lock_guard<std::mutex> lock(mu_);
    std::vector<TxQueueItem> kept;
    size_t new_active = kNoActive;
    // Compact remaining Sending/Queued items and remap active_index_ to its new vector position.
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

/// @brief Promotes the next Queued item to Sending and inserts an inter-item word gap if needed (caller holds `mu_`).
void TxQueue::start_next_item_locked() {
    active_index_ = kNoActive;
    active_is_live_ = false;

    for (size_t i = 0; i < items_.size(); ++i) {
        if (items_[i].state == TxItemState::Queued) {
            items_[i].state = TxItemState::Sending;
            active_index_ = i;
            // Re-enable live extension if SendAsYouType mode is active and this is the tail item.
            active_is_live_ = (mode_ == TxSendMode::SendAsYouType && i + 1 == items_.size());
            pending_new_line_event_ = true;
            // Insert 4 spacing dits after the previous item's trailing 3-dit char gap = full 7-dit word gap.
            if (need_inter_item_space_) {
                seg_queue_.push_back({false, 4.0 * spacing_dit_ms_locked(), false});
                need_inter_item_space_ = false;
            }
            return;
        }
    }
}

/// @brief Expands the next unsent character of the active item into timed mark/space segments (caller holds `mu_`).
/// @param keyed_events Output vector collecting `(char, is_new_line)` notifications to emit after unlocking `mu_`.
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
            // Previous character already appended 3*space_dit; adding 4*space_dit yields a 7-dit word gap.
            keyed_events.emplace_back(' ', pending_new_line_event_);
            pending_new_line_event_ = false;
            seg_queue_.push_back({false, 4.0 * space_dit, true});
            return;
        }

        // Encode character into dit/dah pattern; skip unencodable characters without stalling the queue.
        const std::string_view code = dsp::MorseTable::encode(ch);
        if (code.empty()) {
            ++item.chars_sent;
            continue;
        }

        // Record character-keyed notification so chat transcript echoes the character right as keying starts.
        keyed_events.emplace_back(ch, pending_new_line_event_);
        pending_new_line_event_ = false;

        // Enqueue mark (1*dit or 3*dit) and 1*dit intra-character key-up gaps at full character speed.
        for (size_t s = 0; s < code.size(); ++s) {
            const double mark_ms = (code[s] == '-') ? (3.0 * dit) : dit;
            seg_queue_.push_back({true, mark_ms, false});
            if (s + 1 < code.size()) {
                seg_queue_.push_back({false, dit, false});
            }
        }
        // Final segment is the 3-unit Farnsworth inter-character gap with advances_char = true.
        seg_queue_.push_back({false, 3.0 * space_dit, true});
        return;
    }
}

/// @brief Advances the Morse timing state machine by @p dt_ms milliseconds and returns the resulting key-down state.
/// @param dt_ms Elapsed audio time increment in milliseconds (typically ~0.67 ms per 32-sample sub-block).
/// @return True if key is down at the end of @p dt_ms; false if key is up.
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

        // Consume dt_ms across one or more Morse segments until exhausted or queue empties.
        double remaining = dt_ms;
        while (remaining > 0.0) {
            if (seg_queue_.empty()) {
                if (active_index_ != kNoActive) {
                    auto& item = items_[active_index_];
                    if (item.chars_sent < item.text.size()) {
                        // Load next character from the active item.
                        load_next_char_segments_locked(keyed_events);
                    } else if (!active_is_live_) {
                        // Completed a fixed line item; mark Sent and advance to next queued item.
                        item.state = TxItemState::Sent;
                        active_index_ = kNoActive;
                        need_inter_item_space_ = true;
                        start_next_item_locked();
                    }
                }
                // Still no segments to play (idle or live item waiting for next keystroke): force key-up.
                if (seg_queue_.empty()) {
                    key_down_ = false;
                    result_key_down = false;
                    break;
                }
            }

            // Step through the head segment, consuming either part or all of its remaining duration.
            auto& seg = seg_queue_.front();
            key_down_ = seg.key_down;
            if (remaining < seg.duration_ms) {
                seg.duration_ms -= remaining;
                remaining = 0.0;
            } else {
                remaining -= seg.duration_ms;
                const bool adv = seg.advances_char;
                seg_queue_.pop_front();
                // Increment item.chars_sent when a character's terminating gap finishes.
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

    // Emit live TX characters outside mutex lock so chat transcript / engine callbacks stay deadlock-free.
    if (cb_copy) {
        for (const auto& [ch, is_new] : keyed_events) {
            cb_copy(ch, is_new);
        }
    }

    return result_key_down;
}

/// @brief Reports whether the TX queue currently has active Morse segments or unsent characters in flight.
/// @return True while actively keying; false when idle or paused at the end of a live-typing item.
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

/// @brief Returns the current instantaneous key-down state of the TX scheduler.
/// @return True when carrier key-down is active.
bool TxQueue::is_key_down() const {
    std::lock_guard<std::mutex> lock(mu_);
    return key_down_;
}

/// @brief Returns a thread-safe value snapshot of all items in the TX queue and recent history.
/// @return Vector of TxQueueItem entries.
std::vector<TxQueueItem> TxQueue::snapshot() const {
    std::lock_guard<std::mutex> lock(mu_);
    return items_;
}

}  // namespace kilocw::keyer
