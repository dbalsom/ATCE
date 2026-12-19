// SPDX-License-Identifier: MIT
// Copyright (C) 2026-2027 Daniel Balsom
#pragma once

#include <cstdint>

enum class VideoAdapter
{
    EGA,
    VGA
};

struct VideoConfig
{
    VideoAdapter adapter = VideoAdapter::VGA;
    uint8_t ega_switches = 0b1001; // Enhanced color display
};
