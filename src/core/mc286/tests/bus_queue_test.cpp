// SPDX-License-Identifier: MIT
// Copyright (C) 2026-2027 Daniel Balsom
#include "RingQueue.h"
#include <algorithm>
#include <cassert>
#include <cstdint>
#include <deque>
#include <iostream>

int main() {
    marty::mc286::RingQueue<uint32_t, 2> queue;
    std::deque<uint32_t> expected;
    uint32_t random = 7;

    for (unsigned n = 0; n < 20000; ++n) {
        random = random * 1664525 + 1013904223;

        if (expected.empty() || (random & 3) != 0) {
            queue.push_back(n); expected.push_back(n);
        } else {
            queue.pop_front(); expected.pop_front();
        }

        assert(queue.size() == expected.size());

        if (!expected.empty()) { assert(queue.front() == expected.front() && queue.back() == expected.back()); }

        if (n % 137 == 0) {
            const auto copy = queue;

            assert(std::equal(copy.begin(), copy.end(), expected.begin(), expected.end()));

            auto moved = std::move(queue);

            assert(queue.empty());

            queue.push_back(123); // The moved-from inline storage is reusable.
            queue = std::move(moved);

            assert(std::equal(queue.begin(), queue.end(), expected.begin(), expected.end()));
        }

        if (n % 503 == 0) { queue.clear(); expected.clear(); }
    }

    queue = marty::mc286::RingQueue<uint32_t, 2>{};
    queue.push_back(1); queue.push_back(2); queue.pop_front();
    queue.push_back(3); queue.push_back(queue.front());

    assert(queue[0] == 2 && queue[1] == 3 && queue[2] == 2);

    *std::find(queue.begin(), queue.end(), 3) = 4;

    assert(queue[1] == 4);

    std::cout << "PASS: bus queue wrap, growth, copy, move, reuse, and iteration\n";
}
