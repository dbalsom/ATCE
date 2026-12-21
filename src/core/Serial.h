// SPDX-License-Identifier: MIT
// Copyright (C) 2022-2027 Daniel Balsom
#pragma once

#include "Uart16550A.h"
#include <array>

namespace xtce {

class SerialController {
public:
    static constexpr uint16_t Com1 = 0x3f8, Com2 = 0x2f8;

    void reset();
    uint8_t read(uint16_t address);
    void write(uint16_t address, uint8_t data);
    Uart16550A& port(unsigned index) { return ports_.at(index); }

    // One UART crystal period. Only timed events require a PIC update.
    bool tick() {
        const bool first = ports_[0].tick();
        const bool second = ports_[1].tick();
        return first || second;
    }

private:
    std::array<Uart16550A, 2> ports_;
};

} // namespace xtce
