// SPDX-License-Identifier: MIT
// Copyright (C) 2026-2027 Daniel Balsom
#pragma once
#include <stdexcept>
#include <string>
#include <string_view>

struct CpuSelection {};

inline std::string cpuSelectionName(CpuSelection) { return "Harris 80C286 (mc286)"; }

inline CpuSelection parseCpuSelection(std::string_view core, std::string_view model) {
    if ((core != "mc286" && core != "generated") || (model != "286" && model != "80286")) {
        throw std::invalid_argument("ATCE uses --cpu-core mc286 --cpu-model 286");
    }
    return {};
}
