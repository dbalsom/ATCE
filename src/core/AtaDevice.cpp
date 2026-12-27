// SPDX-License-Identifier: MIT
// Copyright (C) 2026-2027 Daniel Balsom
#include "AtaDevice.h"

#include <algorithm>
#include <string_view>

void AtaDevice::reset() {
    task_ = {};
    task_[1] = 1; // ATA diagnostic signature
    task_[2] = 1;
    task_[3] = 1;
    task_[6] = 0xa0;
    task_[7] = isPresent() ? kBusy : 0;
    geometry_ = disk_ ? disk_->geometry() : DiskGeometry{};
    reset_clocks_ = isPresent() ? reset_delay_ : 0;
    transfer_ = Transfer::Idle;
    command_pending_ = false;
    service_clocks_ = 0;
    command_ = 0;
    features_ = 0;
    multiple_ = 0;
    irq_pending_ = false;
    remaining_ = 0;
    offset_ = 0;
}

uint8_t AtaDevice::readRegister(const unsigned reg) const {
    if (!isPresent()) {
        return 0;
    }
    return task_[reg & 7];
}

void AtaDevice::writeRegister(const unsigned reg, const uint8_t value) {
    if (reg == 6) {
        task_[6] = value | 0xa0;
        return;
    }
    if (!isPresent() || isBusy()) {
        return;
    }
    if (reg == 1) {
        features_ = value;
    } else if (reg == 7) {
        command_ = value;
        command_pending_ = true;
        service_clocks_ = 0;
        transfer_ = Transfer::Idle;
        remaining_ = 0;
        offset_ = 0;
        irq_pending_ = false;
        task_[1] = 0;
        task_[7] = kBusy;
    } else if (!(task_[7] & kDrq)) {
        task_[reg & 7] = value;
    }
}

void AtaDevice::fail(const uint8_t error) {
    task_[1] = error;
    task_[7] = kReady | kError;
    transfer_ = Transfer::Idle;
    command_pending_ = false;
    service_clocks_ = 0;
}

bool AtaDevice::sectorInRange() const {
    if (lba_ >= disk_->sectorCount()) {
        return false;
    }
    const auto capacity = static_cast<uint32_t>(geometry_.cylinders) * geometry_.heads * geometry_.sectors;
    return lba_mode_ || lba_ < capacity;
}

bool AtaDevice::address() {
    lba_mode_ = (task_[6] & 0x40) != 0;
    if (lba_mode_) {
        lba_ = task_[3] | (static_cast<uint32_t>(task_[4]) << 8) | (static_cast<uint32_t>(task_[5]) << 16) |
            (static_cast<uint32_t>(task_[6] & 15) << 24);
    } else {
        const auto c = static_cast<uint16_t>(task_[4] | (static_cast<uint16_t>(task_[5]) << 8));
        const auto h = task_[6] & 15;
        const auto s = task_[3];
        if (c >= geometry_.cylinders || h >= geometry_.heads || !s || s > geometry_.sectors) {
            fail(kIdNotFound);
            return false;
        }
        lba_ = (static_cast<uint32_t>(c) * geometry_.heads + h) * geometry_.sectors + s - 1;
    }
    if (!sectorInRange()) {
        fail(kIdNotFound);
        return false;
    }
    return true;
}

void AtaDevice::advance() {
    --remaining_;
    task_[2] = static_cast<uint8_t>(remaining_);
    ++lba_;
    if (lba_mode_) {
        task_[3] = static_cast<uint8_t>(lba_);
        task_[4] = static_cast<uint8_t>(lba_ >> 8);
        task_[5] = static_cast<uint8_t>(lba_ >> 16);
        task_[6] = (task_[6] & 0xf0) | static_cast<uint8_t>((lba_ >> 24) & 15);
    } else {
        const auto track = lba_ / geometry_.sectors;
        const auto cylinder = track / geometry_.heads;
        task_[3] = static_cast<uint8_t>(lba_ % geometry_.sectors + 1);
        task_[4] = static_cast<uint8_t>(cylinder);
        task_[5] = static_cast<uint8_t>(cylinder >> 8);
        task_[6] = (task_[6] & 0xf0) | static_cast<uint8_t>(track % geometry_.heads);
    }
}

