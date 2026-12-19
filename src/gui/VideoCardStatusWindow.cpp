// SPDX-License-Identifier: MIT
// Copyright (C) 2026-2027 Daniel Balsom
#include "VideoCardStatusWindow.h"

#include <bitset>
#include <imgui/imgui.h>
#include "../core/Machine.h"

namespace {
void showRegisters(const char* name, std::span<const uint8_t> values) {
    ImGui::TextUnformatted(name);
    if (ImGui::BeginTable(name, 8, ImGuiTableFlags_Borders | ImGuiTableFlags_SizingFixedFit)) {
        for (unsigned i = 0; i < values.size(); ++i) {
            ImGui::TableNextColumn();
            ImGui::TextDisabled("%02X", i);
            ImGui::SameLine();
            ImGui::Text("%02X", values[i]);
        }
        ImGui::EndTable();
    }
}

void showVga(const Vga& card) {
    const auto& regs = card.registers();
    const auto& frame = card.frontBuffer();
    ImGui::Text("%s   %u x %u   %s", card.name(), frame.width, frame.height,
                (regs.attribute[0x10] & 1) ? "Graphics" : "Text");
    ImGui::Text("Frame %llu    Scanline %u    Column %u", static_cast<unsigned long long>(card.frameCount()),
                card.scanline(), card.column());
    ImGui::Text("Misc output %02X    Feature control %02X", regs.misc, regs.feature);
    if (const auto switches = card.dipSwitches()) {
        ImGui::Text("DIP switches %s    IRQ 9 %s", std::bitset<4>(*switches).to_string().c_str(),
                    card.interruptPending() ? "on" : "off");
    }
    if (const auto mask = card.dacMask()) {
        ImGui::Text("DAC pixel mask %02X", *mask);
    }
    ImGui::Text("Read mode %u    Write mode %u    Attribute flip-flop %s",
                (regs.graphics[5] >> 3) & 1, regs.graphics[5] & 3, regs.attr_data ? "data" : "address");
    showRegisters("Latches", regs.latches);
    showRegisters("Sequencer", regs.sequencer);
    showRegisters("Graphics Controller", regs.graphics);
    showRegisters("Attribute Controller", card.attributeRegisters());
    showRegisters("CRTC", regs.crtc);
}
} // namespace

void VideoCardStatusWindow::show(bool* open) {
    if (ImGui::Begin("Video Card Status", open)) {
        if (_machine) {
            showVga(_machine->getBus()->vga());
        } else {
            ImGui::TextUnformatted("No Machine instance");
        }
    }
    ImGui::End();
}
