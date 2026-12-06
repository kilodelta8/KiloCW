//---------------------------------------------
// @file: core/include/kilocw/keyer/tx_queue.hpp
// @author: John Durham (KD8UFZ)
// @date: 2026-12-06
// @description: Thread-safe sequential FIFO CW transmission queue and precision Morse timing state machine supporting Farnsworth spacing and live keying.
// @license: SPDX-License-Identifier: GPL-3.0-or-later
//---------------------------------------------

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

/// @brief Sequential FIFO CW string queue and precision Morse timing state machine.
/// @details Converts operator text into timed mark/space keying segments at the configured
/// PARIS WPM rate (with optional Farnsworth inter-character/inter-word spacing). Supports both
/// `TxSendMode::SendOnEnter` (line-buffered FIFO queue) and `TxSendMode::SendAsYouType`
/// (character-by-character live keying) while providing thread-safe queue snapshots for the UI.
class TxQueue {
public:
    /// @brief Constructs an idle TX queue initialized to `SendOnEnter` mode at `kDefaultTxWpm`.
    TxQueue() = default;

    /// @brief Sets the active operator transmit entry mode (`SendOnEnter` or `SendAsYouType`).
    /// @param mode Desired `TxSendMode`.
    void set_mode(TxSendMode mode);

    /// @brief Returns the active operator transmit entry mode.
    /// @return Current `TxSendMode`.
    TxSendMode mode() const;

    /// @brief Sets the character keying speed in words per minute (clamped to `[kMinWpm, kMaxWpm]`).
    /// @param wpm Desired Morse character speed in WPM.
    void set_wpm(float wpm);

    /// @brief Returns the configured character keying speed in words per minute.
    /// @return Active character WPM.
    float wpm() const;

    /// @brief Sets the optional Farnsworth effective speed in WPM (`0` disables Farnsworth spacing).
    /// @details When `0 < eff_wpm < wpm`, individual characters are sent at `wpm` while
    /// inter-character and inter-word pauses are stretched to achieve `eff_wpm` overall cadence.
    /// @param eff_wpm Desired effective WPM, or `0.0f` for standard PARIS timing.
    void set_farnsworth_wpm(float eff_wpm);

    /// @brief Returns the configured Farnsworth effective speed (`0.0f` when disabled).
    /// @return Farnsworth effective WPM.
    float farnsworth_wpm() const;

    /// @brief Callback invoked whenever a character begins keying (drives the live chat-room TX stream).
    /// @details Receives the transmitted ASCII character and a boolean indicating whether this
    /// character starts a new queued TX line/turn.
    using CharKeyedCallback = std::function<void(char ch, bool new_line)>;

    /// @brief Registers the callback notified as each character enters active Morse keying.
    /// @param cb Callable invoked outside the internal queue lock to avoid lock inversion.
    void set_char_keyed_callback(CharKeyedCallback cb);

    /// @brief Enqueues a complete operator text line for sequential FIFO transmission (`SendOnEnter`).
    /// @param text Text payload to transmit.
    /// @return Unique monotonic `TxQueueItem::id` assigned to the enqueued line, or `0` if empty.
    uint64_t enqueue_line(const std::string& text);

    /// @brief Appends a single live character for immediate transmission (`SendAsYouType`).
    /// @details Appends to the active live `[SENDING]` item if one is running, or immediately
    /// allocates and starts a new live `[SENDING]` item.
    /// @param ch Typed ASCII character to key.
    /// @return Unique `TxQueueItem::id` of the active live item, or `0` if ignored.
    uint64_t append_live_char(char ch);

    /// @brief Immediately aborts active transmission, marks pending items as `Aborted`, and forces key-up.
    void abort();

    /// @brief Removes completed `Sent` and `Aborted` history items while preserving active and queued entries.
    void clear_history();

    /// @brief Advances the Morse timing state machine by `dt_ms` milliseconds.
    /// @details Consumes queued `TimedSegment` durations, loads subsequent characters/items on demand,
    /// fires `char_keyed_cb_` outside the mutex for any characters started during the step, and returns
    /// the resulting key-down state.
    /// @param dt_ms Elapsed time step in milliseconds (typically one audio render block).
    /// @return `true` if the transmitter key should currently be DOWN (mark); `false` if UP (space).
    bool advance_ms(double dt_ms);

