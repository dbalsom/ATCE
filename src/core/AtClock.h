// SPDX-License-Identifier: MIT
// Copyright (C) 2026-2027 Daniel Balsom
#pragma once

#include <cstdint>

enum class AtCrystal : uint8_t { MHz12 = 12, MHz16 = 16 };

// The 286 and ISA CLK share the divided AT crystal. ISA OSC is free-running
// and also supplies the divide-by-12 input clock for all three PIT channels.
class AtClock {
public:
    static constexpr AtCrystal kDefaultCrystal = AtCrystal::MHz16;
    static constexpr unsigned kDivider = 2;
    static constexpr unsigned kOscHz = 14'318'180;
    static constexpr unsigned kPitDivider = 12;
    static constexpr double kPitHz = double(kOscHz) / kPitDivider;

    explicit AtClock(AtCrystal crystal) : bus_hz_(unsigned(crystal) * 1'000'000 / kDivider) {}

    [[nodiscard]] unsigned busHz() const { return bus_hz_; }
    [[nodiscard]] uint64_t cycles() const { return cycles_; }
    [[nodiscard]] bool oscHigh() const { return osc_phase_ < bus_hz_ / 2; }

    void reset() {
        cycles_ = 0;
        osc_phase_ = 0;
    }

    // Advance one CLK period and return every OSC rising edge since the
    // previous sample. The fractional part is in units of 1 / bus_hz_.
    unsigned tick() {
        ++cycles_;
        osc_phase_ += osc_fraction_;
        unsigned edges = osc_whole_;
        if (osc_phase_ >= bus_hz_) {
            osc_phase_ -= bus_hz_;
            ++edges;
        }
        return edges;
    }

private:
    const unsigned bus_hz_;
    // Split OSC / CLK once, so the per-cycle path only needs a single carry.
    const unsigned osc_whole_ = kOscHz / bus_hz_;
    const unsigned osc_fraction_ = kOscHz % bus_hz_;
    unsigned osc_phase_ = 0;
    uint64_t cycles_ = 0;
};
