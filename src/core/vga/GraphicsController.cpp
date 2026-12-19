// SPDX-License-Identifier: MIT
// Copyright (C) 2022-2027 Daniel Balsom
#include "GraphicsController.h"
#include <bit>
#include <cstring>

namespace vga
{
namespace
{
// Spread one plane byte into the low bit of each of eight pixel indices.
// Build in display byte order, independent of host endianness.
constexpr auto planePixels = []
{
    std::array<uint64_t, 256> table{};
    for (unsigned byte = 0; byte < table.size(); ++byte) {
        std::array<uint8_t, 8> pixels{};
        for (unsigned i = 0; i < pixels.size(); ++i) {
            pixels[i] = (byte >> (7 - i)) & 1;
        }
        table[byte] = std::bit_cast<uint64_t>(pixels);
    }
    return table;
}();

constexpr uint8_t expandPlane(uint8_t value, unsigned plane) { return (value & (1u << plane)) ? 0xff : 0; }
} // namespace

void GraphicsController::reset() {
    index_ = 0;
    regs_ = {};
    regs_[7] = 0x0f;
    regs_[8] = 0xff;
    latches_ = {};
}

void GraphicsController::writeData(uint8_t value) {
    static constexpr uint8_t kMask[] = {15, 15, 15, 31, 3, 0x7f, 15, 15, 0xff};
    if (index_ >= regs_.size()) {
        return;
    }

    if (ega_ && index_ == 5) {
        value &= 0x3f;
    }
    regs_[index_] = value & kMask[index_];
}

std::optional<GraphicsController::Access> GraphicsController::decode(const Sequencer& seq, uint8_t misc,
                                                                     uint32_t address) const {
    const auto& gc = regs_;
    const unsigned map = (gc[6] >> 2) & 3;
    static constexpr unsigned kBase[] = {0xa0000, 0xa0000, 0xb0000, 0xb8000};
    static constexpr unsigned kSize[] = {0x20000, 0x10000, 0x8000, 0x8000};
    const unsigned offset = address - kBase[map];

    if (!(misc & 2) || offset >= kSize[map]) {
        return std::nullopt;
    }

    Access access{static_cast<uint16_t>(offset), gc[4], seq.planeMask()};

    if (seq.chainFour()) {
        // Chain four steers the low two address bits to the plane enables.
        access.read_plane = offset & 3;
        access.write_planes &= 1 << access.read_plane;
        access.offset &= ~3;
    }
    else {
        const unsigned parity = offset & 1;
        if (gc[5] & 0x10) {
            access.read_plane = static_cast<uint8_t>((access.read_plane & 2) | parity);
        }
        if (seq.oddEvenWrites()) {
            access.write_planes &= 0x05 << parity;
        }
        if (gc[6] & 2) {
            // Chain odd/even replaces A0 with the high address bit or the page select.
            const unsigned page = map == 0 ? (offset >> 16) : map == 1 ? ((misc >> 5) & 1) : 0;
            access.offset = static_cast<uint16_t>((offset & ~1u) | page);
        }
    }

    if (!seq.extendedMemory()) {
        access.offset &= 0x3fff;
    }

    return access;
}

uint8_t GraphicsController::readResult(const Planes& planes, uint8_t plane) const {
    const auto& gc = regs_;

    if (!(gc[5] & 8)) {
        return planes[plane];
    }

    // Read mode 1 compares eight pixels in parallel. A zero don't-care bit skips the plane.
    uint8_t matches = 0xff;

    for (unsigned p = 0; p < 4; ++p) {
        if (gc[7] & (1 << p)) {
            matches &= static_cast<uint8_t>(~(planes[p] ^ expandPlane(gc[2], p)));
        }
    }

    return matches;
}

uint8_t GraphicsController::readMem(const Sequencer& seq, uint8_t misc, uint32_t address) {
    const auto access = decode(seq, misc, address);
    if (!access) {
        return 0xff;
    }

    latches_ = seq.fetch(access->offset);
    return readResult(latches_, access->read_plane);
}

uint8_t GraphicsController::peekMem(const Sequencer& seq, uint8_t misc, uint32_t address) const {
    const auto access = decode(seq, misc, address);
    return access ? readResult(seq.fetch(access->offset), access->read_plane) : 0xff;
}

uint8_t GraphicsController::applyLogic(uint8_t data, uint8_t latch) const {
    const uint8_t mask = regs_[8];
    switch ((regs_[3] >> 3) & 3) {
        case 1:
            return (data | ~mask) & latch;
        case 2:
            return (data & mask) | latch;
        case 3:
            return (data & mask) ^ latch;
        default:
            return (data & mask) | (latch & ~mask);
    }
}

void GraphicsController::writeMem(Sequencer& seq, uint8_t misc, uint32_t address, uint8_t value) {
    const auto access = decode(seq, misc, address);
    if (!access) {
        return;
    }

    Planes pipeline;
    switch (regs_[5] & 3) {
        case 0:
            {
                const auto rotated = std::rotr(value, regs_[3] & 7);
                for (unsigned p = 0; p < 4; ++p) {
                    const uint8_t data = (regs_[1] & (1 << p)) ? expandPlane(regs_[0], p) : rotated;
                    pipeline[p] = applyLogic(data, latches_[p]);
                }
                break;
            }
        case 1:
            pipeline = latches_;
            break;
        case 2:
            for (unsigned p = 0; p < 4; ++p) {
                pipeline[p] = applyLogic(expandPlane(value, p), latches_[p]);
            }
            break;
        case 3:
            {
                if (ega_) {
                    return;
                }
                // VGA uses the rotated byte as a mask and bypasses the logical operation.
                const uint8_t mask = std::rotr(value, regs_[3] & 7) & regs_[8];
                for (unsigned p = 0; p < 4; ++p) {
                    pipeline[p] = (expandPlane(regs_[0], p) & mask) | (latches_[p] & ~mask);
                }
                break;
            }
    }

    for (unsigned p = 0; p < 4; ++p) {
        if (access->write_planes & (1 << p)) {
            seq.plane(p, access->offset) = pipeline[p];
        }
    }
}

void GraphicsController::serialize(const Sequencer& seq, uint16_t address, uint8_t* pixels) const {
    const auto planes = seq.fetch(seq.chainFour() ? address & ~3 : address);
    switch ((regs_[5] >> 5) & 3) {
        case 2: // 256-color shift
            for (unsigned p = 0; p < 4; ++p) {
                pixels[p * 2] = planes[p] >> 4;
                pixels[p * 2 + 1] = planes[p] & 15;
            }
            break;
        case 1: // Interleaved shift
            for (unsigned i = 0; i < 8; ++i) {
                const unsigned bits = 6 - (i & 3) * 2;
                const unsigned p = i >> 2;
                pixels[i] = ((planes[p] >> bits) & 3) | (((planes[p + 2] >> bits) & 3) << 2);
            }
            break;
        default:
            const uint64_t indices = planePixels[planes[0]] | (planePixels[planes[1]] << 1) |
                (planePixels[planes[2]] << 2) | (planePixels[planes[3]] << 3);
            std::memcpy(pixels, &indices, sizeof(indices));
            break;
    }
}
} // namespace vga