void AtaDevice::identify() {
    buffer_.fill(0);
    const auto word = [&](const unsigned index, const uint16_t value) {
        buffer_[index * 2] = static_cast<uint8_t>(value);
        buffer_[index * 2 + 1] = static_cast<uint8_t>(value >> 8);
    };
    const auto text = [&](const unsigned index, const unsigned length, const std::string_view value) {
        for (unsigned i = 0; i < length; ++i) {
            buffer_[index * 2 + (i ^ 1)] = i < value.size() ? static_cast<uint8_t>(value[i]) : ' ';
        }
    };
    const auto physical = disk_->geometry();
    word(0, 0x0040);
    word(1, physical.cylinders);
    word(3, physical.heads);
    word(6, physical.sectors);
    word(4, static_cast<uint16_t>(physical.sectors * 512));
    word(5, 512);
    text(10, 20, "ATCE0000000000000001");
    text(23, 8, "1.0");
    text(27, 40, "ATCE ATA Hard Disk");
    word(47, 0x8001); // one sector per multiple-mode block
    word(49, 0x0200); // LBA, no DMA
    word(53, 1);
    word(54, geometry_.cylinders);
    word(55, geometry_.heads);
    word(56, geometry_.sectors);
    const auto capacity = static_cast<uint32_t>(geometry_.cylinders) * geometry_.heads * geometry_.sectors;
    word(57, static_cast<uint16_t>(capacity));
    word(58, static_cast<uint16_t>(capacity >> 16));
    word(59, static_cast<uint16_t>(0x100 | multiple_));
    word(60, static_cast<uint16_t>(disk_->sectorCount()));
    word(61, static_cast<uint16_t>(disk_->sectorCount() >> 16));
    transfer_ = Transfer::Identify;
    offset_ = 0;
    task_[7] = kReady | kDrq;
}

void AtaDevice::execute() {
    // Sector writes are synchronous, so cache control and flush can complete immediately.
    if (command_ == 0xe7 || (command_ == 0xef && (features_ == 0x02 || features_ == 0x82))) {
        task_[7] = kReady;
        return;
    }
    if (command_ == 0xec) {
        identify();
        return;
    }
    if (command_ == 0xc6) {
        if (task_[2] > 1) {
            fail(kAborted);
            return;
        }
        multiple_ = task_[2];
        task_[7] = kReady;
        return;
    }
    if (command_ == 0x91) {
        if (!task_[2]) {
            fail(kAborted);
            return;
        }
        const uint8_t heads = (task_[6] & 15) + 1;
        const auto cylinders = disk_->sectorCount() / (static_cast<uint32_t>(heads) * task_[2]);
        if (!cylinders) {
            fail(kAborted);
            return;
        }
        geometry_ = {static_cast<uint16_t>(std::min(cylinders, static_cast<uint32_t>(65535))), heads, task_[2]};
        task_[7] = kReady;
        return;
    }
    if ((command_ & 0xf0) == 0x10) {
        task_[4] = 0;
        task_[5] = 0;
        task_[7] = kReady;
        return;
    }
    if ((command_ & 0xf0) == 0x70) {
        if (address()) {
            task_[7] = kReady;
        }
        return;
    }
    switch (command_) {
        case 0x20:
        case 0x21:
            transfer_ = Transfer::Read;
            break;
        case 0x30:
        case 0x31:
            transfer_ = Transfer::Write;
            break;
        case 0x40:
        case 0x41:
            transfer_ = Transfer::Verify;
            break;
        case 0x90:
            // Execute Drive Diagnostic reports success in the error register, with no data phase.
            // TODO: Actually do something (what?)
            task_[1] = 0x01;
            task_[7] = kReady;
            return;
        case 0xc4:
        case 0xc5:
            if (!multiple_) {
                fail(kAborted);
                return;
            }
            transfer_ = command_ == 0xc4 ? Transfer::Read : Transfer::Write;
            break;
        default:
            fail(kAborted);
            return;
    }
    if (!address()) {
        return;
    }
    remaining_ = task_[2] ? task_[2] : 256;
    if (transfer_ == Transfer::Write) {
        if (isReadOnly()) {
            fail(kAborted);
            return;
        }
        offset_ = 0;
        task_[7] = kReady | kDrq;
    } else {
        service();
    }
}

