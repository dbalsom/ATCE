// SPDX-License-Identifier: MIT
// Copyright (C) 2026-2027 Daniel Balsom
#pragma once

#include <array>
#include <cstdint>
#include <string_view>

// The values are the drive type codes in the two nibbles of AT CMOS byte 10h.
enum class FloppyDriveType : uint8_t { None, K360, M1200, K720, M1440 };

using FloppyDriveTypes = std::array<FloppyDriveType, 2>;
inline constexpr FloppyDriveTypes kDefaultFloppyDrives{FloppyDriveType::M1200, FloppyDriveType::M1440};

inline constexpr std::string_view floppyDriveLabel(FloppyDriveType type) {
    switch (type) {
        case FloppyDriveType::K360: return "5.25\" 360 KB";
        case FloppyDriveType::M1200: return "5.25\" 1.2 MB";
        case FloppyDriveType::K720: return "3.5\" 720 KB";
        case FloppyDriveType::M1440: return "3.5\" 1.44 MB";
        default: return "None";
    }
}
