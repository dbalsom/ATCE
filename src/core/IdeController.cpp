// SPDX-License-Identifier: MIT
// Copyright (C) 2026-2027 Daniel Balsom
#include "IdeController.h"

#include <stdexcept>
#include <string>
#include <utility>

void IdeController::mount(unsigned device, const std::filesystem::path& path) {
    std::string error;
    auto image = VhdImage::open(path, error);
    if (!image) {
        throw std::runtime_error("IDE device " + std::to_string(device) + " (" + path.string() + "): " + error);
    }
    devices_.at(device).mount(std::move(image));
}

void IdeController::reset() {
    selected_ = 0;
    control_ = 0;
    drive_head_ = 0xa0;
    for (auto& device : devices_) {
        device.reset();
    }
}

void IdeController::tick() {
    if (!(control_ & kSoftwareReset)) {
        for (auto& device : devices_) {
            device.tick();
        }
    }
}

uint16_t IdeController::readData() {
    return devices_[selected_].isPresent() ? devices_[selected_].readData() : 0xffff;
}

void IdeController::writeData(uint16_t word) {
    devices_[selected_].writeData(word);
}

uint8_t IdeController::readRegister(uint16_t port) {
    if (!isEnabled()) {
        return 0xff;
    }
    auto& device = devices_[selected_];
    if (port == kControlPort) {
        return device.readRegister(7); // Alternate status
    }
    const unsigned reg = port - kDataPort;
    if (reg == 0) {
        return static_cast<uint8_t>(readData());
    }
    if (reg == 6 && !device.isPresent()) {
        return drive_head_;
    }
    if (reg == 7) {
        device.acknowledgeInterrupt();
    }
    return device.readRegister(reg);
}

void IdeController::writeRegister(uint16_t port, uint8_t value) {
    if (port == kControlPort) {
        if ((value & kSoftwareReset) && !(control_ & kSoftwareReset)) {
            reset();
        }
        control_ = value;
        return;
    }
    if (control_ & kSoftwareReset) {
        return;
    }
    const unsigned reg = port - kDataPort;
    if (reg == 0) {
        writeData(value);
    } else if (reg == 7) {
        devices_[selected_].writeRegister(reg, value);
    } else {
        if (reg == 6) {
            selected_ = (value >> 4) & 1;
            drive_head_ = value | 0xa0;
        }
        for (auto& device : devices_) {
            device.writeRegister(reg, value);
        }
    }
}
