// SPDX-License-Identifier: MIT
// Copyright (C) 2026-2027 Daniel Balsom
#pragma once
#include "constants.h"
#include <cstdint>
#include <string>

namespace marty::mc286 {

std::string hex(uint64_t value, unsigned digits = 4);

struct UnresolvedEffect { std::string key, detail; };

inline constexpr bool ordinaryDestination(const unsigned selector) {
    return selector < data::destinations.size() && data::destinations[selector].ordinary;
}

}
