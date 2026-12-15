// SPDX-License-Identifier: MIT
// Copyright (C) 2026-2027 Daniel Balsom
#include "DisassemblyWindow.h"
#include "../core/Disassembler.h"
#include <imgui/imgui.h>
#include <cmath>

void DisassemblyWindow::show(bool* open) {
    if (!_machine) {
        ImGui::Begin("Disassembly", open);
        ImGui::Text("No machine instance");
        ImGui::End();
        return;
    }

    ImGui::Begin("Disassembly", open);
    const uint16_t* s_regs = _machine->registers();
    if (!s_regs) {
        ImGui::Text("Disassembly unavailable");
        ImGui::End();
        return;
    }

    const uint16_t cs = s_regs[1];
    const uint32_t ip = _machine->getInstructionPointer();
    const auto cs_base = _machine->segmentBase(1);
    Disassembler disasm;
    disasm.reset();

    ImGui::BeginChild("##disasm_child", ImVec2(0, 0), true, ImGuiWindowFlags_HorizontalScrollbar);
    const float line_h = ImGui::GetTextLineHeightWithSpacing();
    const ImVec2 child_avail = ImGui::GetContentRegionAvail();
    const int max_lines = std::max(1, static_cast<int>(std::floor(child_avail.y / line_h)));

    uint16_t cur_ip = ip;
    for (int line = 0; line < max_lines; ++line) {
        bool first = true;
        const uint32_t startAddr = (cs_base + cur_ip) & 0xffffff;
        const uint16_t start_ip = cur_ip;
        std::string out = "";
        for (size_t b_count = 0; b_count < Disassembler::MAX_INSTRUCTION_BYTES; ++b_count) {
            const uint8_t byte = _machine->peekPhysical((cs_base + cur_ip) & 0xffffff);
            const auto have_inst = disasm.disassemble(byte, first, out);
            first = false;
            cur_ip = static_cast<uint16_t>(cur_ip + 1);
            if (have_inst) {
                if (_machine->getBus()->isRom(startAddr)) {
                    ImGui::Text("%04X:%04X (ROM)  %s", cs, start_ip, out.c_str());
                }
                else {
                    ImGui::Text("%04X:%04X  %s", cs, start_ip, out.c_str());
                }
                break;
            }
        }
        if (out.empty()) {
            std::string bytes_remaining;
            for (uint16_t pos = start_ip; pos != cur_ip; ++pos) {
                const auto byte = _machine->peekPhysical((cs_base + pos) & 0xffffff);
                bytes_remaining += std::format("{:02X} ", byte);
            }
            ImGui::Text("%04X:%04X  %s", cs, start_ip, bytes_remaining.c_str());
            break;
        }
    }
    ImGui::EndChild();
    ImGui::End();
}
