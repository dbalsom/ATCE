// SPDX-License-Identifier: MIT
// Copyright (C) 2022-2027 Daniel Balsom
#include "Serial.h"
#include <algorithm>

namespace xtce {

void SerialMouse::input(double dx, double dy, bool left, bool right, double speed) {
    // Keep the remainder in mouse counts. Converting each split packet back
    // to host coordinates would lose counts to rounding at the default speed.
    const double scale = 0.375 * speed;
    x_ += dx * scale;
    y_ += dy * scale;

    const uint8_t buttons = (left ? 0x20 : 0) | (right ? 0x10 : 0);
    pressed_ |= buttons & ~buttons_; // preserve short clicks while a packet is on the wire
    buttons_ = buttons;
}

void SerialMouse::update(Uart16550A& port) {
    constexpr unsigned reset_clocks = Uart16550A::ClockHz / 100;  // 10 ms
    constexpr unsigned byte_clocks = Uart16550A::ClockHz / 1200 * 9; // 1200 baud, 7N1

    if (rts_ != port.rts()) {
        rts_ = port.rts();

        if (!rts_) {
            low_since_ = port.clock();
            port.cancelReceive();
        } else if (port.clock() - low_since_ >= reset_clocks) {
            x_ = y_ = 0;
            pressed_ = 0;
            reported_ = buttons_;

            port.queueReceive('M', 0, byte_clocks);
        }
    }

    if (!rts_ || !port.receiveIdle()) {
        return;
    }

    // Retain sub-count motion and carry large movements across packets.
    const auto count = [](double delta) {
        return static_cast<int>(std::clamp(delta, -128.0, 127.0));
    };

    const int dx = count(x_);
    const int dy = count(y_);
    const uint8_t buttons = buttons_ | pressed_;

    if (!dx && !dy && buttons == reported_) {
        return;
    }

    const uint8_t header = 0x40 | buttons | ((dy & 0xc0) >> 4) | ((dx & 0xc0) >> 6);
    port.queueReceive(header, 0, byte_clocks);
    port.queueReceive(dx & 0x3f, 0, byte_clocks);
    port.queueReceive(dy & 0x3f, 0, byte_clocks);

    x_ -= dx;
    y_ -= dy;
    reported_ = buttons;
    pressed_ = 0;
}

void SerialController::reset() {
    for (auto& uart : ports_) {
        uart.reset();
    }

    mouse_ = {};
}

uint8_t SerialController::read(uint16_t address) {
    return ports_[address >= Com1 ? 0 : 1].read(address & 7);
}

void SerialController::write(uint16_t address, uint8_t data) {
    ports_[address >= Com1 ? 0 : 1].write(address & 7, data);

    if ((address & 7) == 4) {
        updateMouse(); // RTS or loopback changed
    }
}

void SerialController::updateMouse() {
    if (config_.mouse_port) {
        mouse_.update(port(*config_.mouse_port));
    }
}

void SerialController::mouseInput(double dx, double dy, bool left, bool right) {
    if (!hasMouse()) {
        return;
    }

    mouse_.input(dx, dy, left, right, config_.mouse_speed);
    updateMouse();
}

} // namespace xtce
