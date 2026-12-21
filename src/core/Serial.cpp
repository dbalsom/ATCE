// SPDX-License-Identifier: MIT
// Copyright (C) 2022-2027 Daniel Balsom
#include "Serial.h"

namespace xtce {

void SerialController::reset() {
    for (auto& uart : ports_) { uart.reset(); }
}

uint8_t SerialController::read(uint16_t address) {
    return ports_[address >= Com1 ? 0 : 1].read(address & 7);
}

void SerialController::write(uint16_t address, uint8_t data) {
    ports_[address >= Com1 ? 0 : 1].write(address & 7, data);
}

} // namespace xtce
