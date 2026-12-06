//---------------------------------------------
// @file: core/include/kilocw/dsp/monitor_ring.hpp
// @author: John Durham (KD8UFZ)
// @date: 2026-12-06
// @description: Lock-free single-producer single-consumer (SPSC) audio ring buffer with clock-drift latency protection for live RX speaker monitoring.
// @license: SPDX-License-Identifier: GPL-3.0-or-later
//---------------------------------------------

#pragma once

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <vector>

namespace kilocw::dsp {

/// @brief Lock-free Single-Producer Single-Consumer (SPSC) audio pass-through ring buffer.
/// @details Designed for ultra-low-latency live RX-to-speaker monitor routing between
/// separate audio capture (producer) and playback (consumer) threads without mutex locks.
/// Uses power-of-two capacity bitmasking, acquire/release atomic indices, and a latency
/// ceiling to prevent asynchronous clock drift from building up unbounded audio delay.
class MonitorRingBuffer {
public:
    /// @brief Constructs the ring buffer rounded up to the next power of two (minimum 1024 samples).
    /// @param capacity_pow2 Requested minimum sample capacity (default 8192 samples).
    explicit MonitorRingBuffer(size_t capacity_pow2 = 8192)
        : cap_(next_pow2(std::max<size_t>(capacity_pow2, 1024))),
          mask_(cap_ - 1),
          buf_(cap_, 0.0f) {}

    /// @brief Discards all buffered samples by advancing the read cursor to the current write cursor.
    /// @note Safe to invoke from the consumer side or while streaming is stopped.
    void clear() noexcept {
        // Observe the producer's latest committed write position.
        const size_t w = write_idx_.load(std::memory_order_acquire);
        // Publish read index equal to write index so available_read() becomes zero.
        read_idx_.store(w, std::memory_order_release);
    }

    /// @brief Returns the number of unread samples currently available in the buffer.
    /// @return Sample count ready to be popped by the consumer.
    size_t available_read() const noexcept {
        // Synchronize with producer writes before computing unread distance.
        const size_t w = write_idx_.load(std::memory_order_acquire);
        // Consumer owns read_idx_, so relaxed ordering suffices for the local cursor.
        const size_t r = read_idx_.load(std::memory_order_relaxed);
        // Unsigned subtraction wraps cleanly even across size_t rollover.
        return w - r;
    }

    /// @brief Appends incoming audio samples from the producer thread without blocking.
    /// @details Intended for the CoreAudio/ALSA RX input thread. Safely drops excess
    /// overflow when the consumer stalls and skips writes whenever the buffered backlog
    /// exceeds `max_latency_samples`, preventing clock-drift lag accumulation.
    /// @param samples Pointer to contiguous mono float input samples.
    /// @param count Number of samples to enqueue.
    /// @param max_latency_samples Maximum permitted backlog before dropping new input (default 2400, ~50 ms at 48 kHz).
    void push(const float* samples, size_t count, size_t max_latency_samples = 2400) noexcept {
        // Early out on null pointer or empty write request.
        if (samples == nullptr || count == 0) {
            return;
        }

        // Load producer's own write index (relaxed) and consumer's read index (acquire).
        size_t w = write_idx_.load(std::memory_order_relaxed);
        const size_t r = read_idx_.load(std::memory_order_acquire);
        const size_t used = w - r;

        // If consumer isn't reading or drifted behind, skip incoming overflow safely
        if (used + count > cap_ - 1) {
            // Compute remaining free slots while reserving 1 slot to distinguish full from empty.
            const size_t space = (cap_ - 1 > used) ? (cap_ - 1 - used) : 0;
            if (space == 0) {
                return;
            }
            // Keep the most recent `space` samples from the incoming block.
            samples += (count - space);
            count = space;
        }

        // Prevent runaway latency accumulation (> ~50 ms at 48 kHz)
        if (used > max_latency_samples) {
            return;
        }

        // Copy samples into circular storage using power-of-two bitmask wrap-around.
        for (size_t i = 0; i < count; ++i) {
            buf_[(w + i) & mask_] = samples[i];
        }
        // Release-store the updated write cursor so sample writes become visible to the consumer.
        write_idx_.store(w + count, std::memory_order_release);
    }

    /// @brief Reads up to `count` audio samples into `out` from the consumer thread.
    /// @details Intended for the CoreAudio/ALSA output callback. If fewer than `count`
    /// samples are available, the trailing portion of `out` is cleanly zero-filled to
    /// prevent uninitialized memory clicks during underruns.
    /// @param out Destination buffer for mono float samples.
    /// @param count Number of output samples requested.
    /// @return Actual number of live samples read from the ring buffer (excluding zero-fill).
    size_t pop(float* out, size_t count) noexcept {
        // Early out on null output buffer or zero-length read.
        if (out == nullptr || count == 0) {
            return 0;
        }

        // Acquire producer's write cursor to guarantee visibility of buffered samples.
        const size_t w = write_idx_.load(std::memory_order_acquire);
        size_t r = read_idx_.load(std::memory_order_relaxed);
        const size_t avail = w - r;
        const size_t to_read = std::min(avail, count);

        // Copy available samples out of circular storage.
        for (size_t i = 0; i < to_read; ++i) {
            out[i] = buf_[(r + i) & mask_];
        }
        // Zero-fill any underrun tail so playback remains glitch-free.
        for (size_t i = to_read; i < count; ++i) {
            out[i] = 0.0f;
        }

        // Publish updated read cursor so the producer can reclaim consumed slots.
        read_idx_.store(r + to_read, std::memory_order_release);
        return to_read;
    }

    /// @brief Discards older buffered audio on the consumer side, retaining at most `keep_samples`.
    /// @details Called while monitoring is muted or TX is active so that unmuting plays
    /// fresh live RX audio immediately with zero stale backlog.
    /// @param keep_samples Number of most-recent samples to retain in the buffer (default 0).
    void drain_to_latest(size_t keep_samples = 0) noexcept {
        // Read producer write cursor and local read cursor to determine current backlog.
        const size_t w = write_idx_.load(std::memory_order_acquire);
        const size_t r = read_idx_.load(std::memory_order_relaxed);
        const size_t avail = w - r;
        // Advance read cursor forward if backlog exceeds the requested retention window.
        if (avail > keep_samples) {
            read_idx_.store(w - keep_samples, std::memory_order_release);
        }
    }

private:
    /// @brief Computes the smallest power of two greater than or equal to `v`.
    /// @param v Minimum required capacity.
    /// @return Power-of-two capacity >= `v`.
    static size_t next_pow2(size_t v) noexcept {
        // Double `p` starting at 1 until it meets or exceeds `v`.
        size_t p = 1;
        while (p < v) {
            p <<= 1;
        }
        return p;
    }

    /// @brief Power-of-two total capacity of `buf_` in samples.
    size_t cap_;
    /// @brief Bitmask (`cap_ - 1`) used for fast modulo indexing into `buf_`.
    size_t mask_;
    /// @brief Contiguous circular sample storage.
    std::vector<float> buf_;
    /// @brief Monotonic producer write index (unmasked; masked on buffer access).
    std::atomic<size_t> write_idx_{0};
    /// @brief Monotonic consumer read index (unmasked; masked on buffer access).
    std::atomic<size_t> read_idx_{0};
};

}  // namespace kilocw::dsp
