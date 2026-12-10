// SPDX-License-Identifier: MIT
// Copyright (C) 2026-2027 Daniel Balsom
#pragma once

#include <cstdint>
#include <optional>
#include <vector>

namespace marty::mc286 {

struct RegisterView {
    unsigned index = 0, shift = 0, width = 16;
};

enum class Alu { None, Add, Or, Adc, Sbb, And, Sub, Xor, Cmp, Test, Inc, Dec, Not, Neg,
                 Rol, Ror, Rcl, Rcr, Shl, Shr, Sar };

enum class BitAction { Clear, Set, Toggle };
struct BitControl { unsigned target, bit; BitAction action; };

} // namespace marty::mc286