    /// @brief Returns whether the queue is currently actively transmitting an item or trailing segments.
    /// @return `true` while TX is active; `false` when completely idle.
    bool is_transmitting() const;

    /// @brief Returns the instantaneous key-down state computed by the most recent `advance_ms()` step.
    /// @return `true` if key is currently down; `false` if key is up.
    bool is_key_down() const;

    /// @brief Returns a thread-safe snapshot of all history, active, and queued TX items.
    /// @return Vector of `TxQueueItem` structs in chronological FIFO order.
    std::vector<TxQueueItem> snapshot() const;

private:
    /// @brief Single timed key-down or key-up interval generated for a Morse character or word gap.
    struct TimedSegment {
        /// @brief True for key-down (mark), false for key-up (space).
        bool key_down;
        /// @brief Remaining duration of this segment in milliseconds.
        double duration_ms;
        /// @brief True on the final segment of a character to increment `TxQueueItem::chars_sent`.
        bool advances_char;  // true on final segment of a character
    };

    /// @brief Transitions the next `Queued` item to `Sending` when no item is currently active.
    /// @note Caller must hold `mu_`.
    void start_next_item_locked();

    /// @brief Encodes the next unsent character of the active item into `seg_queue_` and records callback events.
    /// @note Caller must hold `mu_`.
    /// @param[out] keyed_events Accumulates `(char, new_line)` events to dispatch after releasing `mu_`.
    void load_next_char_segments_locked(std::vector<std::pair<char, bool>>& keyed_events);

    /// @brief Computes the elementary dit length in milliseconds (`1200.0 / wpm_`).
    /// @note Caller must hold `mu_`.
    /// @return Character element dit duration in ms.
    double dit_ms_locked() const noexcept;

    /// @brief Computes the Farnsworth-adjusted unit spacing duration in milliseconds for inter-character/word gaps.
    /// @note Caller must hold `mu_`.
    /// @return Spacing unit duration in ms (equals `dit_ms_locked()` when Farnsworth is disabled).
    double spacing_dit_ms_locked() const noexcept;

    /// @brief Mutex synchronizing queue mutations, snapshots, and audio-thread state advancement.
    mutable std::mutex mu_;
    /// @brief Active operator send mode (`SendOnEnter` vs `SendAsYouType`).
    TxSendMode mode_ = TxSendMode::SendOnEnter;
    /// @brief Character keying speed in words per minute.
    float wpm_ = kDefaultTxWpm;
    /// @brief Optional Farnsworth effective speed in WPM (`0.0f` = disabled).
    float farnsworth_wpm_ = 0.0f;
    /// @brief Monotonic ID generator for newly created `TxQueueItem` entries.
    uint64_t next_id_ = 1;
    /// @brief Registered callback fired when each character starts keying.
    CharKeyedCallback char_keyed_cb_;
    /// @brief Signals that the next keyed character begins a fresh queued line for chat bubble splitting.
    bool pending_new_line_event_ = false;

    /// @brief Ordered list of recent sent/aborted items, active item, and queued FIFO items.
    std::vector<TxQueueItem> items_;
    /// @brief Index in `items_` of the currently sending item, or `static_cast<size_t>(-1)` when idle.
    size_t active_index_ = static_cast<size_t>(-1);
    /// @brief True when the active item is accepting live characters in `SendAsYouType` mode.
    bool active_is_live_ = false;
    /// @brief True when an inter-item word gap must be inserted before keying the next queued line.
    bool need_inter_item_space_ = false;

    /// @brief FIFO of upcoming timed mark/space segments for the active Morse character.
    std::deque<TimedSegment> seg_queue_;
    /// @brief Current instantaneous key-down state.
    bool key_down_ = false;

    /// @brief Maximum number of completed history items retained in `items_` before trimming oldest entries.
    static constexpr size_t kMaxHistoryItems = 64;
};

}  // namespace kilocw::keyer
