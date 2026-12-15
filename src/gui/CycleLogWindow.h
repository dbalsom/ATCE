// SPDX-License-Identifier: MIT
// Copyright (C) 2026-2027 Daniel Balsom
#pragma once

#include "DebuggerWindow.h"
#include "../core/Machine.h"

class CycleLogWindow : public DebuggerWindow {
public:
    explicit CycleLogWindow(Machine* machine) : _machine(machine) {
        if (_machine) {
            _capacityUI = static_cast<int>(_machine->getCycleLogCapacity());
        }
    }
    ~CycleLogWindow() override = default;

    void show(bool *open) override;

    [[nodiscard]] const char* name() const override { return "Cycle Log"; }

private:
    Machine* _machine{nullptr};
    bool _autoScroll{true};
    int _capacityUI{10000};
};
