// SPDX-License-Identifier: MIT
// Copyright (C) 2026-2027 Daniel Balsom
#pragma once

#include "../core/FloppyConfig.h"
#include <SDL3/SDL.h>
#include <optional>
#include <string>

struct FloppyMount {
    uint8_t drive;
    std::string path;
};

class FloppyDrop {
public:
    void init(SDL_Renderer* renderer, FloppyDriveTypes types);
    void handle(const SDL_DropEvent& event);
    std::optional<FloppyMount> draw(std::string& error);

private:
    FloppyDriveTypes types_{};
    std::array<SDL_Texture*, 2> icons_{}; // Lifetime owned by the SDL renderer.
    std::optional<SDL_FPoint> position_;
    std::string path_;
    unsigned files_ = 0;
    bool dragging_ = false;
    bool released_ = false;
};
