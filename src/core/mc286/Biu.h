// SPDX-License-Identifier: MIT
// Copyright (C) 2026-2027 Daniel Balsom
#pragma once

#include "PrefetchQueue.h"
#include <tuple>

namespace marty::mc286 {

using PrefetchLanes = std::tuple<std::optional<uint8_t>, std::optional<uint8_t>>;

struct PrefetchRequest {
    uint64_t serial = 0;
    uint16_t offset = 0;
    unsigned count = 0;
    bool operator==(const PrefetchRequest& b) const {
        return serial == b.serial && offset == b.offset && count == b.count;
    }
};

class Biu {
public:
    PrefetchQueue& prefetchQueue() { return prefetch_queue_; }
    const PrefetchQueue& prefetchQueue() const { return prefetch_queue_; }
    uint16_t fetchOffset() const { return fetch_offset_; }
    uint32_t fetchOffsetLinear() const { return fetch_wrapped_ ? 0x10000u : uint32_t(fetch_offset_); }
    uint64_t fetchGeneration() const { return fetch_generation_; }
    const std::optional<PrefetchRequest>& pendingPrefetch() const { return pending_prefetch_; }

    void flushPrefetch(uint16_t target);
    std::optional<PrefetchRequest> requestPrefetch(unsigned count);
    bool completePrefetch(const PrefetchRequest& request, uint16_t data);
    // The low lane is first. An empty optional is an unknown fetched byte.
    bool completePrefetchLanes(const PrefetchRequest& request, PrefetchLanes data);

private:
    PrefetchQueue prefetch_queue_;
    uint16_t fetch_offset_ = 0;
    bool fetch_wrapped_ = false;
    uint64_t serial_ = 0, fetch_generation_ = 0;
    std::optional<PrefetchRequest> pending_prefetch_;
};

} // namespace marty::mc286
