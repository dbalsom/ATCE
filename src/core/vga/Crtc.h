// SPDX-License-Identifier: MIT
// Copyright (C) 2022-2027 Daniel Balsom
#pragma once

#include <array>
#include <cstdint>
#include "VideoConfig.h"

namespace vga
{
class Crtc
{
public:
    using Registers = std::array<uint8_t, 0x19>;

    struct Beam
    {
        unsigned x, y;
    };

    struct Aperture
    {
        unsigned left, right, top, bottom;
    };

    struct Status
    {
        bool begin_hsync, begin_vsync; // Monitor events, one character clock wide
        bool hsync, vsync; // Programmed retrace pulses
        bool hblank, vblank;
        bool hborder, vborder;
        bool den, row_den, den_skew;
        bool cursor, cref;
        Aperture aperture;
    };

    explicit Crtc(VideoAdapter adapter) : ega_(adapter == VideoAdapter::EGA) { reset(); }
    void reset();
    void select(uint8_t index) { index_ = index & 0x1f; }
    void writeData(uint8_t value);
    [[nodiscard]] uint8_t index() const { return index_; }
    [[nodiscard]] uint8_t readData() const;
    [[nodiscard]] const Registers& registers() const { return regs_; }

    // One character clock. The address on the MA pins feeds the next fetch.
    uint16_t tick(unsigned clock_divisor, Beam beam, bool reset_pan = false);
    [[nodiscard]] const Status& status() const { return status_; }
    [[nodiscard]] bool inSkew() const { return skew_front_ || skew_back_; }
    [[nodiscard]] bool inBlanking() const { return status_.hblank || status_.vblank; }
    [[nodiscard]] bool interruptEnabled() const { return !(regs_[0x11] & 0x20); }
    [[nodiscard]] unsigned scanline() const { return slc_; }
    [[nodiscard]] unsigned column() const { return hcc_; }
    [[nodiscard]] unsigned rowScan() const { return vlc_; }
    [[nodiscard]] bool belowSplit() const { return split_; }
    [[nodiscard]] bool underline() const { return vlc_ == (regs_[0x14] & 31); }
    [[nodiscard]] uint16_t memoryAddress() const { return vma_; }
    [[nodiscard]] bool wordMode() const { return !(regs_[0x17] & 0x40); }
    [[nodiscard]] bool displayRunning() const { return regs_[0x17] & 0x80; }
    [[nodiscard]] unsigned columns() const { return regs_[1] + 1u; }
    [[nodiscard]] unsigned lines() const { return vertical_display_end_ + 1u; }

private:
    void updateVerticalRegisters();
    void updateCursorData();
    void doHsync();
    void endScanline(Beam beam);
    [[nodiscard]] uint16_t outputAddress(bool reset_pan) const;
    void startVisibleRow();
    void tickSkew();

    bool ega_;
    Registers regs_{};
    uint8_t index_ = 0;
    uint16_t vertical_total_ = 0, vertical_display_end_ = 0, vertical_retrace_start_ = 0, line_compare_ = 0;
    std::array<bool, 32> cursor_data_{};

    Status status_{};
    uint8_t hcc_ = 0; // Horizontal character counter
    uint8_t vlc_ = 0; // Scan within a character row
    uint8_t vcc_ = 0; // Vertical character counter
    uint16_t slc_ = 0; // Scanline counter
    uint16_t vma_ = 0, vma_sl_ = 0, start_latch_ = 0;
    uint8_t hsc_ = 0, hrdc_ = 0, dsc_ = 0;
    bool monitor_hsync_ = false, in_hrd_ = false, last_vblank_line_ = false;
    bool skew_front_ = false, skew_back_ = false, split_ = false;
    bool blink_state_ = false;
    uint64_t frame_ = 0;
};
} // namespace vga
