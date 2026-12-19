// SPDX-License-Identifier: MIT
// Copyright (C) 2022-2027 Daniel Balsom
#pragma once

#include <array>
#include <cstdint>
#include <span>
#include <vector>
#include "VideoConfig.h"

namespace vga
{
class Sequencer
{
public:
    static constexpr unsigned kPlaneSize = 65536;
    using Planes = std::array<uint8_t, 4>;
    using Registers = std::array<uint8_t, 5>;

    explicit Sequencer(VideoAdapter adapter);
    void reset();
    void select(uint8_t index) { index_ = index & (ega_ ? 7 : 15); }
    void writeData(uint8_t value);
    [[nodiscard]] uint8_t index() const { return index_; }
    [[nodiscard]] uint8_t readData() const { return index_ < regs_.size() ? regs_[index_] : 0xff; }
    [[nodiscard]] const Registers& registers() const { return regs_; }

    void selectClock(bool alternate);
    void advanceOsc(unsigned edges) {
        ticks_ += edges;
        phase_ += static_cast<uint64_t>(edges) * dot_hz_;
    }

    // Keep fractional dot clocks across oscillator batches and CRTC boundaries.
    bool takeCharacterClock() {
        if (phase_ < character_period_) {
            return false;
        }
        phase_ -= character_period_;
        return true;
    }

    [[nodiscard]] uint64_t ticks() const { return ticks_; }
    [[nodiscard]] unsigned dots() const { return dots_; }
    [[nodiscard]] unsigned clockDivisor() const { return (regs_[1] & 8) ? 2 : 1; }
    [[nodiscard]] unsigned charClock() const { return dots_ * clockDivisor(); }
    [[nodiscard]] bool running() const { return regs_[0] == 3; }
    [[nodiscard]] bool screenOff() const { return regs_[1] & 0x20; }
    [[nodiscard]] uint8_t planeMask() const { return regs_[2]; }
    [[nodiscard]] bool chainFour() const { return regs_[4] & 8; }
    [[nodiscard]] bool oddEvenWrites() const { return !(regs_[4] & 4); }
    [[nodiscard]] bool extendedMemory() const { return regs_[4] & 2; }

    std::span<uint8_t> vram() { return vram_; }
    uint8_t& plane(unsigned p, uint16_t offset) { return vram_[p * kPlaneSize + offset]; }
    [[nodiscard]] Planes fetch(uint16_t offset) const {
        return {vram_[offset], vram_[kPlaneSize + offset], vram_[2 * kPlaneSize + offset],
                vram_[3 * kPlaneSize + offset]};
    }

    struct Character
    {
        uint8_t code, attribute;
    };

    [[nodiscard]] Character fetchCharacter(uint16_t offset) const {
        return {vram_[offset], vram_[kPlaneSize + offset]};
    }

    struct TextCell
    {
        uint8_t code;
        uint8_t attribute;
        uint8_t glyph;
        uint8_t foreground;
    };

    [[nodiscard]] TextCell glyph(Character character, unsigned row) const {
        const auto [code, attr] = character;
        const unsigned font = (attr & 8) ? font_a_ : font_b_;
        const uint8_t glyph = vram_[2 * kPlaneSize + font + code * 32 + (row & 31)];
        return {code, attr, glyph, static_cast<uint8_t>(attr & (font_a_ == font_b_ ? 15 : 7))};
    }

private:
    void updateClock();

    bool ega_;
    Registers regs_{};
    uint8_t index_ = 0;
    std::vector<uint8_t> vram_;
    unsigned font_a_ = 0, font_b_ = 0;
    uint64_t ticks_ = 0, phase_ = 0;
    unsigned dot_hz_ = 0, character_period_ = 0, dots_ = 0;
};
} // namespace vga
