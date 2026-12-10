// SPDX-License-Identifier: MIT
// Copyright (C) 2026-2027 Daniel Balsom
#pragma once
#include <array>
#include <cstdint>

namespace marty::mc286 {

struct EntryPlaOutput { 
    uint16_t bits = 0; 
    bool invalidEncoding = false;
};

// Expanded PLA connection matrices.
struct IuPlas {
    std::array<EntryPlaOutput, 4096> entry{};
    std::array<uint16_t, 32768> control{};
};

const IuPlas& iuPlas();

unsigned iuControlInputs(unsigned state, unsigned byte, bool escaped, bool direct);
unsigned iuOpcodeInputs(unsigned byte, bool escaped, bool repeat, bool protectedMode);
unsigned iuFeedbackInputs(unsigned selector, unsigned modrm, bool escaped);

} // namespace marty::mc286
