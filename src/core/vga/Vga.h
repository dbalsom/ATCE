// SPDX-License-Identifier: MIT
// Copyright (C) 2022-2027 Daniel Balsom
#pragma once

#include <cstdint>
#include <optional>
#include <span>
#include <vector>
#include "AttributeController.h"
#include "Crtc.h"
#include "GraphicsController.h"
#include "Sequencer.h"
#include "VideoConfig.h"

class Vga
{
public:
    static constexpr uint32_t RomBase = 0xc0000;
    static constexpr unsigned kPlaneSize = vga::Sequencer::kPlaneSize;

    explicit Vga(VideoConfig config = {});
    void reset();
    [[nodiscard]] const char* name() const { return isEga() ? "EGA" : "VGA"; }
    [[nodiscard]] bool isEga() const { return config_.adapter == VideoAdapter::EGA; }
    [[nodiscard]] std::span<const uint8_t> optionRom(std::span<uint8_t> image = {}) const;

    // The ISA bus supplies full port numbers and physical memory addresses.
    uint8_t readIO(uint16_t port);
    void writeIO(uint16_t port, uint8_t value);
    uint8_t readMem(uint32_t address) { return graphics_.readMem(sequencer_, misc_, address); }
    void writeMem(uint32_t address, uint8_t value) { graphics_.writeMem(sequencer_, misc_, address, value); }
    [[nodiscard]] uint8_t peekMem(uint32_t address) const { return graphics_.peekMem(sequencer_, misc_, address); }

    void advanceOsc(unsigned edges) {
        sequencer_.advanceOsc(edges);
        while (sequencer_.takeCharacterClock()) {
            clockCharacter();
        }
    }

    [[nodiscard]] bool interruptPending() const { return irq_; }
    [[nodiscard]] uint64_t frameCount() const { return frames_; }
    [[nodiscard]] uint64_t ticks() const { return sequencer_.ticks(); }
    [[nodiscard]] const vga::Crtc::Status& crtcStatus() const { return crtc_.status(); }
    [[nodiscard]] unsigned scanline() const { return crtc_.scanline(); }
    [[nodiscard]] unsigned column() const { return crtc_.column(); }

    using Pixel = vga::AttributeController::Pixel;
    struct Frame
    {
        unsigned width = 0, height = 0;
        std::vector<Pixel> pixels;
    };

    [[nodiscard]] const Frame& frontBuffer() const { return front_; }
    std::span<uint8_t> vram() { return sequencer_.vram(); }

    // Take a debugger snapshot without reading ports or disturbing the latches.
    struct Registers
    {
        vga::Sequencer::Registers sequencer;
        vga::GraphicsController::Registers graphics;
        vga::Crtc::Registers crtc;
        vga::AttributeController::Registers attribute;
        vga::GraphicsController::Planes latches;
        uint8_t misc, feature;
        uint8_t seq_index, gc_index, crtc_index, attr_index;
        bool attr_data;
        uint8_t pel_mask;
    };

    [[nodiscard]] Registers registers() const;
    [[nodiscard]] std::span<const uint8_t> attributeRegisters() const {
        return std::span(attribute_.registers()).first(isEga() ? 20 : 21);
    }
    [[nodiscard]] std::optional<uint8_t> dipSwitches() const {
        if (isEga()) {
            return config_.ega_switches;
        }
        return std::nullopt;
    }
    [[nodiscard]] std::optional<uint8_t> dacMask() const {
        if (isEga()) {
            return std::nullopt;
        }
        return attribute_.pelMask();
    }

private:
    [[nodiscard]] uint16_t crtcPortBase() const { return (misc_ & 1) ? 0x3d0 : 0x3b0; }
    void clockCharacter();
    void beginFrame();
    void shiftDisplay();
    void loadAttributeController();
    void updateCharTick();

    VideoConfig config_;
    uint8_t misc_ = 1, feature_ = 0;
    vga::Crtc crtc_;
    vga::AttributeController attribute_;
    vga::GraphicsController graphics_;
    vga::Sequencer sequencer_;

    uint16_t vma_ = 0;
    vga::Crtc::Beam beam_{};
    vga::Sequencer::Character current_char_{}, next_char_{};
    bool irq_ = false;

    Frame front_, back_;
    uint64_t frames_ = 0;
};
