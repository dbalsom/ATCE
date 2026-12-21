// SPDX-License-Identifier: MIT
// Copyright (C) 2022-2027 Daniel Balsom
#pragma once

#include "Uart16550A.h"
#include <array>
#include <optional>

namespace xtce {

struct SerialConfig {
    std::optional<unsigned> mouse_port = 1; // 0 = COM1, 1 = COM2, empty = disconnected
    double mouse_speed = 1.0;
};

class SerialMouse {
public:
    void input(double dx, double dy, bool left, bool right, double speed);
    void update(Uart16550A& port);

private:
    double x_ = 0, y_ = 0;
    uint8_t buttons_ = 0, pressed_ = 0, reported_ = 0;

    bool rts_ = false;
    uint64_t low_since_ = 0;
};

class SerialController {
public:
    static constexpr uint16_t Com1 = 0x3f8, Com2 = 0x2f8;

    explicit SerialController(SerialConfig config = {}) : config_(config) {}

    void reset();
    uint8_t read(uint16_t address);
    void write(uint16_t address, uint8_t data);

    Uart16550A& port(unsigned index) {
        return ports_.at(index);
    }

    bool hasMouse() const {
        return config_.mouse_port.has_value();
    }

    void mouseInput(double dx, double dy, bool left, bool right);

    // One UART crystal period. Only timed events require a PIC update.
    bool tick() {
        const bool first = ports_[0].tick();
        const bool second = ports_[1].tick();

        if (!first && !second) {
            return false;
        }

        updateMouse();
        return true;
    }

private:
    void updateMouse();

    SerialConfig config_;
    std::array<Uart16550A, 2> ports_;
    SerialMouse mouse_;
};

} // namespace xtce
