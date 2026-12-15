// SPDX-License-Identifier: MIT
// Copyright (C) 2026-2027 Daniel Balsom
#include "Biu.h"
#include "Errors.h"

namespace marty::mc286 {

void Biu::flushPrefetch(uint16_t target) {
    prefetch_queue_.clear();
    fetch_offset_ = target;
    fetch_wrapped_ = false;
    pending_prefetch_.reset();
    ++serial_;
    ++fetch_generation_;
}

std::optional<PrefetchRequest> Biu::requestPrefetch(unsigned count) {
    if (count == 0 || count > 2) {
        unsupported("prefetch must request one or two bytes");
    }

    if (pending_prefetch_ || count > prefetch_queue_.freeSpace()) {
        return std::nullopt;
    }

    pending_prefetch_ = PrefetchRequest{++serial_, fetch_offset_, count};
    return pending_prefetch_;
}

bool Biu::completePrefetch(const PrefetchRequest& request, uint16_t data) {
    return completePrefetchLanes(request, {uint8_t(data), uint8_t(data >> 8)});
}

bool Biu::completePrefetchLanes(const PrefetchRequest& request, PrefetchLanes data) {
    if (!pending_prefetch_ || !(*pending_prefetch_ == request)) {
        return false;
    }

    if (prefetch_queue_.freeSpace() < request.count) { unsupported("prefetch reservation lost"); }

    prefetch_queue_.push_back(std::get<0>(data), request.offset);

    if (request.count == 2) {
        prefetch_queue_.push_back(std::get<1>(data), uint16_t(request.offset + 1));
    }

    const uint32_t next = uint32_t(request.offset) + request.count;
    fetch_offset_ = uint16_t(next);
    fetch_wrapped_ = fetch_wrapped_ || next > 0xFFFFu;
    pending_prefetch_.reset();
    return true;
}


} // namespace marty::mc286
