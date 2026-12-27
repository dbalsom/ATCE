// SPDX-License-Identifier: MIT
// Copyright (C) 2022-2027 Daniel Balsom
#include "Vga.h"
#include <algorithm>
#include "VgaRom.inc"

// video.rom will correct reversed IBM EGA dumps and skip leading padding
// in IBM VGA dumps. Explicit [[rom]] mappings will preserve the original bytes.
std::span<const uint8_t> Vga::optionRom(std::span<uint8_t> image) const {
    if (image.empty()) {
        if (isEga()) {
            return {};
        }
        return VgaRom;
    }

    if (isEga()) {
        if (image.size() == 0x4000 && image[0x3fff] == 0x55 && image[0x3ffe] == 0xaa && image[0x3ffd] == 0x20 &&
            !(image[0] == 0x55 && image[1] == 0xaa)) {
            std::ranges::reverse(image);
        }
    }
    else if (image.size() == 0x8000 && image[0x2000] == 0x55 && image[0x2001] == 0xaa && image[0x2002] == 0x30 &&
             std::ranges::all_of(image.first(0x2000), [](uint8_t b) { return b == 0; })) {
        return image.subspan(0x2000);
    }

    return image;
}

Vga::Vga(VideoConfig config) :
    config_(config), crtc_(config.adapter), attribute_(config), graphics_(config.adapter), sequencer_(config.adapter) {
    beginFrame();
}

void Vga::reset() {
    misc_ = 1;
    feature_ = 0;
    crtc_.reset();
    attribute_.reset();
    graphics_.reset();
    sequencer_.reset();
    vma_ = 0;
    beam_ = {};
    current_char_ = next_char_ = {};
    irq_ = false;
    frames_ = 0;
    front_ = {};
    beginFrame();
}

Vga::Registers Vga::registers() const {
    return {sequencer_.registers(),
            graphics_.registers(),
            crtc_.registers(),
            attribute_.registers(),
            graphics_.latches(),
            misc_,
            feature_,
            sequencer_.index(),
            graphics_.index(),
            crtc_.index(),
            attribute_.index(),
            attribute_.dataPhase(),
            attribute_.pelMask()};
}

uint8_t Vga::readIO(uint16_t port) {
    switch (port - crtcPortBase()) {
        case 0x04:
            return isEga() ? 0xff : crtc_.index();
        case 0x05:
            return crtc_.readData();
        case 0x0a:
            {
                attribute_.resetFlipFlop();
                const bool active = crtc_.status().den;
                return static_cast<uint8_t>((active ? 0 : 1) | (crtc_.status().vblank ? 8 : 0) |
                                            attribute_.diagnosticBits(active));
            }
    }

    // Input Status 0 is the only readable port in the EGA's 3Cx block.
    if (isEga() && port != 0x3c2) {
        return 0xff;
    }

    switch (port) {
        case 0x3c0:
            return attribute_.index();
        case 0x3c1:
            return attribute_.readData();
        case 0x3c2:
            return static_cast<uint8_t>(0x0f | (attribute_.monitorSense(misc_) ? 0x10 : 0) | ((feature_ & 3) << 5) |
                                        (crtc_.status().vblank ? 0 : 0x80));
        case 0x3c4:
            return sequencer_.index();
        case 0x3c5:
            return sequencer_.readData();
        case 0x3c6:
        case 0x3c7:
        case 0x3c8:
        case 0x3c9:
            return attribute_.readDac(port);
        case 0x3ba:
        case 0x3da:
            // The Bochs BIOS reads 3DAh even when leaving monochrome mode 07h.
            // Resetting the attribute flip-flop on an inactive port is speculative.
            attribute_.resetFlipFlop();
            return 0xff;
        case 0x3ca:
            return feature_;
        case 0x3cc:
            return misc_;
        case 0x3ce:
            return graphics_.index();
        case 0x3cf:
            return graphics_.readData();
        default:
            return 0xff;
    }
}

void Vga::writeIO(uint16_t port, uint8_t value) {
    switch (port) {
        // The BIOS programs the new CRTC bank before changing Misc Output.
        case 0x3b4:
        case 0x3d4:
            crtc_.select(value);
            break;
        case 0x3b5:
        case 0x3d5:
            crtc_.writeData(value);
            if (crtc_.index() == 0x11 && !(value & 0x10)) {
                irq_ = false;
            }
            break;
        case 0x3ba:
        case 0x3da:
            if (port == crtcPortBase() + 0x0a) {
                feature_ = value & (isEga() ? 3 : 0x0b);
            }
            break;
        case 0x3c0:
        case 0x3c1:
            attribute_.write(value);
            break;
        case 0x3c2:
            misc_ = value;
            sequencer_.selectClock(misc_ & 4);
            attribute_.updateEgaColors(misc_);
            break;
        case 0x3c4:
            sequencer_.select(value);
            break;
        case 0x3c5:
            sequencer_.writeData(value);
            break;
        case 0x3c6:
        case 0x3c7:
        case 0x3c8:
        case 0x3c9:
            if (!isEga()) {
                attribute_.writeDac(port, value);
            }
            break;
        case 0x3ce:
            graphics_.select(value);
            break;
        case 0x3cf:
            graphics_.writeData(value);
            break;
    }
}
