// SPDX-License-Identifier: MIT
// Copyright (C) 2026-2027 Daniel Balsom
#include <cstdio>
#include <cstdlib>
#include "Bus.h"
#include "vga/Sequencer.h"

namespace
{
void check(bool condition, const char* description) {
    if (!condition) {
        std::fprintf(stderr, "FAIL: %s\n", description);
        std::exit(1);
    }
}

constexpr uint32_t kA = 0xa0000;
constexpr uint32_t kB = 0xb8000;
constexpr Vga::Pixel kBlack{}, kRed{255, 0, 0}, kBlue{0, 0, 255};

struct Fixture
{
    Vga card;
    explicit Fixture(VideoAdapter adapter = VideoAdapter::VGA, uint8_t switches = 9) : card({adapter, switches}) {
        card.writeIO(0x3c2, 0x83);
        gc(6, 5);
    }

    void indexed(unsigned port, uint8_t index, uint8_t data) {
        card.writeIO(port, index);
        card.writeIO(port + 1, data);
    }
    void gc(uint8_t index, uint8_t data) { indexed(0x3ce, index, data); }
    void seq(uint8_t index, uint8_t data) { indexed(0x3c4, index, data); }
    void crtc(uint8_t index, uint8_t data) { indexed(0x3d4, index, data); }
    void attr(uint8_t index, uint8_t data) {
        card.readIO(0x3da);
        card.writeIO(0x3c0, index);
        card.writeIO(0x3c0, data);
        card.writeIO(0x3c0, 0x20);
    }
    void dac(uint8_t index, uint8_t red, uint8_t green, uint8_t blue) {
        card.writeIO(0x3c8, index);
        card.writeIO(0x3c9, red);
        card.writeIO(0x3c9, green);
        card.writeIO(0x3c9, blue);
    }
    uint8_t& plane(unsigned p, unsigned offset = 0) { return card.vram()[p * Vga::kPlaneSize + offset]; }

