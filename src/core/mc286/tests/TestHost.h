// SPDX-License-Identifier: MIT
// Copyright (C) 2026-2027 Daniel Balsom
#pragma once
#include "GeneratedCpu.h"
#include <cassert>
#include <optional>
#include <vector>

struct TestHost {
    struct Access { uint32_t address; unsigned bytes; bool fetch, io, write; uint16_t value; };
    std::vector<uint8_t> memory = std::vector<uint8_t>(1u << 24, 0);
    std::vector<Access> accesses;
    unsigned waits = 0, remaining = 0, starts = 0, completions = 0, acknowledgements = 0;
    uint64_t ticks = 0;
    bool active = false, lock = false, halt = false, intr = false, tracing = true;
    uint16_t interruptVector = 0x20;
    std::optional<uint16_t> firstAcknowledgeWord;
    uint64_t textBytes = 0;
    std::vector<uint8_t> posts;
    void startAccess(uint32_t a, unsigned n, bool fetch, bool io, bool write, bool ack) {
        (void)a; (void)fetch; (void)io; (void)write; (void)ack;
        assert(!active && (n == 1 || n == 2));
        active = true; remaining = waits; ++starts;
    }
    bool ready() { assert(active); return remaining == 0; }
    void finish() { assert(active && remaining == 0); active = false; ++completions; }
    uint16_t read(uint32_t a, unsigned n, bool fetch, bool io, uint64_t) {
        finish();
        uint16_t value = 0;

        for (unsigned i = 0; i < n; ++i) { value |= uint16_t(io ? 0xFF : memory[(a + i) & 0xFFFFFF]) << (i * 8); }

        if (tracing) { accesses.push_back({a, n, fetch, io, false, value}); }

        return value;
    }
    void write(uint32_t a, uint16_t value, unsigned n, bool io, uint64_t) {
        finish();

        for (unsigned i = 0; i < n; ++i) {
            if (!io) { memory[(a + i) & 0xFFFFFF] = uint8_t(value >> (i * 8)); }

            if (io && ((a + i) & 0xFFFF) == 0x190) { posts.push_back(uint8_t(value >> (i * 8))); }

            if (io && ((a + i) & 0xFFFF) == 0x191) { ++textBytes; }
        }

        if (tracing) { accesses.push_back({a, n, false, io, true, value}); }
    }
    uint16_t acknowledge() {
        finish();
        return ++acknowledgements == 1 ? firstAcknowledgeWord.value_or(interruptVector) : interruptVector;
    }
    void driveWriteData(uint16_t) { assert(active); }
    bool interruptPending() { return intr; }
    void setLock(bool value) { lock = value; }
    void setPassiveOrHalt(bool value) { halt = value; }
    void tick() {
        ++ticks;

        if (remaining) { --remaining; }
    }
    void load(uint32_t address, std::initializer_list<uint8_t> code) {
        std::copy(code.begin(), code.end(), memory.begin() + address);
    }
};
