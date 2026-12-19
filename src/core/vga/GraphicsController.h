// SPDX-License-Identifier: MIT
// Copyright (C) 2022-2027 Daniel Balsom
#pragma once

#include <optional>
#include "Sequencer.h"

namespace vga
{
class GraphicsController
{
public:
    using Registers = std::array<uint8_t, 9>;
    using Planes = Sequencer::Planes;

    explicit GraphicsController(VideoAdapter adapter) : ega_(adapter == VideoAdapter::EGA) { reset(); }
    void reset();
    void select(uint8_t index) { index_ = index & 0x0f; }
    void writeData(uint8_t value);
    [[nodiscard]] uint8_t index() const { return index_; }
    [[nodiscard]] uint8_t readData() const { return index_ < regs_.size() ? regs_[index_] : 0xff; }
    [[nodiscard]] const Registers& registers() const { return regs_; }
    [[nodiscard]] const Planes& latches() const { return latches_; }

    uint8_t readMem(const Sequencer& seq, uint8_t misc, uint32_t address);
    [[nodiscard]] uint8_t peekMem(const Sequencer& seq, uint8_t misc, uint32_t address) const;
    void writeMem(Sequencer& seq, uint8_t misc, uint32_t address, uint8_t value);
    void serialize(const Sequencer& seq, uint16_t address, uint8_t* pixels) const;

private:
    struct Access
    {
        uint16_t offset;
        uint8_t read_plane;
        uint8_t write_planes;
    };

    [[nodiscard]] std::optional<Access> decode(const Sequencer& seq, uint8_t misc, uint32_t address) const;
    [[nodiscard]] uint8_t applyLogic(uint8_t data, uint8_t latch) const;
    [[nodiscard]] uint8_t readResult(const Planes& planes, uint8_t plane) const;

    bool ega_;
    Registers regs_{};
    uint8_t index_ = 0;
    Planes latches_{};
};
} // namespace vga
