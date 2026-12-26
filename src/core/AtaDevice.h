// SPDX-License-Identifier: MIT
// Copyright (C) 2026-2027 Daniel Balsom
#pragma once

#include "HardDisk.h"

#include <array>
#include <memory>
#include <utility>

class AtaDevice {
public:
    explicit AtaDevice(uint32_t bus_hz)
        : reset_delay_(bus_hz / 5), sector_delay_(bus_hz / 1000) {}

    void mount(std::unique_ptr<HardDisk> disk) {
        disk_ = std::move(disk);
        reset();
    }

    bool isPresent() const { return static_cast<bool>(disk_); }
    bool isReadOnly() const { return disk_ && disk_->isReadOnly(); }
    bool isBusy() const { return (task_[7] & kBusy) != 0; }
    void reset();
    void tick();
    uint8_t readRegister(unsigned reg) const;
    void writeRegister(unsigned reg, uint8_t value);
    uint16_t readData();
    void writeData(uint16_t word);

    bool interruptPending() const { return irq_pending_; }
    void acknowledgeInterrupt() { irq_pending_ = false; }

private:
    enum class Transfer { Idle, Identify, Read, Write, Verify };

    // Status register
    static constexpr uint8_t kError = 0x01;
    static constexpr uint8_t kDrq = 0x08;
    static constexpr uint8_t kReady = 0x50; // DRDY | DSC
    static constexpr uint8_t kBusy = 0x80;

    // Error register
    static constexpr uint8_t kAborted = 0x04;
    static constexpr uint8_t kIdNotFound = 0x10;
    static constexpr uint8_t kUncorrectable = 0x40;

    void execute();
    bool address();
    bool sectorInRange() const;
    void advance();
    void fail(uint8_t error);
    void identify();
    void scheduleSector();
    void service();

    std::unique_ptr<HardDisk> disk_;
    DiskGeometry geometry_{};
    std::array<uint8_t, 8> task_{};
    std::array<uint8_t, 512> buffer_{};
    Transfer transfer_ = Transfer::Idle;
    uint32_t reset_delay_; // 200 ms
    uint32_t reset_clocks_ = 0;
    uint32_t sector_delay_; // 1 ms
    uint32_t service_clocks_ = 0;
    uint32_t lba_ = 0;
    uint16_t remaining_ = 0;
    uint16_t offset_ = 0;
    uint8_t command_ = 0;
    uint8_t features_ = 0;
    uint8_t multiple_ = 0;
    bool irq_pending_ = false;
    bool command_pending_ = false;
    bool lba_mode_ = false;
};
