// SPDX-License-Identifier: MIT
// Copyright (C) 2026-2027 Daniel Balsom
#include "Pit.h"
#include <iterator>
#include <stdexcept>

namespace {
void check(bool condition, const char* message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}

uint8_t status0(PIT& pit) {
    pit.write(3, 0xe2);
    return pit.read(0);
}

// The 8254 adds the ability to interleave reads and writes, something that
// causes all sorts of weird open-bus type behavior on the 8253.
void readBackAndInterleave() {
    PIT pit;
    pit.setGate(0, true);
    pit.write(3, 0x30); // Channel 0, mode 0, low then high.
    pit.write(0, 0x00);
    pit.write(0, 0x12);
    pit.write(3, 0xe2); // Latch status while NULL COUNT is set.
    pit.tick(); // Loading the count clears NULL COUNT.
    check(status0(pit) == 0x70, "a second status request preserves the unread sample");
    pit.tick();
    pit.write(3, 0xc2); // Award reads status, low byte and high byte.
    pit.tick();
    pit.write(3, 0x00); // An unread count latch retains its first sample.
    check(pit.read(0) == 0x30 && pit.read(0) == 0xff, "status precedes latched count 11FFh");

    pit.write(0, 0xcd);
    check(status0(pit) == 0x30, "a low-byte write alone leaves NULL clear");
    check(pit.read(0) == 0x11, "writes and status reads preserve the pending high byte");

    pit.write(0, 0xab);
    check(status0(pit) == 0x70, "completing a two-byte write sets NULL");

    pit.tick();
    check(pit.read(0) == 0xcd, "live read starts with the new low byte");

    pit.write(0, 0x34);
    check(pit.read(0) == 0xab, "live read and write byte positions are independent");

    pit.write(0, 0x12);
    pit.tick();
    check(pit.read(0) == 0x34 && pit.read(0) == 0x12, "interleaved writes installed 1234h");
}

void squareWave() {
    PIT pit;
    pit.setGate(0, true);
    pit.write(3, 0x1e); // Mode 3 alias, low byte only.
    pit.write(0, 5);

    // Figure 18 in Intel's 8254 datasheet, odd divisor.
    constexpr uint8_t counts[] = {4, 2, 0, 4, 2, 4, 2, 0};
    constexpr bool levels[] = {true, true, true, false, false, true, true, true};
    for (unsigned i = 0; i < std::size(counts); ++i) {
        pit.tick();
        pit.write(3, 0xc2);
        check(pit.read(0) == (levels[i] ? 0x9e : 0x1e), "mode 3 OUT and programmed alias");
        check(pit.read(0) == counts[i], "mode 3 odd-divisor count on each clock");
    }

    pit.write(0, 6);
    check(status0(pit) == 0xde, "a new divisor waits for the half-cycle to end");

    pit.tick();
    check(status0(pit) == 0x1e && pit.read(0) == 6, "new even divisor loads on falling OUT");

    pit.tick();
    check(!pit.getOutput(0) && pit.read(0) == 4, "even divisor decrements by two");

    pit.setGate(0, false);
    pit.tick();
    check(pit.getOutput(0) && pit.read(0) == 4, "low GATE forces OUT high and holds the count");

    pit.setGate(0, true);
    pit.tick();
    check(pit.getOutput(0) && pit.read(0) == 6, "rising GATE restarts a full high half-cycle");

    pit.tick();
    pit.tick();
    pit.tick();
    check(!pit.getOutput(0) && pit.read(0) == 6, "even high half lasts exactly N/2 clocks");
}

void triggersAndWraparound() {
    PIT pit;
    for (const uint8_t word : {0x12, 0x1a}) { // One-shot and hardware strobe.
        pit.write(3, word);
        pit.write(0, 2);
        pit.tick();
        check(status0(pit) == (0xc0 | word), "hardware-triggered count waits for GATE");

        pit.setGate(0, true);
        pit.setGate(0, false);
        pit.tick();
        const bool strobe = word == 0x1a;
        check(pit.getOutput(0) == strobe && pit.read(0) == 2, "trigger loads on next clock");

        pit.tick();
        pit.tick();
        check(pit.getOutput(0) != strobe && pit.read(0) == 0, "terminal count changes OUT");

        pit.tick();
        check(pit.getOutput(0) && pit.read(0) == 0xff, "count continues after terminal count");
    }

    pit.setGate(0, true);
    pit.write(3, 0x37); // Mode 3, packed BCD, zero divisor represents 10,000.
    pit.write(0, 0);
    pit.write(0, 0);
    pit.tick();
    pit.tick();
    check(pit.read(0) == 0x98 && pit.read(0) == 0x99, "BCD square wave wraps to 9998");
}

void rateAndStrobeReloads() {
    PIT pit;
    pit.setGate(0, true);
    pit.write(3, 0x14); // Mode 2, low byte only.
    pit.write(0, 3);
    pit.tick();
    pit.write(0, 5);
    pit.tick();
    check(pit.read(0) == 2 && status0(pit) == 0xd4, "mode 2 finishes the old period");

    pit.tick();
    check(pit.read(0) == 1 && status0(pit) == 0x54, "mode 2 pulses low at count one");

    pit.tick();
    check(pit.read(0) == 5 && status0(pit) == 0x94, "mode 2 reloads on the next rising OUT");

    pit.write(3, 0x38); // Mode 4, low then high.
    pit.write(0, 3);
    pit.write(0, 0);
    pit.tick();
    pit.write(0, 2);
    pit.tick();
    check(pit.read(0) == 2 && pit.read(0) == 0, "mode 4 keeps counting during a partial write");

    pit.write(0, 0);
    pit.tick();
    check(pit.read(0) == 2 && pit.read(0) == 0, "mode 4 reloads after a complete write");

    pit.tick();
    pit.tick();
    check(!pit.getOutput(0), "mode 4 strobes at terminal count");

    pit.tick();
    check(pit.getOutput(0), "mode 4 strobe lasts one clock");
}
} // namespace

int main() {
    readBackAndInterleave();
    squareWave();
    triggersAndWraparound();
    rateAndStrobeReloads();
}
