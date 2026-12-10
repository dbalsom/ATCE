// SPDX-License-Identifier: MIT
// Copyright (C) 2026-2027 Daniel Balsom
#pragma once
#include "Errors.h"
#include <array>
#include <cstdint>
#include <optional>

namespace marty::mc286 {

struct PrefetchEntry {
    std::optional<uint8_t> data; // A fetched lane can have an unknown value.
    uint16_t address = 0;        // Offset within CS, including 16-bit wrap.
};

class PrefetchQueue {
public:
    static constexpr unsigned capacity = 6;

    bool empty() const { return count_ == 0; }
    bool full() const { return count_ == capacity; }
    unsigned size() const { return count_; }
    unsigned freeSpace() const { return capacity - count_; }

    const PrefetchEntry& entry(unsigned offset) const {
        if (offset >= count_) { unsupported("prefetch queue index out of range"); }

        return entries_[(head_ + offset) % capacity];
    }

    uint8_t front() const {
        if (empty()) { unsupported("empty prefetch queue"); }

        const auto& data = entries_[head_].data;

        if (!data) { unsupported("unprovided prefetch byte reached decoder"); }

        return *data;
    }

    void push_back(std::optional<uint8_t> data, uint16_t address) {
        if (full()) { unsupported("prefetch queue overflow"); }

        entries_[(head_ + count_) % capacity] = {data, address};
        ++count_;
    }

    void pop_front() {
        (void)front();
        head_ = (head_ + 1) % capacity;
        --count_;
    }

    void clear() { head_ = count_ = 0; }

private:
    std::array<PrefetchEntry, capacity> entries_{};
    unsigned head_ = 0, count_ = 0;
};

} // namespace marty::mc286
