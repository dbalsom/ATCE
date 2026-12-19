// SPDX-License-Identifier: MIT
// Copyright (C) 2022-2027 Daniel Balsom
#include "AttributeController.h"
#include <algorithm>

namespace vga
{
namespace
{
constexpr uint8_t expand6(uint8_t component) { return static_cast<uint8_t>((component << 2) | (component >> 4)); }

constexpr uint8_t egaChannel(unsigned color, unsigned bit) {
    return static_cast<uint8_t>(((color >> bit) & 1) * 170 + ((color >> (bit + 3)) & 1) * 85);
}
} // namespace

void AttributeController::reset() {
    regs_ = {};
    regs_[0x12] = 0x0f;
    index_ = 0;
    data_phase_ = false;
    pel_mask_ = 0xff;
    dac_ = {};
    colors_ = {};
    dac_read_ = dac_write_ = dac_component_ = video_output_ = 0;
    dac_reading_ = false;
    shift_ = {};
    packed_ = {};
    input_ = 0;
    updateEgaColors(1);
    updatePalette();
}

uint8_t AttributeController::readData() const {
    const unsigned index = index_ & 0x1f;
    return index < regs_.size() ? regs_[index] : 0xff;
}

void AttributeController::write(uint8_t value) {
    if (!data_phase_) {
        index_ = value & 0x3f;
        data_phase_ = true;
        return;
    }

    data_phase_ = false;
    const unsigned index = index_ & 0x1f;
    if (index >= regs_.size() || (index == 0x14 && isEga())) {
        return;
    }

    switch (index) {
        case 0x10: // Mode control
            regs_[index] = value & (isEga() ? 0x0f : 0xef);
            break;
        case 0x11: // Overscan color
            regs_[index] = value & (isEga() ? 0x3f : 0xff);
            break;
        case 0x13: // Horizontal pel panning
        case 0x14: // Color select
            regs_[index] = value & 0x0f;
            break;
        default: // Palette and color plane enable
            regs_[index] = value & 0x3f;
            break;
    }
    updatePalette();
}

bool AttributeController::monitorSense(uint8_t misc) const {
    if (isEga()) {
        // Clock select 00..11 samples the switch bank from bit 3 down to bit 0.
        const unsigned select = (misc >> 2) & 3;
        return (config_.ega_switches & (8 >> select)) != 0;
    }

    // Color monitor load-sense responses to the IBM VGA BIOS DAC probes.
    static constexpr DacEntry kSense[] = {{0x14, 0x14, 0x14}, {4, 0x12, 4}, {0, 0, 0}, {0x12, 0x12, 0x12}, {4, 4, 4}};
    return std::ranges::find(kSense, dac_[0]) != std::end(kSense);
}

uint8_t AttributeController::diagnosticBits(bool active) const {
    // The diagnostic MUX feeds two attribute output bits back to the host.
    static constexpr unsigned kLow[] = {0, 1, 4, 6};
    static constexpr unsigned kHigh[] = {2, 3, 5, 7};
    const unsigned mux = (regs_[0x12] >> 4) & 3;
    const uint8_t color = active ? video_output_ : 0;

    return static_cast<uint8_t>((((color >> kLow[mux]) & 1) << 4) | (((color >> kHigh[mux]) & 1) << 5));
}

uint8_t AttributeController::readDac(uint16_t port) {
    switch (port) {
        case 0x3c6:
            return pel_mask_;
        case 0x3c7:
            return dac_reading_ ? 3 : 0;
        case 0x3c8:
            return dac_write_;
        case 0x3c9:
            {
                const auto value = dac_[dac_read_][dac_component_++];
                if (dac_component_ == 3) {
                    dac_component_ = 0;
                    ++dac_read_;
                }
                return value;
            }
        default:
            return 0xff;
    }
}

void AttributeController::writeDac(uint16_t port, uint8_t value) {
    switch (port) {
        case 0x3c6:
            pel_mask_ = value;
            break;
        case 0x3c7:
            dac_read_ = value;
            dac_reading_ = true;
            dac_component_ = 0;
            break;
        case 0x3c8:
            dac_write_ = value;
            dac_reading_ = false;
            dac_component_ = 0;
            break;
        case 0x3c9:
            {
                auto& rgb = dac_[dac_write_];
                rgb[dac_component_++] = value & 0x3f;
                if (dac_component_ == 3) {
                    colors_[dac_write_++] = {expand6(rgb[0]), expand6(rgb[1]), expand6(rgb[2])};
                    dac_component_ = 0;
                }
                break;
            }
    }
}

void AttributeController::updateEgaColors(uint8_t misc) {
    if (!isEga()) {
        return;
    }

    for (unsigned i = 0; i < 64; ++i) {
        unsigned rgb = i;
        if (config_.ega_switches == 0b1011) {
            // On the monochrome monitor, secondary blue and green carry video and intensity.
            rgb = ((i & 8) ? 7 : 0) | ((i & 0x10) ? 0x38 : 0);
        }
        else if (!(misc & 0x80)) {
            // The 200-line RGBI interface uses secondary green as intensity.
            rgb = (i & 7) | ((i & 0x10) ? 0x38 : 0);
            if (rgb == 6) {
                rgb = 0x14; // brown
            }
        }
        colors_[i] = {egaChannel(rgb, 2), egaChannel(rgb, 1), egaChannel(rgb, 0)};
    }
}

void AttributeController::updatePalette() {
    const auto& ac = regs_;
    for (unsigned i = 0; i < 16; ++i) {
        unsigned color = ac[i & ac[0x12] & 15];
        if (ac[0x10] & 0x80) {
            color = (color & 15) | ((ac[0x14] & 3) << 4);
        }
        palette_[i] = static_cast<uint8_t>(color | ((ac[0x14] & 12) << 4));
    }
}
} // namespace vga
