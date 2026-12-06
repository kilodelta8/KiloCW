// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 John Durham (KD8UFZ)

#pragma once

#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <mutex>
#include <string>
#include <vector>

#include "kilocw/types.hpp"

namespace kilocw::keyer {

// Sequential FIFO CW string queue & precision Morse timing state machine.
// Supports both Send-on-Enter (line-buffered FIFO) and Send-As-You-Type
// (character-by-character live keying).
class TxQueue {
public:
    TxQueue() = default;

    void set_mode(TxSendMode mode);
    TxSendMode mode() const;

    void set_wpm(float wpm);
    float wpm() const;

    // Optional Farnsworth effective speed (0 = disabled/standard spacing).
    void set_farnsworth_wpm(float eff_wpm);
    float farnsworth_wpm() const;

    // Invoked when a character begins keying (useful for live chat-room TX stream).
    using CharKeyedCallback = std::function<void(char ch, bool new_line)>;
    void set_char_keyed_callback(CharKeyedCallback cb);

    // Enqueue a complete string (Send-on-Enter). Returns assigned item ID.
    uint64_t enqueue_line(const std::string& text);

    // Append live character(s) (Send-As-You-Type). Appends to active live item
    // or starts a new [SENDING] item immediately.
    uint64_t append_live_char(char ch);

    // Immediately abort active transmission, clear queued items, and force key-up.
    void abort();

    // Clear completed [SENT] / [ABORTED] history items while leaving active/queued intact.
    void clear_history();

    // Advance the Morse state machine by dt_ms milliseconds.
    // Returns true if key should currently be DOWN, false if UP.
    bool advance_ms(double dt_ms);

    bool is_transmitting() const;
    bool is_key_down() const;

    // Thread-safe snapshot of queue items (sent history + active + queued).
    std::vector<TxQueueItem> snapshot() const;

private:
    struct TimedSegment {
        bool key_down;
        double duration_ms;
        bool advances_char;  // true on final segment of a character
    };

    void start_next_item_locked();
    void load_next_char_segments_locked(std::vector<std::pair<char, bool>>& keyed_events);
    double dit_ms_locked() const noexcept;
    double spacing_dit_ms_locked() const noexcept;

    mutable std::mutex mu_;
    TxSendMode mode_ = TxSendMode::SendOnEnter;
    float wpm_ = kDefaultTxWpm;
    float farnsworth_wpm_ = 0.0f;
    uint64_t next_id_ = 1;
    CharKeyedCallback char_keyed_cb_;
    bool pending_new_line_event_ = false;

    std::vector<TxQueueItem> items_;
    size_t active_index_ = static_cast<size_t>(-1);
    bool active_is_live_ = false;
    bool need_inter_item_space_ = false;

    std::deque<TimedSegment> seg_queue_;
    bool key_down_ = false;

    static constexpr size_t kMaxHistoryItems = 64;
};

}  // namespace kilocw::keyer
