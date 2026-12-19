// SPDX-License-Identifier: MIT
// Copyright (C) 2022-2027 Daniel Balsom
#include "Sequencer.h"
#include <algorithm>

namespace vga
{
namespace
{
constexpr unsigned kOscHz = 14'318'180;
}

Sequencer::Sequencer(VideoAdapter adapter) : ega_(adapter == VideoAdapter::EGA), vram_(4 * kPlaneSize) { reset(); }

void Sequencer::reset() {
    std::ranges::fill(vram_, 0);
    regs_ = {3, 1, 0x0f, 0, 6};
    index_ = 0;
    font_a_ = font_b_ = 0;
    ticks_ = phase_ = 0;
    selectClock(false);
    updateClock();
}

void Sequencer::selectClock(bool alternate) {
    dot_hz_ = ega_ ? (alternate ? 16257000 : kOscHz) : (alternate ? 28322000 : 25175000);
}

void Sequencer::updateClock() {
    dots_ = (regs_[1] & 1) ? 8 : 9;
    character_period_ = kOscHz * charClock();
}

void Sequencer::writeData(uint8_t value) {
    static constexpr uint8_t kEgaMask[] = {3, 0x0f, 0x0f, 0x0f, 7};
    static constexpr uint8_t kVgaMask[] = {3, 0x3f, 0x0f, 0x3f, 0x0f};

    if (index_ >= regs_.size()) {
        return;
    }

    const uint8_t data = value & (ega_ ? kEgaMask : kVgaMask)[index_];
    regs_[index_] = data;
    switch (index_) {
        case 1:
            updateClock();
            break;
        case 3:
            // Each character map occupies an 8 KiB block of plane 2.
            font_a_ = ((data >> 2) & 3) * 0x4000 + ((data & 0x20) ? 0x2000 : 0);
            font_b_ = (data & 3) * 0x4000 + ((data & 0x10) ? 0x2000 : 0);
            break;
    }
}
} // namespace vga
