// SPDX-License-Identifier: MIT
// Copyright (C) 2026-2027 Daniel Balsom
#include "PrefetchQueue.h"
#include "Biu.h"
#include <iostream>
#include <stdexcept>

using namespace marty::mc286;

static void check(bool condition, const char* message) {
    if (!condition) { throw std::runtime_error(message); }
}

int main() {
    Biu biu;
    auto& queue = biu.prefetchQueue();
    biu.flushPrefetch(0xFFFF);
    const auto stale = biu.requestPrefetch(2).value();

    check(!biu.requestPrefetch(1), "second prefetch accepted");

    biu.flushPrefetch(0xFFFF);
    const auto current = biu.requestPrefetch(2).value();

    check(!biu.completePrefetch(stale, 0xAAAA) && queue.empty(), "stale prefetch published");
    check(biu.completePrefetch(current, 0x2211), "word prefetch rejected");
    check(queue.front() == 0x11 && queue.entry(0).address == 0xFFFF, "wrong low byte or IP");

    queue.pop_front();

    check(queue.front() == 0x22 && queue.entry(0).address == 0 && biu.fetchOffset() == 1,
          "wrong high byte or wrapped IP");

    // Fill through the ring boundary, leaving just one slot for the last fetch.
    for (unsigned i = 0; i < 2; ++i) {
        check(biu.completePrefetch(biu.requestPrefetch(2).value(), 0x4433), "word fill failed");
    }

    check(queue.freeSpace() == 1 && !biu.requestPrefetch(2), "word admitted into one slot");
    check(biu.completePrefetch(biu.requestPrefetch(1).value(), 0xAA55), "byte fill failed");
    check(queue.full() && queue.entry(5).data == 0x55 && queue.entry(5).address == 5,
          "single-byte fetch at ring boundary");

    biu.flushPrefetch(0x1000);

    check(queue.empty() && biu.fetchOffset() == 0x1000, "flush retained old bytes or offset");
    check(biu.completePrefetchLanes(biu.requestPrefetch(2).value(), {0x90, std::nullopt}),
          "partly known word rejected");
    queue.pop_front();

    check(queue.size() == 1 && !queue.entry(0).data && queue.entry(0).address == 0x1001,
          "unknown lane lost its slot or address");

    try { (void)queue.front(); }
    catch (const Unsupported&) {
        std::cout << "PASS: prefetch wrap, capacity, lanes, and flush\n";
        return 0;
    }

    throw std::runtime_error("decoder consumed an unknown byte");
}
