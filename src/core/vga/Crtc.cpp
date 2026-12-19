// SPDX-License-Identifier: MIT
// Copyright (C) 2022-2027 Daniel Balsom
#include "Crtc.h"

namespace vga
{
namespace
{
constexpr unsigned kAcLatency = 1;
}

void Crtc::reset() {
    index_ = 0;
    status_ = {};
    hcc_ = vlc_ = vcc_ = 0;
    slc_ = vma_ = vma_sl_ = start_latch_ = 0;
    hsc_ = hrdc_ = dsc_ = 0;
    monitor_hsync_ = in_hrd_ = last_vblank_line_ = false;
    skew_front_ = skew_back_ = split_ = false;
    blink_state_ = false;
    frame_ = 0;

    // Firmware polls the running raster before programming its first mode.
    if (ega_) {
        regs_ = {0x70, 0x4f, 0x5c, 0x2f, 0x5f, 0x07, 0x04, 0x11, 0,    7,    6,    7,   0,
                 0,    0,    0,    0xe1, 0x24, 0xc7, 0x28, 8,    0xe0, 0xf0, 0xa3, 0xff};
    }
    else {
        regs_ = {0x5f, 0x4f, 0x50, 0x82, 0x54, 0x80, 0x0b, 0x3e, 0,    0x40, 0,    0,   0,
                 0,    0,    0,    0xea, 0x2c, 0xdf, 0x28, 0,    0xe7, 0x04, 0xe3, 0xff};
    }
    updateVerticalRegisters();
    updateCursorData();
}

uint8_t Crtc::readData() const {
    if (index_ >= regs_.size()) {
        return 0xff;
    }

    if (!ega_) {
        return regs_[index_];
    }

    // Only the cursor shape and position read back on IBM EGA.
    switch (index_) {
        case 0x0a:
        case 0x0b:
        case 0x0e:
        case 0x0f:
            return regs_[index_];
        default:
            return 0;
    }
}

void Crtc::writeData(uint8_t value) {
    if (index_ >= regs_.size()) {
        return;
    }

    if (!ega_ && (regs_[0x11] & 0x80) && index_ < 8) {
        if (index_ != 7) {
            return;
        }
        // Line compare bit 8 is writable even with timing protection on.
        value = (regs_[7] & ~0x10) | (value & 0x10);
    }

    regs_[index_] = value;
    switch (index_) {
        case 0x06: // Vertical total
        case 0x07: // Overflow
        case 0x09: // Maximum scan line
        case 0x10: // Vertical retrace start
        case 0x12: // Vertical display end
        case 0x18: // Line compare
            updateVerticalRegisters();
            break;
        case 0x0a:
        case 0x0b:
            updateCursorData();
            break;
    }
}

void Crtc::updateVerticalRegisters() {
    const unsigned overflow = regs_[7];
    vertical_total_ = regs_[6] | ((overflow & 1) << 8);
    vertical_display_end_ = regs_[0x12] | ((overflow & 2) << 7);
    vertical_retrace_start_ = regs_[0x10] | ((overflow & 4) << 6);
    line_compare_ = regs_[0x18] | ((overflow & 0x10) << 4);
    if (!ega_) {
        vertical_total_ |= (overflow & 0x20) << 4;
        vertical_display_end_ |= (overflow & 0x40) << 3;
        vertical_retrace_start_ |= (overflow & 0x80) << 2;
        line_compare_ |= (regs_[9] & 0x40) << 3;
    }
}

void Crtc::updateCursorData() {
    cursor_data_.fill(false);
    const unsigned start = regs_[0x0a] & 31;
    const unsigned end = regs_[0x0b] & 31;
    if ((!ega_ && (regs_[0x0a] & 0x20)) || start > (regs_[9] & 31)) {
        return;
    }

    if (!ega_) {
        for (unsigned i = start; i <= end; ++i) {
            cursor_data_[i] = true;
        }
    }
    else if (start == end) {
        cursor_data_[start] = true;
    }
    else if (start <= end) {
        for (unsigned i = start; i < end; ++i) {
            cursor_data_[i] = true;
        }
    }
    else {
        for (unsigned i = 0; i < cursor_data_.size(); ++i) {
            cursor_data_[i] = i + 1 < end || i >= start;
        }
    }
}

uint16_t Crtc::tick(unsigned clock_divisor, Beam beam, bool reset_pan) {
    status_.begin_hsync = false;
    status_.begin_vsync = false;
    ++vma_;
    ++hcc_;

    if (status_.hblank) {
        const unsigned end = (regs_[3] & 31) | (ega_ ? 0 : ((regs_[5] & 0x80) >> 2));
        if ((hcc_ & (ega_ ? 31 : 63)) == end) {
            status_.hblank = false;
            status_.hborder = true;
        }
    }

    // The monitor can finish retrace before the programmed pulse ends.
    if (monitor_hsync_ && ++hsc_ == (clock_divisor == 1 ? 6 : 3)) {
        doHsync();
        monitor_hsync_ = false;
    }

    const unsigned delay = (regs_[5] >> 5) & 3;
    if (status_.hsync && ((hcc_ - 1) & 31) == (regs_[5] & 31)) {
        in_hrd_ = true;
        hrdc_ = 0;
    }
    if (in_hrd_) {
        if (hrdc_ == delay) {
            if (monitor_hsync_) {
                monitor_hsync_ = false;
                doHsync();
            }
            status_.hsync = false;
            in_hrd_ = false;
            hrdc_ = hsc_ = 0;
        }
        else {
            ++hrdc_;
        }
    }

    if (hcc_ == static_cast<uint8_t>(regs_[1] + 1)) {
        skew_back_ = true;
        status_.den = false;
        status_.aperture.right = beam.x;
    }
    if (hcc_ == static_cast<uint8_t>(regs_[2] + 1)) {
        status_.hborder = false;
        status_.hblank = true;
        status_.den = false;
    }
    if (hcc_ == static_cast<uint8_t>(regs_[2] + 2)) {
        status_.cref = false;
    }
    if (hcc_ == static_cast<uint8_t>(regs_[4] + delay)) {
        status_.hsync = true;
        monitor_hsync_ = true;
        status_.den = false;
        hsc_ = 0;
    }
    if (hcc_ == static_cast<uint8_t>(regs_[0] + (ega_ ? 2 : 5))) {
        endScanline(beam);
    }

    if (inSkew()) {
        tickSkew();
    }

    const auto cursor = static_cast<uint16_t>((regs_[0x0e] << 8) + regs_[0x0f] + kAcLatency + ((regs_[0x0b] >> 5) & 3));
    status_.cursor = vma_ == cursor && blink_state_ && cursor_data_[vlc_ & 31];
    return outputAddress(reset_pan);
}

void Crtc::doHsync() {
    in_hrd_ = false;
    hrdc_ = 0;

    // The last blank line and the monitor's vertical sync each hold SLC for one line.
    if (status_.vblank && (slc_ & (ega_ ? 31 : 127)) == (regs_[0x16] & (ega_ ? 15 : 127))) {
        last_vblank_line_ = true;
        return;
    }
    if (status_.vsync && (slc_ & (ega_ ? 31 : 15)) == (regs_[0x11] & 15)) {
        status_.begin_vsync = true;
        status_.vsync = false;
        return;
    }
    slc_ = (slc_ + 1) & (ega_ ? 0x1ff : 0x3ff);
    status_.begin_hsync = true;
}

void Crtc::endScanline(Beam beam) {
    status_.aperture.left = beam.x;
    status_.cref = true;
    if (last_vblank_line_) {
        last_vblank_line_ = false;
        status_.vblank = false;
    }

    hcc_ = 0;
    if (ega_ || !(regs_[9] & 0x80) || !(slc_ & 1)) {
        ++vlc_;
    }
    vma_ = vma_sl_;
    if (!status_.vblank && slc_ <= vertical_display_end_) {
        if (ega_) {
            skew_front_ = true;
        }
        else {
            startVisibleRow();
        }
    }

    if (vlc_ > (regs_[9] & (ega_ ? 0x7f : 31))) {
        vlc_ = 0;
        ++vcc_;
        vma_sl_ += regs_[0x13] * 2;
        vma_ = vma_sl_;
    }
    if (slc_ == line_compare_) {
        vma_ = vma_sl_ = 0;
        vlc_ = 0;
        split_ = true;
    }
    if (slc_ == vertical_retrace_start_) {
        status_.vsync = true;
        status_.vblank = true;
        status_.den = false;
        start_latch_ = static_cast<uint16_t>((regs_[0x0c] << 8) | regs_[0x0d]);
    }
    if (slc_ == vertical_display_end_ + 1) {
        status_.vborder = true;
        status_.den = false;
        status_.row_den = false;
        status_.aperture.bottom = beam.y;
        skew_back_ = true;
        status_.den_skew = true;
    }
    if (slc_ == vertical_total_) {
        status_.aperture.top = beam.y;
        slc_ = 0;
        vcc_ = 0;
        vlc_ = regs_[8] & (ega_ ? 0xff : 31);
        if (++frame_ % 8 == 0) {
            blink_state_ = !blink_state_;
        }
        vma_ = vma_sl_ = start_latch_;
        split_ = false;
        status_.vborder = false;
        status_.vblank = false;
        if (ega_) {
            skew_front_ = true;
        }
        else {
            status_.den = true;
            status_.row_den = true;
        }
    }
}

void Crtc::startVisibleRow() {
    skew_front_ = false;
    status_.vborder = false;
    status_.hborder = false;
    status_.den = true;
    status_.row_den = true;
    dsc_ = 0;
}

void Crtc::tickSkew() {
    const unsigned skew = ((regs_[3] >> 5) & 3) + kAcLatency;
    if (skew_front_) {
        if (dsc_ == skew) {
            startVisibleRow();
        }
        else {
            ++dsc_;
        }
    }
    if (skew_back_) {
        if (dsc_ == skew + (ega_ ? 0 : 1)) {
            skew_back_ = false;
            status_.den_skew = false;
            status_.hborder = true;
            dsc_ = 0;
        }
        else {
            status_.den_skew = true;
            ++dsc_;
        }
    }
}

uint16_t Crtc::outputAddress(bool reset_pan) const {
    const unsigned byte_pan = ega_ || (split_ && reset_pan) ? 0 : (regs_[8] >> 5) & 3;
    const unsigned divisor = !ega_ && (regs_[0x14] & 0x20) ? 4 : (regs_[0x17] & 8) ? 2 : 1;
    const auto ma = divisor == 1 ? static_cast<uint16_t>(vma_ + byte_pan)
                                 : static_cast<uint16_t>(vma_sl_ + byte_pan + hcc_ / divisor);
    uint16_t address = ma;
    if (!ega_ && (regs_[0x14] & 0x40)) {
        // Doubleword mode routes MA12 and MA13 to A0 and A1.
        address = static_cast<uint16_t>((ma << 2) | ((ma >> 12) & 3));
    }
    else if (wordMode()) {
        address = static_cast<uint16_t>((ma << 1) | ((ma >> ((regs_[0x17] & 0x20) ? 15 : 13)) & 1));
    }
    if (!(regs_[0x17] & 1)) {
        address = static_cast<uint16_t>((address & ~0x2000) | ((vlc_ & 1) << 13));
    }
    if (!(regs_[0x17] & 2)) {
        address = static_cast<uint16_t>((address & ~0x4000) | ((vlc_ & 2) << 13));
    }
    return address;
}
} // namespace vga