void AtaDevice::service() {
    if (!sectorInRange()) {
        fail(kIdNotFound);
        return;
    }
    const auto result =
        transfer_ == Transfer::Write ? disk_->writeSector(lba_, buffer_) : disk_->readSector(lba_, buffer_);

    switch (result) {
        case DiskError::None:
            break;
        case DiskError::Address:
            fail(kIdNotFound);
            return;
        case DiskError::ReadOnly:
            fail(kAborted);
            return;
        case DiskError::Io:
            fail(kUncorrectable);
            return;
    }

    offset_ = 0;
    if (transfer_ == Transfer::Read) {
        task_[7] = kReady | kDrq;
        return;
    }
    advance();

    if (!remaining_) {
        transfer_ = Transfer::Idle;
        task_[7] = kReady;
        return;
    }

    if (transfer_ == Transfer::Verify) {
        service_clocks_ = 1; // VERIFY continues on the next clock without a PIO data phase.
    } else if (!sectorInRange()) {
        fail(kIdNotFound);
    } else {
        task_[7] = kReady | kDrq;
    }
}

uint16_t AtaDevice::readData() {
    if (!(task_[7] & kDrq) || (transfer_ != Transfer::Read && transfer_ != Transfer::Identify)) {
        return 0;
    }

    const uint16_t value = buffer_[offset_] | (static_cast<uint16_t>(buffer_[offset_ + 1]) << 8);
    offset_ += 2;
    if (offset_ == buffer_.size()) {
        if (transfer_ == Transfer::Identify) {
            transfer_ = Transfer::Idle;
            task_[7] = kReady;
        } else {
            advance();
            if (remaining_) {
                scheduleSector();
            } else {
                transfer_ = Transfer::Idle;
                task_[7] = kReady;
            }
        }
    }
    return value;
}

void AtaDevice::writeData(const uint16_t word) {
    if (!(task_[7] & kDrq) || transfer_ != Transfer::Write) {
        return;
    }
    buffer_[offset_++] = static_cast<uint8_t>(word);
    buffer_[offset_++] = static_cast<uint8_t>(word >> 8);
    if (offset_ == buffer_.size()) {
        // The final write also needs time to complete before it raises IRQ14.
        scheduleSector();
    }
}

void AtaDevice::scheduleSector() {
    // Approximate a rotating disk with a 1 ms gap before the next service tick.
    // Back-to-back (instant) IRQ14s can reenter the guest ISR which is bad.
    // The ISR may not have advanced its buffer pointer yet.
    task_[7] = kBusy;
    service_clocks_ = sector_delay_ + 1;
}

void AtaDevice::tick() {
    if (reset_clocks_) {
        --reset_clocks_;
        if (reset_clocks_ == 0) {
            task_[7] = kReady;
        }
        return;
    }

    if (command_pending_) {
        command_pending_ = false;
        execute();
        // The first write DRQ is polled.
        irq_pending_ = transfer_ != Transfer::Write && service_clocks_ == 0;
    } else if (service_clocks_ && --service_clocks_ == 0) {
        service();
        irq_pending_ = service_clocks_ == 0;
    }
}
