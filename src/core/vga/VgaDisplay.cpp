// SPDX-License-Identifier: MIT
// Copyright (C) 2022-2027 Daniel Balsom
#include "Vga.h"

#include <utility>

void Vga::beginFrame() {
    back_.width = crtc_.columns() * sequencer_.charClock();
    back_.height = crtc_.lines();
    back_.pixels.assign(back_.width * back_.height, Pixel{});
}

void Vga::clockCharacter() {
    shiftDisplay();
    loadAttributeController();
    updateCharTick();
}

void Vga::shiftDisplay() {
    // The frontend takes the active aperture. Text has an extra character fetch stage.
    const unsigned latency = attribute_.shiftDelay() + (attribute_.graphicsMode() ? 0 : 1);
    const unsigned width = sequencer_.charClock();
    Pixel* out = nullptr;
    const auto& aperture = crtc_.status().aperture;
    const unsigned left = aperture.left + latency * width;
    if (beam_.x >= left && beam_.y >= aperture.top) {
        const unsigned x = beam_.x - left;
        const unsigned y = beam_.y - aperture.top;
        if (x < back_.width && x + width <= back_.width && y < back_.height) {
            out = back_.pixels.data() + y * back_.width + x;
        }
    }
    const bool screen_off =
        sequencer_.screenOff() || !attribute_.enabled() || !sequencer_.running() || !crtc_.displayRunning();
    attribute_.shiftOut(out, sequencer_.dots(), sequencer_.clockDivisor(), crtc_.belowSplit(), screen_off);
}

void Vga::loadAttributeController() {
    const auto& status = crtc_.status();
    if (crtc_.inBlanking()) {
        attribute_.loadBlank();
    }
    else if (!status.den && !crtc_.inSkew()) {
        attribute_.loadBorder();
    }
    else if (attribute_.graphicsMode()) {
        vga::AttributeController::Span pixels{};
        graphics_.serialize(sequencer_, vma_, pixels.data());
        attribute_.loadGraphics(pixels);
    }
    else {
        const auto cell = sequencer_.glyph(current_char_, crtc_.rowScan());
        attribute_.loadText(cell, crtc_.underline(), status.cursor, frames_);
    }
}

void Vga::updateCharTick() {
    beam_.x += sequencer_.charClock();
    vma_ = crtc_.tick(sequencer_.clockDivisor(), beam_, attribute_.panningCompatibility());
    const auto& status = crtc_.status();
    if (status.begin_vsync) {
        beam_ = {};
        std::swap(front_, back_);
        ++frames_;
        beginFrame();
    }

    if (status.begin_hsync) {
        beam_.x = 0;
        ++beam_.y;
    }

    // ISA IRQ2 is connected on the EGA.
    irq_ = isEga() && status.begin_vsync && crtc_.interruptEnabled();
    current_char_ = next_char_;
    next_char_ = status.cref ? sequencer_.fetchCharacter(vma_) : vga::Sequencer::Character{};
}
