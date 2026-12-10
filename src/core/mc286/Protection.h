// SPDX-License-Identifier: MIT
// Copyright (C) 2026-2027 Daniel Balsom
// Combinational protection PLA lookup. Input multiplexing, comparator logic,
// and microsequencer redirects are handled by the execution unit.
#pragma once
#include "generated/protection_pla_data.h"

namespace marty::mc286 {
// Protection faults routed through the microcode fault-entry handler.
enum class ProtectionFaultKind { GeneralZero, IoPrivilege, GeneralSelector, CodeTargetLimit, StackZero, StackSelector, InterruptTableLimit };
struct ProtectionFault {
    const char* reason; // Static diagnostic text; no per-fault string allocation.
    ProtectionFaultKind kind = ProtectionFaultKind::GeneralZero;
};

inline uint32_t protectionPla(uint16_t inputs) {
    uint32_t outputs = 0;

    for (const auto& term : data::protection_pla_terms) {
        if ((inputs & term.mask) == term.value) { outputs |= term.output; }
    }

    return outputs;
}

// C0..C5 map to RS[0]..RS[5]; the low 10 bits carry status inputs from the EU.
inline uint16_t protectionInputs(unsigned test, unsigned status) {
    uint16_t native = 0;

    for (unsigned bit = 0; bit < 6; ++bit) { native = uint16_t((native << 1) | ((test >> bit) & 1)); }

    return uint16_t((native << 10) | (status & 0x3FF));
}

} // namespace marty::mc286
