// SPDX-License-Identifier: MIT
// Copyright (C) 2026-2027 Daniel Balsom
#include "DisplayDebugWindow.h"
#include <imgui.h>

void DisplayDebugWindow::show(bool* open) {
    // The window simply shows the SDL texture if available.
    ImGui::Begin("Display Debug", open);
    if (!_texPtr || !*_texPtr) {
        ImGui::Text("No display texture available");
    }
    else {
        auto* tex = *_texPtr;
        ImGui::Image(tex, ImVec2(static_cast<float>(tex->w), static_cast<float>(tex->h)));
    }
    ImGui::End();
}

