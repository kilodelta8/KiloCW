// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 John Durham (KD8UFZ)

#pragma once

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <vector>

namespace kilocw::dsp {

// Lock-free Single-Producer Single-Consumer (SPSC) audio pass-through ring buffer
// for ultra-low-latency live RX -> Speaker Monitor routing with clock-drift guard.
class MonitorRingBuffer {
public:
    explicit MonitorRingBuffer(size_t capacity_pow2 = 8192)
        : cap_(next_pow2(std::max<size_t>(capacity_pow2, 1024))),
          mask_(cap_ - 1),
          buf_(cap_, 0.0f) {}

    void clear() noexcept {
        const size_t w = write_idx_.load(std::memory_order_acquire);
        read_idx_.store(w, std::memory_order_release);
    }

    size_t available_read() const noexcept {
        const size_t w = write_idx_.load(std::memory_order_acquire);
        const size_t r = read_idx_.load(std::memory_order_relaxed);
        return w - r;
    }

    // Producer (CoreAudio/ALSA RX input thread): pushes samples without blocking.
    // Caps backlog to `max_latency_samples` so hardware clock drift never builds lag.
    void push(const float* samples, size_t count, size_t max_latency_samples = 2400) noexcept {
        if (samples == nullptr || count == 0) {
            return;
        }

        size_t w = write_idx_.load(std::memory_order_relaxed);
        const size_t r = read_idx_.load(std::memory_order_acquire);
        const size_t used = w - r;

        // If consumer isn't reading or drifted behind, skip incoming overflow safely
        if (used + count > cap_ - 1) {
            const size_t space = (cap_ - 1 > used) ? (cap_ - 1 - used) : 0;
            if (space == 0) {
                return;
            }
            samples += (count - space);
            count = space;
        }

        // Prevent runaway latency accumulation (> ~50 ms at 48 kHz)
        if (used > max_latency_samples) {
            return;
        }

        for (size_t i = 0; i < count; ++i) {
            buf_[(w + i) & mask_] = samples[i];
        }
        write_idx_.store(w + count, std::memory_order_release);
    }

    // Consumer (CoreAudio/ALSA output callback): pops up to `count` samples,
    // zero-filling any short underrun cleanly.
    size_t pop(float* out, size_t count) noexcept {
        if (out == nullptr || count == 0) {
            return 0;
        }

        const size_t w = write_idx_.load(std::memory_order_acquire);
        size_t r = read_idx_.load(std::memory_order_relaxed);
        const size_t avail = w - r;
        const size_t to_read = std::min(avail, count);

        for (size_t i = 0; i < to_read; ++i) {
            out[i] = buf_[(r + i) & mask_];
        }
        for (size_t i = to_read; i < count; ++i) {
            out[i] = 0.0f;
        }

        read_idx_.store(r + to_read, std::memory_order_release);
        return to_read;
    }

    // Consumer discard (used while muted or TX active so unmuting has zero stale audio)
    void drain_to_latest(size_t keep_samples = 0) noexcept {
        const size_t w = write_idx_.load(std::memory_order_acquire);
        const size_t r = read_idx_.load(std::memory_order_relaxed);
        const size_t avail = w - r;
        if (avail > keep_samples) {
            read_idx_.store(w - keep_samples, std::memory_order_release);
        }
    }

private:
    static size_t next_pow2(size_t v) noexcept {
        size_t p = 1;
        while (p < v) {
            p <<= 1;
        }
        return p;
    }

    size_t cap_;
    size_t mask_;
    std::vector<float> buf_;
    std::atomic<size_t> write_idx_{0};
    std::atomic<size_t> read_idx_{0};
};

}  // namespace kilocw::dsp
