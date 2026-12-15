// SPDX-License-Identifier: MIT
// Copyright (C) 2026-2027 Daniel Balsom
#pragma once

#include "AtaDevice.h"

class IdeController {
public:
    static constexpr uint16_t kDataPort = 0x1f0;
    static constexpr uint16_t kControlPort = 0x3f6;

    explicit IdeController(uint32_t bus_hz) : devices_{AtaDevice(bus_hz), AtaDevice(bus_hz)} {}
    void mount(unsigned device, const std::filesystem::path& path);
    bool isEnabled() const { return devices_[0].isPresent() || devices_[1].isPresent(); }
    void reset();
    bool isBusy() const { return devices_[0].isBusy() || devices_[1].isBusy(); }
    void tick();
    bool interruptPending() const {
        return !(control_ & (kDisableInterrupts | kSoftwareReset)) && devices_[selected_].interruptPending();
    }
    uint8_t readRegister(uint16_t port);
    void writeRegister(uint16_t port, uint8_t value);
    uint16_t readData();
    void writeData(uint16_t word);

private:
    static constexpr uint8_t kDisableInterrupts = 0x02;
    static constexpr uint8_t kSoftwareReset = 0x04;

    std::array<AtaDevice, 2> devices_;
    unsigned selected_ = 0;
    uint8_t control_ = 0;
    uint8_t drive_head_ = 0xa0;
};
