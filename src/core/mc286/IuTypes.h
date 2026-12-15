// SPDX-License-Identifier: MIT
// Copyright (C) 2026-2027 Daniel Balsom
#pragma once
#include "Errors.h"
#include <cstdint>
#include <optional>
#include <vector>

namespace marty::mc286 {

struct IuStep {
    unsigned state, byte, cursor;
    bool consumed;
    uint16_t inputs, outputs;
};

struct IuEntryStep { 
    uint16_t inputs, knownInputs;
    uint16_t outputs, knownOutputs; 
};

struct FormattedInstruction {
    unsigned opcode = 0, length = 0, width = 16;
    bool escaped = false, lock = false, icePrefix = false, invalidEncoding = false;
    bool lengthFault = false;
    std::optional<bool> repeatWhileZF;
    std::optional<unsigned> segmentOverride, modrm;
    std::optional<uint16_t> first, second;
    uint16_t entry = 0, opcodeControls = 0, modrmControls = 0;
    std::vector<IuStep> steps;
    std::vector<IuEntryStep> entrySteps;
};

// Fixed-width instruction FIFO field with explicit per-bit validity mask.
template<unsigned Width> struct IuField {
    static constexpr uint32_t mask = (1u << Width) - 1;
    uint32_t bits = 0, known = 0;

    static IuField value(uint32_t bits, uint32_t known = mask) {
        return {bits & known & mask, known & mask};
    }

    uint32_t require(uint32_t lanes = mask) const {
        if ((known & lanes) != lanes) {
            unsupported("unknown instruction FIFO field lanes");
        }

        return bits & lanes;
    }
};

} // namespace marty::mc286