    // Two visible scanlines, one character wide. Keep blanking and sync outside them.
    void raster() {
        crtc(0, 8);
        crtc(1, 0);
        crtc(2, 2);
        crtc(3, 8);
        crtc(4, 4);
        crtc(5, 5);
        crtc(6, 6);
        crtc(7, 0x10);
        crtc(9, 0);
        crtc(0x0a, 0x20);
        crtc(0x10, 3);
        crtc(0x11, 0x24);
        crtc(0x12, 1);
        crtc(0x13, 1);
        crtc(0x15, 3);
        crtc(0x16, 5);
        crtc(0x17, 0xe3);
        attr(0x10, 1);
        attr(0, 0);
        attr(1, 0x24);
        attr(2, 9);
        dac(0x24, 63, 0, 0);
        dac(9, 0, 0, 63);
    }
    const Vga::Frame& render() {
        const auto target = card.frameCount() + 2;
        for (unsigned i = 0; i < 300000 && card.frameCount() < target; ++i) {
            card.advanceOsc(3);
        }
        check(card.frameCount() == target, "raster produces complete frames");
        return card.frontBuffer();
    }
};

void registerFiles() {
    Fixture vga;
    Fixture ega(VideoAdapter::EGA);
    for (Fixture* f : {&vga, &ega}) {
        auto& card = f->card;
        const bool enhanced = card.isEga();
        f->seq(2, 5);
        f->gc(8, 0x69);
        check(card.readIO(0x3c4) == (enhanced ? 0xff : 2) && card.readIO(0x3c5) == (enhanced ? 0xff : 5),
              "sequencer readback only on VGA");
        check(card.readIO(0x3ce) == (enhanced ? 0xff : 8) && card.readIO(0x3cf) == (enhanced ? 0xff : 0x69),
              "graphics readback only on VGA");
        f->crtc(0x0f, 0x42);
        check(card.readIO(0x3d5) == 0x42 && card.readIO(0x3b5) == 0xff, "color CRTC cursor port selection");
        f->crtc(0, 0x55);
        check(card.readIO(0x3d5) == (enhanced ? 0 : 0x55), "EGA timing registers are write only");
        card.writeIO(0x3c2, 0x82);
        check(card.readIO(0x3cc) == (enhanced ? 0xff : 0x82), "misc output readback only on VGA");
        card.writeIO(0x3b4, 0x0f);
        check(card.readIO(0x3b5) == 0x42 && card.readIO(0x3da) == 0xff, "monochrome CRTC and status ports");
        f->crtc(0x0e, 0x77);
        check(card.readIO(0x3b5) == 0x77 && card.readIO(0x3d5) == 0xff,
              "both CRTC port pairs accept writes but only the selected pair reads back");
        card.writeIO(0x3ba, 0xff);
        card.writeIO(0x3da, 0);
        check(card.registers().feature == (enhanced ? 3 : 0x0b), "only the active feature port accepts writes");
        card.readIO(0x3ba);
        card.writeIO(0x3c0, 0x13);
        check(card.readIO(0x3da) == 0xff && card.registers().attr_data == enhanced,
              "only VGA resets the flip-flop on the inactive status port");
        if (!enhanced) {
            card.writeIO(0x3c0, 0x13);
        }
        card.writeIO(0x3c0, 5);
        check(card.registers().attribute[0x13] == 5, "attribute data write in monochrome mode");
        card.writeIO(0x3c0, 3);
        card.readIO(0x3ba);
        card.writeIO(0x3c0, 0x13);
        check(card.readIO(0x3c1) == (enhanced ? 0xff : 5), "active status resets attribute flip-flop");
        card.writeIO(0x3c1, 0xff);
        check(card.registers().attribute[0x13] == 0x0f, "attribute data port masks horizontal panning");
        card.writeIO(0x3c0, 0x14);
        card.writeIO(0x3c0, 0xff);
        check(card.registers().attribute[0x14] == (enhanced ? 0 : 0x0f), "color select is VGA only");
        card.writeIO(0x3c0, 0x1f);
        card.writeIO(0x3c0, 0xff);
        check(!card.registers().attr_data, "unimplemented attribute registers still advance the flip-flop");
    }
    Vga switches({VideoAdapter::EGA, 0b1010});
    for (unsigned i = 0; i < 4; ++i) {
        switches.writeIO(0x3c2, i << 2);
        check(static_cast<bool>(switches.readIO(0x3c2) & 0x10) == !(i & 1), "EGA DIP multiplexer order");
    }
    switches.reset();
    check(switches.readIO(0x3c2) & 0x10, "switches survive reset");
    ega.dac(0, 0x3f, 0x3f, 0x3f);
    check(ega.card.readIO(0x3c6) == 0xff && ega.card.readIO(0x3c9) == 0xff, "EGA has no DAC");
    vga.dac(255, 0xff, 12, 13);
    check(vga.card.readIO(0x3c8) == 0 && vga.card.readIO(0x3c7) == 0, "DAC write wraps after three components");
    vga.dac(0, 4, 0x12, 4);
    check(vga.card.readIO(0x3c2) & 0x10, "color DAC sense");
    vga.card.writeIO(0x3c7, 255);
    check(vga.card.readIO(0x3c7) == 3 && vga.card.readIO(0x3c9) == 63 && vga.card.readIO(0x3c9) == 12 &&
              vga.card.readIO(0x3c9) == 13 && vga.card.readIO(0x3c9) == 4,
          "six bit DAC read and auto-increment");
    vga.card.writeIO(0x3c2, 3);
    vga.crtc(0x11, 0x80);
    vga.crtc(0, 0);
    vga.crtc(7, 0);
    check(vga.card.registers().crtc[0] == 0x55 && vga.card.readIO(0x3d5) == 0x2e, "CRTC protection exception");
}

void characterMaps() {
    vga::Sequencer seq(VideoAdapter::VGA);
    constexpr uint16_t glyph = 0x41 * 32 + 4;
    seq.plane(0, 0) = 0x41;
    seq.plane(1, 0) = 0x0f;
    seq.plane(2, glyph) = 0x55;
    seq.plane(2, 0x2000 + glyph) = 0xaa;
    seq.select(3);
    seq.writeData(0x20);
    const auto a = seq.glyph(seq.fetchCharacter(0), 4);
    check(a.glyph == 0xaa && a.foreground == 7, "attribute bit 3 selects map A when the maps differ");
    seq.plane(1, 0) = 7;
    check(seq.glyph(seq.fetchCharacter(0), 4).glyph == 0x55, "clearing bit 3 selects map B");

    seq.reset();
    seq.plane(0, 0) = 0x41;
    seq.plane(1, 0) = 0x0f;
    seq.plane(2, glyph) = 0x33;
    const auto cell = seq.glyph(seq.fetchCharacter(0), 4);
    check(cell.glyph == 0x33 && cell.foreground == 15, "reset restores one map and foreground intensity");
}

void memoryPipeline() {
    Fixture f;
    auto& card = f.card;
    f.plane(0) = 0x55;
    f.plane(1) = 0x33;
    f.plane(2) = 0xaa;
    f.plane(3) = 0xcc;
    f.gc(4, 2);
    check(card.readMem(kA) == 0xaa, "mode 0 selects read plane");
    f.gc(2, 1);
    f.gc(7, 3);
    f.gc(5, 8);
    check(card.readMem(kA) == 0x44, "mode 1 compares only selected planes");
    f.gc(7, 0);
    check(card.peekMem(kA + 1) == 0xff, "all don't-care ignores every bit");
    f.gc(5, 1);
    f.gc(8, 0);
    card.writeMem(kA + 1, 0);
    check(f.plane(0, 1) == 0x55 && f.plane(1, 1) == 0x33 && f.plane(2, 1) == 0xaa && f.plane(3, 1) == 0xcc,
          "peek preserves all latches, mode 1 copies them ignoring bit mask");
    f.gc(0, 1);
    f.gc(1, 3);
    f.gc(3, 0x19);
    f.gc(5, 0);
    f.gc(8, 0xf0);
    card.writeMem(kA + 2, 0x81);
    check(f.plane(0, 2) == 0xa5 && f.plane(1, 2) == 0x33 && f.plane(2, 2) == 0x6a && f.plane(3, 2) == 0x0c,
          "mode 0 rotates, substitutes set/reset and applies masked XOR");
    f.gc(5, 2);
    f.gc(3, 0x10);
    card.writeMem(kA + 3, 0x0a);
    check(f.plane(0, 3) == 0x55 && f.plane(1, 3) == 0xf3 && f.plane(2, 3) == 0xaa && f.plane(3, 3) == 0xfc,
          "mode 2 expands the low nibble and applies masked OR");
    f.seq(2, 0x0b);
    f.gc(0, 5);
    f.gc(1, 0);
    f.gc(3, 0x19);
    f.gc(5, 3);
    f.gc(8, 0xb0);
    card.writeMem(kA + 4, 0xe1); // ROR 1 = F0, effective mask = B0
    check(f.plane(0, 4) == 0xf5 && f.plane(1, 4) == 3 && f.plane(2, 4) == 0 && f.plane(3, 4) == 0x4c,
          "mode 3 combines rotated mask, set/reset, latches and map mask, bypassing XOR");
    Fixture ega(VideoAdapter::EGA);
    ega.gc(5, 3);
    ega.gc(0, 15);
    ega.card.writeMem(kA, 0xff);
    check(!ega.plane(0), "mode 3 is reserved on EGA");
}

void addressing() {
    Fixture f;
    auto& card = f.card;
    card.writeIO(0x3c2, 1);
    card.writeMem(kA, 1);
    check(card.readMem(kA) == 0xff && !f.plane(0), "misc RAM disable");
    card.writeIO(0x3c2, 3);
    f.gc(6, 0);
    card.writeMem(0xbffff, 0x97);
    check(card.readMem(0xaffff) == 0x97 && card.peekMem(0xc0000) == 0xff, "128 KiB aperture wraps planes");
    f.gc(6, 4);
    check(card.peekMem(0xb0000) == 0xff, "64 KiB aperture ends at AFFFF");
    f.gc(6, 8);
    card.writeMem(0xb0000, 0x55);
    check(card.peekMem(0xb0000) == 0x55 && card.peekMem(kB) == 0xff, "monochrome 32 KiB window");
    f.gc(6, 0x0e);
    f.gc(5, 0x10);
    f.seq(4, 2);
    f.seq(2, 3);
    card.writeMem(kB + 2, 'A');
    card.writeMem(kB + 3, 7);
    check(f.plane(0, 2) == 'A' && f.plane(1, 2) == 7 && card.readMem(kB + 3) == 7, "odd/even text lanes");
    f.seq(4, 0x0e);
    f.seq(2, 0x0b);
    f.gc(6, 5);
    f.gc(5, 0x40);
    for (unsigned i = 0; i < 4; ++i) {
        card.writeMem(kA + 4 + i, 1 + i);
    }
    check(card.readMem(kA + 5) == 2 && f.plane(2, 4) == 0 && card.readMem(kA + 7) == 4, "chain four and map mask");
}

void scanout() {
    Fixture planar;
    planar.raster();
    // Each eight-dot group covers half the palette, leftmost bit first.
    for (unsigned i = 0; i < 16; ++i) {
        planar.attr(i, i);
        planar.dac(i, i, 0, 0);
    }
    planar.plane(0) = planar.plane(0, 2) = 0x55;
    planar.plane(1) = planar.plane(1, 2) = 0x33;
    planar.plane(2) = planar.plane(2, 2) = 0x0f;
    planar.plane(3, 2) = 0xff;
    const auto& ramp = planar.render();
    check(ramp.pixels.size() == 16, "two eight-dot planar groups");
    for (unsigned i = 0; i < 16; ++i) {
        check(ramp.pixels[i].r == i * 4, "planar scanout preserves all plane weights and dot order");
    }

    Fixture ega(VideoAdapter::EGA);
    ega.raster();
    ega.plane(0) = 0x40;
    ega.plane(1, 1) = 0x80;
    ega.attr(0x13, 1);
    const auto& frame = ega.render();
    check(frame.width == 8 && frame.height == 2 && frame.pixels[0] == kRed && frame.pixels[7] == kBlue,
          "EGA six-bit color and panning through the next character");
    ega.crtc(0x18, 1);
    ega.crtc(7, 0);
    ega.attr(0x10, 0x21);
    check(ega.render().pixels[8] == kRed, "EGA keeps horizontal panning below line compare");

    Fixture vga;
    vga.raster();
    vga.crtc(0x18, 1);
    vga.crtc(7, 0);
    vga.attr(0x10, 0x21);
    vga.attr(0x13, 1);
    vga.plane(0) = 0x40;
    const auto& split = vga.render();
    check(split.pixels[0] == kRed && split.pixels[8] == kBlack && split.pixels[9] == kRed,
          "VGA pixel panning compatibility resets panning below the split");
    vga.gc(5, 0x40);
    vga.attr(0x10, 0x41);
    vga.attr(0x13, 3);
    vga.plane(1) = 0x89;
    vga.plane(0, 1) = 0x24;
    vga.card.writeIO(0x3c6, 0x7f);
    const auto& packed = vga.render();
    check(packed.pixels[0] == kBlue && packed.pixels[1] == kBlue && packed.pixels[6] == kRed,
          "VGA 256-color panning counts pairs of dots, applies DAC mask and fetches adjacent pixels");

    Fixture text;
    text.raster();
    text.seq(1, 0);
    text.crtc(0x14, 31); // Underline lies outside the cell.
    text.attr(0x10, 4);
    text.attr(0x13, 8);
    text.plane(0) = 0xc4;
    text.plane(1) = 1;
    text.plane(2, 0xc4 * 32) = 0x81;
    const auto& glyph = text.render();
    check(glyph.width == 9 && glyph.pixels[0] == kRed && glyph.pixels[1] == kBlack && glyph.pixels[8] == kRed,
          "plane 2 font, ninth column line graphics and unshifted pan value 8");
    text.attr(0x13, 0);
    check(text.render().pixels[0] == kBlack, "nine-dot text pan value zero shifts one dot");
}

void displayAddressing() {
    Fixture mono(VideoAdapter::EGA, 0b1011);
    mono.raster();
    mono.attr(1, 8);
    mono.attr(2, 0x18);
    mono.plane(0) = 0x80;
    mono.plane(1) = 0x40;
    const auto& gray = mono.render();
    check(gray.pixels[0] == Vga::Pixel{170, 170, 170} && gray.pixels[1] == Vga::Pixel{255, 255, 255},
          "monochrome EGA uses the video and intensity outputs");

    Fixture f;
    f.raster();
    f.crtc(0x0d, 5);
    f.crtc(8, 0x20);
    f.plane(0, 6) = 0x80;
    f.plane(1, 8) = 0x80;
    const auto& page = f.render();
    check(page.pixels[0] == kRed && page.pixels[8] == kBlue, "latched start address, byte pan and row stride");
    f.crtc(9, 0x80);
    check(f.render().pixels[8] == kRed, "VGA double scan repeats the row");
    f.attr(0x10, 0x81);
    f.attr(0x14, 5);
    f.dac(0x54, 0, 0, 63);
    check(f.render().pixels[0] == kBlue, "attribute color select supplies DAC address bits 4..7");
    f.attr(0x12, 0x0e);
    check(f.render().pixels[0] == kBlack, "color plane enable masks pixels before palette lookup");
}

void crtcSignals() {
    vga::Crtc crtc(VideoAdapter::VGA);
    auto set = [&](unsigned index, uint8_t value) {
        crtc.select(index);
        crtc.writeData(value);
    };
    auto clocks = [&](unsigned count, unsigned divisor = 1) {
        while (count--) {
            crtc.tick(divisor, {});
        }
    };
    const auto& s = crtc.status();

    set(0, 17); // 22 character clocks
    set(1, 6);
    set(2, 7);
    set(3, 17);
    set(4, 9);
    set(5, 16);
    set(9, 1);
    clocks(22);
    check(s.den && s.cref && crtc.column() == 0 && crtc.scanline() == 1, "visible row starts at horizontal total");
    clocks(7);
    check(!s.den && s.den_skew && !s.hblank, "display enable ends before horizontal blank");
    clocks(1);
    check(s.hblank && s.cref, "blank starts one clock before address generation stops");
    clocks(1);
    check(s.hsync && !s.cref && !s.den_skew, "horizontal retrace starts at R4");
    clocks(6);
    check(s.begin_hsync && s.hsync && crtc.scanline() == 2 && crtc.column() == 15,
          "monitor sync advances the scanline during a long CRTC pulse");
    clocks(1);
    check(!s.begin_hsync && s.hsync, "monitor event lasts one clock");
    clocks(1);
    check(!s.hsync && !s.hblank && s.hborder, "retrace and blank end at their programmed positions");
    clocks(5);
    check(crtc.scanline() == 2 && crtc.rowScan() == 0 && crtc.memoryAddress() == 80,
          "row address advances at horizontal total without another sync");

    set(4, 30);
    clocks(44);
    check(crtc.scanline() == 2, "horizontal total alone does not clock the scanline counter");
    set(4, 9);
    clocks(12, 2);
    check(s.begin_hsync && s.hsync && crtc.scanline() == 3, "half clock reduces the monitor pulse to three clocks");
    clocks(10, 2);
    set(5, 0x4b); // Two clocks of horizontal retrace delay
    clocks(10);
    check(!s.hsync, "retrace start waits for the programmed delay");
    clocks(1);
    check(s.hsync, "delayed horizontal retrace starts");
    clocks(3);
    check(!s.hsync && s.begin_hsync, "short pulse ends monitor sync when retrace delay expires");
}

void timing() {
    Fixture ega(VideoAdapter::EGA);
    ega.raster();
    ega.crtc(0x11, 0x14);
    // Clock 0 on EGA is ISA OSC, eight dots per character and ten characters per line.
    ega.card.advanceOsc(30 * 8);
    check(ega.card.scanline() == 3 && (ega.card.readIO(0x3da) & 9) == 9 && ega.card.crtcStatus().vsync,
          "EGA enters retrace at vertical retrace start");
    ega.card.advanceOsc(16 * 8);
    check(ega.card.frameCount() == 1 && ega.card.interruptPending() && !ega.card.crtcStatus().vsync,
          "EGA retrace end triggers the monitor and IRQ2");
    ega.crtc(0x11, 4);
    check(!ega.card.interruptPending(), "CRTC interrupt clear");
    ega.card.advanceOsc(35 * 8);
    check(ega.card.scanline() == 0 && !(ega.card.readIO(0x3da) & 9), "EGA frame returns to active display");

    Fixture vga;
    vga.raster();
    vga.crtc(1, 3);
    vga.crtc(2, 5);
    vga.seq(1, 0x21);
    vga.attr(1, 0x3f);
    vga.plane(0) = 0xff;
    vga.dac(0x3f, 63, 0, 0);
    check(vga.render().pixels[0] == kBlack, "sequencer Screen Off blanks the display");
    for (int i = 0; i < 500 && (vga.card.scanline() != 0 || vga.card.column() != 3); ++i) {
        vga.card.advanceOsc(1);
    }
    check((vga.card.readIO(0x3da) & 0x30) == 0x30, "IBM VGA diagnostics see color feedback during Screen Off");
    const unsigned clocks = 100000;
    for (unsigned i = 0; i < clocks; ++i) {
        vga.card.advanceOsc(3);
    }
    // VSYNC ends six clocks into line four. Sync and blank end each hold the line counter once.
    const auto characters = vga.card.ticks() * 25175000 / (14318180ull * 8);
    const auto expected = 1 + (characters - (4 * 13 + 6)) / (13 * 8);
    check(vga.card.frameCount() == expected, "VGA clock conversion carries fractions between frames");
}

void busTransfers(VideoAdapter adapter) {
    Bus bus(640, 0, {adapter});
    bus.reset();
    auto out = [&](unsigned port, unsigned value)
    {
        bus.startAccess(port, BusStatus::IoWrite);
        bus.write(value);
    };
    out(0x3c2, 3);
    bus.startAccess(0x3ce, BusStatus::IoWrite, 2);
    bus.driveWriteData(0x0506);
    for (int i = 0; i < 20 && !bus.ready(); ++i) {
        bus.tick();
    }
    check(bus.ready() && bus.vga().registers().graphics[6] == 5, "ISA word OUT writes index before data");
    bus.writeTransfer(0x3ce, 0x0506, 2, BusStatus::IoWrite);
    bus.writeMemoryByte(kA, 0x55);
    bus.writeMemoryByte(kA + 1, 0xca);
    bus.startAccess(kA, BusStatus::MemoryRead, 2);
    for (int i = 0; i < 20 && !bus.ready(); ++i) {
        bus.tick();
    }
    check(bus.ready() && bus.readTransfer(kA, 2, BusStatus::MemoryRead) == 0xca55, "converted ISA word read");
    out(0x3ce, 5);
    out(0x3cf, 1);
    check(bus.peek(kA) == 0x55, "debug inspection works in latch mode");
    bus.writeMemoryByte(kA + 2, 0);
    check(bus.peek(kA + 2) == 0xca, "high byte is the last CPU read");
    bus.startAccess(kA, BusStatus::MemoryRead);
    check(bus.readTransfer(kA, 1, BusStatus::MemoryRead) == 0x55, "byte read");
    bus.writeMemoryByte(kA + 2, 0);
    check(bus.peek(kA + 2) == 0x55, "native byte read also loads the latches");
    bus.reset();
    check(bus.vga().ticks() == 0 && bus.peek(kA) == 0xff, "reset preserves card selection");
}
} // namespace

int main() {
    registerFiles();
    characterMaps();
    memoryPipeline();
    addressing();
    scanout();
    displayAddressing();
    crtcSignals();
    timing();
    busTransfers(VideoAdapter::EGA);
    busTransfers(VideoAdapter::VGA);
}
