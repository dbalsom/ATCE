// SPDX-License-Identifier: MIT
// Copyright (C) 2026-2027 Daniel Balsom
#pragma once

#include "DebuggerWindow.h"

class Machine;

class SerialStatusWindow : public DebuggerWindow {
public:
    explicit SerialStatusWindow(Machine* machine) : machine_(machine) {}
    void show(bool* open) override;
    const char* name() const override { return "Serial Ports"; }

private:
    Machine* machine_;
};
