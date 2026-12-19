// SPDX-License-Identifier: MIT
// Copyright (C) 2022-2027 Daniel Balsom
#pragma once

#include <array>
#include <cstdint>
#include "Sequencer.h"

namespace vga
{
class AttributeController
{
public:
    using Registers = std::array<uint8_t, 0x15>;

    struct Pixel
    {
        uint8_t r = 0, g = 0, b = 0, a = 255;
        bool operator==(const Pixel&) const = default;
    };

    explicit AttributeController(VideoConfig config) : config_(config) { reset(); }
    void reset();
    void resetFlipFlop() { data_phase_ = false; }
    void write(uint8_t value);
    [[nodiscard]] uint8_t index() const { return index_; }
    [[nodiscard]] uint8_t readData() const;
    [[nodiscard]] bool dataPhase() const { return data_phase_; }
    [[nodiscard]] const Registers& registers() const { return regs_; }
    [[nodiscard]] bool enabled() const { return index_ & 0x20; }
    [[nodiscard]] bool graphicsMode() const { return regs_[0x10] & 1; }

    void updateEgaColors(uint8_t misc);
    uint8_t readDac(uint16_t port);
    void writeDac(uint16_t port, uint8_t value);
    [[nodiscard]] uint8_t pelMask() const { return pel_mask_; }
    [[nodiscard]] bool monitorSense(uint8_t misc) const;
    [[nodiscard]] uint8_t diagnosticBits(bool active) const;
    using Span = std::array<uint8_t, 9>;
    [[nodiscard]] bool packedPixels() const { return regs_[0x10] & 0x40; }
    [[nodiscard]] unsigned shiftDelay() const { return graphicsMode() && packedPixels() ? 3 : 2; }
    [[nodiscard]] bool panningCompatibility() const { return regs_[0x10] & 0x20; }

    [[nodiscard]] unsigned pelPan(bool split, unsigned dots) const {
        const auto& ac = regs_;
        if (split && panningCompatibility()) {
            return 0; // VGA pixel panning compatibility
        }
        const unsigned pan = ac[0x13];
        if (ac[0x10] & 0x40) {
            return pan & 6; // two dots per 256-color pixel
        }
        if (dots == 9) {
            return pan < 8 ? pan + 1 : 0;
        }
        return pan & 7;
    }

    void loadText(Sequencer::TextCell cell, bool underline, bool cursor, uint64_t frame) {
        auto& pixels = shift_[input_];
        const auto mode = regs_[0x10];
        const uint8_t attr = cell.attribute;
        const uint8_t fg = palette_[cell.foreground];
        const uint8_t bg = palette_[(attr >> 4) & ((mode & 8) ? 7 : 15)];
        uint8_t glyph = cell.glyph;
        if (underline && (attr & 0x77) == 1) {
            glyph = 0xff;
        }
        if ((mode & 8) && (attr & 0x80) && (frame & 16)) {
            glyph = 0;
        }

        for (unsigned i = 0; i < 8; ++i) {
            pixels[i] = cursor || (glyph & (0x80 >> i)) ? fg : bg;
        }
        const bool line_graphics = (mode & 4) && cell.code >= 0xc0 && cell.code <= 0xdf;
        pixels[8] = cursor || (line_graphics && (glyph & 1)) ? fg : bg;
    }

    void loadGraphics(const Span& pixels) {
        auto& input = shift_[input_];
        if (packedPixels()) {
            // Each 256-color fetch supplies four pels, two dots per pel.
            for (unsigned i = 0; i < 4; ++i) {
                input[i * 2] = input[i * 2 + 1] = packed_[i];
                packed_[i] = (pixels[i * 2] << 4) | pixels[i * 2 + 1];
            }
        }
        else {
            for (unsigned i = 0; i < 8; ++i) {
                input[i] = palette_[pixels[i]];
            }
        }
        input[8] = 0;
    }

    void loadBlank() {
        shift_[input_].fill(0);
        packed_.fill(0);
    }
    void loadBorder() { shift_[input_].fill(regs_[0x11]); }

    // Shift before loading. Panning draws the right edge from the following character.
    void shiftOut(Pixel* out, unsigned dots, unsigned divisor, bool split, bool screen_off) {
        input_ ^= 1;
        const auto& left = shift_[input_];
        const auto& right = shift_[input_ ^ 1];
        if (!out) {
            video_output_ = 0;
            return;
        }
        const unsigned pan = pelPan(split, dots);
        video_output_ = pan ? right[pan - 1] : left[dots - 1];
        if (screen_off) {
            return;
        }
        for (unsigned i = pan; i < dots + pan; ++i) {
            const uint8_t pel = i < dots ? left[i] : right[i - dots];
            const auto color = colors_[pel & pel_mask_];
            *out++ = color;
            if (divisor == 2) {
                *out++ = color;
            }
        }
    }

private:
    [[nodiscard]] bool isEga() const { return config_.adapter == VideoAdapter::EGA; }
    void updatePalette();

    VideoConfig config_;
    Registers regs_{};
    uint8_t index_ = 0;
    bool data_phase_ = false;
    uint8_t pel_mask_ = 0xff;

    using DacEntry = std::array<uint8_t, 3>;
    std::array<DacEntry, 256> dac_{};
    std::array<Pixel, 256> colors_{};
    std::array<uint8_t, 16> palette_{};
    uint8_t dac_read_ = 0, dac_write_ = 0, dac_component_ = 0;
    bool dac_reading_ = false;
    std::array<Span, 2> shift_{};
    std::array<uint8_t, 4> packed_{};
    unsigned input_ = 0;
    uint8_t video_output_ = 0;
};
} // namespace vga
