// SPDX-License-Identifier: MIT
// Copyright (C) 2026-2027 Daniel Balsom
#include "CycleLogWindow.h"
#include <algorithm>
#include <imgui/imgui.h>

void CycleLogWindow::show(bool* open) {
    if (!ImGui::Begin("Cycle Log", open)) { ImGui::End(); return; }
    bool enabled = _machine->isCycleLogging();
    if (ImGui::Checkbox("Enable logging", &enabled)) { _machine->setCycleLogging(enabled); }
    ImGui::SameLine();
    if (ImGui::Button("Clear")) { _machine->clearCycleLog(); }
    ImGui::SameLine();
    ImGui::Checkbox("Auto-scroll", &_autoScroll);
    if (ImGui::InputInt("Capacity", &_capacityUI)) {
        _capacityUI = std::max(0, _capacityUI);
        _machine->setCycleLogCapacity(size_t(_capacityUI));
    }
    ImGui::TextUnformatted("     Cycle   uPC   Phase    Status Address  A0 BHE#  Data");
    ImGui::BeginChild("286 clocks", {}, false, ImGuiWindowFlags_HorizontalScrollbar);
    const auto& log = _machine->getCycleLogBuffer();
    ImGuiListClipper clipper;
    clipper.Begin(int(log.size()));
    while (clipper.Step()) {
        for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i) { ImGui::TextUnformatted(log[i].c_str()); }
    }
    if (_autoScroll && !log.empty()) { ImGui::SetScrollY(ImGui::GetScrollMaxY()); }
    ImGui::EndChild();
    ImGui::End();
}
