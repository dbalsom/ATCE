// SPDX-License-Identifier: MIT
// Copyright (C) 2026-2027 Daniel Balsom
#include "MemoryViewerWindow.h"
#include "../core/Cga.h"
#include "../core/Machine.h"

void MemoryViewerWindow::show(bool *open) {
    // ReSharper disable once CppDFAConstantConditions
    if (!_machine) {
        ImGui::Begin("Memory Viewer", open);
        ImGui::Text("No Machine instance available");
        ImGui::End();
        return;
    }

    // ReSharper disable once CppDFAUnreachableCode
    if (_vramMode) {
        // Resolve CGA via machine->getBus()->cga() to avoid storing a direct CGA pointer
        auto* cga = _machine->getBus()->cga();
        if (!cga) {
            ImGui::Begin("VRAM Viewer", open);
            ImGui::Text("CGA unavailable");
            ImGui::End();
            return;
        }
        // DrawWindow manages its own ImGui window and its own Open flag.
        _memEditor.DrawWindow("VRAM Viewer", cga->getMem(), cga->getMemSize());
        // If the memory editor's internal Open was closed via the window close button,
        // propagate that to the external visibility pointer so DebuggerManager hides this window.
        if (! _memEditor.Open) {
            if (open) {
                *open = false;
            }
            // Reset internal flag so the editor is ready next time it's shown.
            _memEditor.Open = true;
        }
        return;
    }

    _memEditor.UserData = _machine->getBus();
    _memEditor.ReadFn = [](const ImU8*, size_t address, void* user) {
        return static_cast<Bus*>(user)->peek(static_cast<uint32_t>(address));
    };
    _memEditor.WriteFn = [](ImU8*, size_t address, ImU8 value, void* user) {
        static_cast<Bus*>(user)->writeMemoryByte(static_cast<uint32_t>(address), value);
    };
    _memEditor.DrawWindow("Memory Viewer", nullptr, 1u << 24);
    if (! _memEditor.Open) {
        if (open) {
            *open = false;
        }
        _memEditor.Open = true;
    }
}
