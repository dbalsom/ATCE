// SPDX-License-Identifier: MIT
// Copyright (C) 2026-2027 Daniel Balsom
#include "../src/core/Bus.h"
#include "../src/frontend/keyboard.h"
#include <array>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <vector>

static void require(bool condition, const char* message) {
    if (!condition) {
        std::fprintf(stderr, "FAIL: %s\n", message);
        std::exit(1);
    }
}

static void ticks(Bus& bus, unsigned count) {
    for (unsigned n = 0; n < count; ++n) {
        bus.tick();
    }
}

// Independent signal-edge oracle: T2 selects memory, Q1 rises at 6 mod 16,
// the next !RAS edge is eight ticks later, and the 8284 adds one CPU clock.
static unsigned byteDataClock(uint32_t address, uint64_t t1) {
    if (address < 0xb8000 || address >= 0xc0000) {
        return 2;
    }
    const auto selection = t1 + 3;
    auto q1 = (selection & ~uint64_t(15)) + 6;
    if (q1 <= selection) { q1 += 16; }
    const auto synchronized_ready = q1 + 8 + 3;
    unsigned clock = 2;
    while (t1 + clock * 3 < synchronized_ready) { ++clock; }
    return clock;
}

static unsigned byteDataClock(Bus& bus, uint32_t address) {
    return byteDataClock(address, bus.cga()->getDebugState().ticks);
}

static unsigned wordDataClock(Bus& bus, uint32_t address) {
    const auto t1 = bus.cga()->getDebugState().ticks;
    const auto low = byteDataClock(address, t1);
    return low + 2 + byteDataClock((address + 1) & 0xfffff, t1 + (low + 2) * 3);
}

static void cgaByteTiming() {
    Bus bus;
    for (unsigned phase = 0; phase < 16; ++phase) {
        for (auto operation : {BusStatus::MemoryRead, BusStatus::MemoryWrite, BusStatus::InstructionFetch}) {
            for (uint32_t address : {0xb8000u, 0xbbfffu, 0xbc000u, 0xbffffu}) {
                bus.reset();
                ticks(bus, phase); // Multiplication by three visits all 16 master phases.
                const auto begin = bus.cga()->getDebugState().ticks;
                const auto pit_begin = bus.pit()->getTicks();
                const auto data_clock = byteDataClock(bus, address);
                bus.cga()->writeMem(address - 0xb8000, 0x5a);
                bus.startAccess(address, operation);
                for (unsigned clock = 1; clock < data_clock; ++clock) {
                    bus.tick();
                    require(!bus.ready() && !bus.ready(), "CGA READY stays low until synchronized release");
                    require(bus.peek(address) == 0x5a, "inspection and wait clocks have no VRAM side effects");
                    require(bus.getCGA() == ((begin + clock * 3) & 15) >> 2, "bus phase follows CGA master clock");
                }
                bus.tick();
                require(bus.ready(), "CGA READY rises on the oracle clock");
                if (operation == BusStatus::MemoryWrite) {
                    bus.writeTransfer(address, 0xa5, 1, operation);
                    require(bus.peek(address ^ 0x4000) == 0xa5, "accepted byte write updates its VRAM mirror");
                }
                else {
                    require(bus.readTransfer(address, 1, operation) == 0x5a, "accepted byte read/fetch returns VRAM");
                }
                require(bus.cga()->getDebugState().ticks == begin + data_clock * 3 &&
                    bus.pit()->getTicks() > pit_begin, "devices continue running through CGA stalls");
                ticks(bus, 16);
                require(bus.ready(), "completed wait does not restart when CGA phase wraps");
            }
        }
    }
    for (auto operation : {BusStatus::MemoryRead, BusStatus::MemoryWrite, BusStatus::InstructionFetch,
                           BusStatus::Passive, BusStatus::Halt, BusStatus::InterruptAcknowledge}) {
        for (uint32_t address : {0xb7fffu, 0xc0000u, 0xfe000u}) {
            bus.reset();
            bus.startAccess(address, operation);
            ticks(bus, 2);
            require(bus.ready(), "non-CGA memory and non-memory operations do not wait");
        }
    }
    for (auto operation : {BusStatus::Passive, BusStatus::Halt, BusStatus::InterruptAcknowledge}) {
        bus.startAccess(0xb8000, operation);
        ticks(bus, 2);
        require(bus.ready(), "CGA address alone does not select memory");
    }
    bus.startAccess(0xb8000, BusStatus::MemoryRead);
    bus.tick();
    require(!bus.ready(), "replacement test starts with a pending CGA wait");
    bus.startAccess(0x100, BusStatus::MemoryRead);
    require(bus.ready(), "replacement access cancels CGA wait");
}

// The 286 issues an odd word in two physical cycles: first D15..8, then D7..0.
static void splitWord(Bus& bus, uint32_t start, uint16_t value) {
    for (auto operation : {BusStatus::MemoryWrite, BusStatus::MemoryRead}) {
        for (unsigned i = 0; i < 2; ++i) {
            const uint32_t addr = (start + i) & 0xffffff;
            const uint8_t byte = uint8_t(value >> (8 * i));
            bus.startAccess(addr, operation);
            const auto& pins = bus.dataBus();
            require(pins.address == addr && pins.bhe_n == (i == 1), "split-word address and BHE#");
            if (operation == BusStatus::MemoryWrite) { bus.driveWriteData(byte); }
            ticks(bus, byteDataClock(bus, addr));
            require(bus.ready(), "split byte completes after its own wait");
            if (operation == BusStatus::MemoryWrite) { bus.writeTransfer(addr, byte, 1, operation); }
            else {
                const auto expected = bus.peek(addr);
                require(bus.readTransfer(addr, 1, operation) == expected, "split read returns addressed byte");
                require(pins.data == uint16_t(expected << (i == 0 ? 8 : 0)), "split read drives its physical lane");
            }
        }
    }
}

static void nativeMemory() {
    Bus bus;
    require(!bus.isRom(0xfffff0), "reset vector is unmapped until firmware is supplied");
    bus.loadBios(std::vector<uint8_t>(8192, 0x90));
    bus.reset();
    for (uint32_t address : {0x100u, 0x102u, 0xb7ffeu}) {
        bus.startAccess(address, BusStatus::MemoryWrite, 2);
        bus.driveWriteData(0xa534);
        require(bus.ready(), "motherboard RAM does not add conversion waits");
        bus.writeTransfer(address, 0xa534, 2, BusStatus::MemoryWrite);
        require(bus.peek(address) == 0x34 && bus.peek(address + 1) == 0xa5, "native RAM word write");
        bus.startAccess(address, BusStatus::MemoryRead, 2);
        require(bus.ready() && bus.readTransfer(address, 2, BusStatus::MemoryRead) == 0xa534,
            "native RAM word read");
    }
    bus.startAccess(0xfe000, BusStatus::InstructionFetch, 2);
    require(bus.ready() && bus.readTransfer(0xfe000, 2, BusStatus::InstructionFetch) ==
        (bus.peek(0xfe000) | (bus.peek(0xfe001) << 8)), "motherboard ROM fetch bypasses conversion");

    const auto last_rom_byte = bus.peek(0xffffff);
    splitWord(bus, 0x101, 0x6e2f);
    require(bus.peek(0x101) == 0x2f && bus.peek(0x102) == 0x6e, "unaligned word across two RAM rows");
    splitWord(bus, 0xffffff, 0x5a12);
    require(bus.peek(0) == 0x5a && bus.peek(0xffffff) == last_rom_byte, "24-bit wrap preserves ROM protection");
}

static void isaMemory() {
    Bus bus;
    bus.reset();
    for (unsigned phase = 0; phase < 16; ++phase) {
        for (uint32_t address : {0xb7fffu, 0xb8000u, 0xbbffeu, 0xbbfffu, 0xbc000u, 0xbfffeu, 0xbffffu}) {
            ticks(bus, phase);
            if (address & 1) {
                splitWord(bus, address, 0xa534);
                require(bus.peek(address) == 0x34 && bus.peek(address + 1) == (address == 0xbffff ? 0xff : 0xa5),
                        "split word crosses the RAM, CGA or open-bus boundary");
                bus.reset();
                continue;
            }
            const auto low_clock = byteDataClock(bus, address);
            const auto word_clock = wordDataClock(bus, address);
            bus.startAccess(address, BusStatus::MemoryWrite, 2);
            bus.driveWriteData(0xa534);
            require(!bus.ready(), "ISA word holds READY at T1");
            ticks(bus, low_clock - 1);
            require(!bus.ready(), "ISA word holds READY at T2");
            bus.tick();
            require(!bus.ready() && bus.peek(address) == 0x34 && bus.peek(address + 1) != 0xa5,
                "first ISA memory byte commits alone while the CPU waits");
            ticks(bus, word_clock - low_clock - 1);
            require(!bus.ready() && bus.peek(address + 1) != 0xa5, "high byte waits for its own data phase");
            bus.tick();
            const auto high = address + 1 == 0xc0000 ? 0xff : 0xa5;
            require(bus.ready() && bus.peek(address + 1) == high, "READY rises after the high memory byte");
            bus.writeTransfer(address, 0xa534, 2, BusStatus::MemoryWrite);

            const auto read_low_clock = byteDataClock(bus, address);
            const auto read_word_clock = wordDataClock(bus, address);
            bus.startAccess(address, BusStatus::MemoryRead, 2);
            ticks(bus, read_low_clock);
            require(!bus.ready(), "ISA word read holds READY after its low byte");
            ticks(bus, read_word_clock - read_low_clock);
            require(bus.ready() && bus.readTransfer(address, 2, BusStatus::MemoryRead) == ((high << 8) | 0x34),
                "ISA memory assembles both bytes");
            bus.reset();
        }
    }

    bus.startAccess(0xb8000, BusStatus::MemoryWrite);
    ticks(bus, byteDataClock(bus, 0xb8000));
    require(bus.ready(), "byte CGA access completes its device wait");
    bus.writeTransfer(0xb8000, 0x78, 1, BusStatus::MemoryWrite);
    require(bus.peek(0xbc000) == 0x78 && bus.peek(0xb8001) == 0, "CGA mirror and byte lane are preserved");

    bus.cga()->writeMem(1, 0x12);
    const auto fetch_low_clock = byteDataClock(bus, 0xbc000);
    const auto fetch_word_clock = wordDataClock(bus, 0xbc000);
    bus.startAccess(0xbc000, BusStatus::InstructionFetch, 2);
    ticks(bus, fetch_low_clock);
    bus.cga()->writeMem(0, 0x99);
    bus.cga()->writeMem(1, 0x56);
    ticks(bus, fetch_word_clock - fetch_low_clock);
    require(bus.ready() && bus.readTransfer(0xbc000, 2, BusStatus::InstructionFetch) == 0x5678,
        "CGA fetch latches each byte on its separate data phase");
    bus.cga()->writeMem(1, 0xee);
    require(bus.readTransfer(0xbc000, 2, BusStatus::InstructionFetch) == 0x5678,
        "CPU completion consumes latched ISA data without reading the device again");

    bus.startAccess(0xc0000, BusStatus::MemoryRead, 2);
    require(!bus.ready(), "unpopulated expansion memory is still on ISA");
    ticks(bus, 6);
    require(bus.ready() && bus.readTransfer(0xc0000, 2, BusStatus::MemoryRead) == 0xffff,
        "unpopulated ISA memory returns open bus");
}

static void ioPortDecoding() {
    Bus bus;
    bus.reset();
    auto write = [&](uint16_t port, uint8_t data) {
        bus.startAccess(port, BusStatus::IoWrite);
        bus.writeTransfer(port, data, 1, BusStatus::IoWrite);
    };
    auto read = [&](uint16_t port) {
        bus.startAccess(port, BusStatus::IoRead);
        return bus.readTransfer(port, 1, BusStatus::IoRead);
    };

    write(0x0043, 0x10); // Channel 0, mode 0, low byte only.
    write(0x0044, 0x35);
    write(0x0140, 0x99);
    bus.pit()->tick(); // The first clock loads 35h into the counting element.
    write(0x0443, 0); // Latch channel 0 before reading it through each mirror.
    require(read(0x0040) == 0x35 && read(0x0044) == 0x35 && read(0x0440) == 0x35,
            "0040h, 0044h and 0440h select PIT channel 0");
    require(read(0x0140) == 0xff && read(0x0240) == 0xff, "A8 or A9 high deselects the planar");

    write(0xfc3f, 0x5a);
    require(read(0x0021) == 0x5a, "primary PIC ignores A1-A4 and A10-A15");
    write(0x0491, 0x37);
    require(read(0x0081) == 0x37, "DMA channel 2 page register mirrors at 0491h");
    bus.writeMemoryByte(0x84, 0x23);
    require(read(0x84) == 0xff, "unimplemented page register reads return open bus");

    write(0x046e, 0xaa);
    ticks(bus, 128);
    require((read(0x0064) & 1) && read(0x046a) == 0x55, "8042 status and data mirrors share the output buffer");
    write(0x046f, 3);
    require((read(0x0061) & 3) == 3, "odd keyboard-bank ports select system port B");

    write(0x07d6, 15); // 6845 cursor address low register.
    write(0x03d7, 0x52);
    require(read(0x03d5) == 0x52 && read(0x07d7) == 0x52, "CGA decodes its own index and data mirrors");
    write(0x03c5, 0x99);
    require(read(0x03d5) == 0x52 && read(0x03c5) == 0xff, "the EGA port range does not select CGA");
    require(read(0x03f4) != 0xff && read(0x03e4) == 0xff && read(0x03fc) == 0xff &&
            read(0x07f4) == 0xff, "only the primary diskette range selects the FDC");
}

static void picCascade() {
    Bus bus;
    bus.reset();
    auto out = [&](unsigned port, uint8_t data) {
        bus.startAccess(port, BusStatus::IoWrite);
        bus.write(data);
    };
    auto acknowledge = [&] {
        bus.startAccess(0, BusStatus::InterruptAcknowledge);
        bus.read();
        return bus.read();
    };

    out(0x20, 0x11);
    out(0xa0, 0x11);
    out(0x21, 0x08);
    out(0xa1, 0x70);
    out(0x21, 4);
    out(0xa1, 2);
    out(0x21, 1);
    out(0xa1, 1);
    out(0x21, 0xfb); // Enable the cascade on primary IRQ2.
    out(0xa1, 0xf7); // Enable IRQ11 and mask IRQ12.

    bus.setIRQLine(12, true);
    require(!bus.interruptPending(), "masked IRQ12 leaves the cascade low");
    bus.setIRQLine(11, true);
    require(bus.interruptPending() && acknowledge() == 0x73, "IRQ11 immediately supplies its secondary vector");
    bus.setIRQLine(11, false);
    out(0xa1, 0xe7);
    require(!bus.interruptPending(), "IRQ12 waits while IRQ11 is in service");
    out(0xa0, 0x20);
    require((bus.getIRQLines() & 4) && !bus.interruptPending(), "secondary EOI raises IRQ2 for pending IRQ12");
    out(0x20, 0x20);
    require(bus.interruptPending() && acknowledge() == 0x74, "primary EOI admits the next cascaded interrupt");
}

static void wordIo() {
    Bus bus;
    bus.reset();
    // DMA address/count ports share a byte pointer. Observe the byte writes
    // independently without starting another CPU bus access.
    bus.startAccess(0, BusStatus::IoWrite, 2);
    ticks(bus, 12);
    require(!bus.ready() && bus.dmac()->getDMADebugStatus().channels[0].baseAddress == 0,
        "converter waits for CPU write data without deadlocking its handoff");
    bus.driveWriteData(0x3412);
    bus.tick();
    auto state = bus.dmac()->getDMADebugStatus();
    require(!bus.ready() && state.channels[0].baseAddress == 0x12 && state.channels[0].baseWordCount == 0,
        "low I/O byte commits before the high I/O byte");
    bus.driveWriteData(0xffff);
    ticks(bus, 4);
    require(!bus.ready() && bus.dmac()->getDMADebugStatus().channels[0].baseWordCount == 0,
        "second I/O cycle includes the device wait state");
    bus.tick();
    state = bus.dmac()->getDMADebugStatus();
    require(bus.ready() && state.channels[0].baseWordCount == 0x3400,
        "READY rises only after both I/O writes using latched data");
    bus.dmac()->write(0, 0x99);
    bus.writeTransfer(0, 0x3412, 2, BusStatus::IoWrite);
    require(bus.dmac()->getDMADebugStatus().channels[0].baseAddress == 0x99,
        "CPU write completion does not replay I/O side effects");

    bus.reset();
    bus.dmac()->write(0, 0x12);
    bus.dmac()->write(0, 0x34);
    bus.dmac()->write(1, 0x56);
    bus.dmac()->write(1, 0x78);
    bus.startAccess(0, BusStatus::IoRead, 2);
    ticks(bus, 2);
    require(!bus.ready(), "first I/O cycle includes a wait state");
    bus.tick();
    // Change address after its low byte was read; preserve the byte pointer.
    bus.dmac()->write(0, 0xab);
    bus.dmac()->write(0, 0xcd);
    ticks(bus, 4);
    require(!bus.ready(), "READY remains low between I/O reads");
    bus.tick();
    require(bus.ready() && bus.readTransfer(0, 2, BusStatus::IoRead) == 0x7812,
        "I/O word read latches low address and high count at separate times");
    bus.dmac()->write(1, 0xff);
    bus.dmac()->write(1, 0xee);
    require(bus.readTransfer(0, 2, BusStatus::IoRead) == 0x7812, "I/O completion does not reread ports");

    bus.startAccess(0x10082, BusStatus::IoWrite, 2);
    bus.driveWriteData(0x9876);
    ticks(bus, 8);
    require(bus.ready(), "word I/O write completes with stable CPU data");
    bus.writeTransfer(0x10082, 0x9876, 2, BusStatus::IoWrite);
    bus.startAccess(0x10082, BusStatus::IoRead, 2);
    ticks(bus, 8);
    require(bus.readTransfer(0x10082, 2, BusStatus::IoRead) == 0x9876, "I/O addresses wrap at 16 bits");
    bus.startAccess(0x83, BusStatus::IoRead, 1);
    require(bus.readTransfer(0x83, 1, BusStatus::IoRead) == 0x98 && bus.dataBus().data == 0x9800,
            "odd I/O byte travels on D15..8");
}

static void resetAndDma() {
    Bus bus;
    bus.reset();
    bus.startAccess(0xb8000, BusStatus::MemoryWrite, 2);
    bus.driveWriteData(0x5634);
    ticks(bus, byteDataClock(bus, 0xb8000));
    require(bus.peek(0xb8000) == 0x34 && !bus.ready(), "reset test reaches partially converted word");
    bus.reset();
    ticks(bus, 12);
    require(bus.ready() && bus.peek(0xb8001) == 0, "reset cancels pending high-byte write");

    const auto word_clock = wordDataClock(bus, 0xb8000);
    bus.startAccess(0xb8000, BusStatus::MemoryWrite, 2);
    bus.driveWriteData(0xa534);
    bus.dmac()->setDMARequestLine(0, true);
    for (unsigned n = 0; n < word_clock; ++n) {
        bus.tick();
        require(!bus.getAEN(), "DMA cannot acquire the bus halfway through conversion");
    }
    require(bus.ready() && bus.peek(0xb8001) == 0xa5, "word finishes before pending DMA grant");
    bus.tick();
    require(bus.getAEN(), "DMA can acquire the bus after conversion completes");

    bus.startAccess(0xb8002, BusStatus::MemoryWrite, 2);
    bus.driveWriteData(0x9876);
    unsigned waits = 0;
    while (bus.getAEN() && waits++ < 30) {
        require(!bus.ready() && bus.peek(0xb8002) == 0, "existing DMA ownership stalls the converter");
        bus.tick();
    }
    while (!bus.ready() && waits++ < 60) {
        bus.tick();
    }
    require(bus.ready() && bus.peek(0xb8002) == 0x76 && bus.peek(0xb8003) == 0x98,
        "conversion resumes after DMA releases the bus");
}

static void cgaDmaTiming() {
    Bus bus;
    for (unsigned phase = 0; phase < 16; ++phase) {
        for (unsigned width : {1u, 2u}) {
            for (unsigned dma_clock = 0; dma_clock < 6; ++dma_clock) {
                bus.reset();
                ticks(bus, phase);
                bus.dmac()->setDMARequestLine(0, true);
                ticks(bus, 3 + dma_clock);
                require(bus.getAEN(), "deferred CGA test begins during DMA ownership");
                bus.startAccess(0xb8000, BusStatus::MemoryWrite, width);
                bus.driveWriteData(0xa534);
                unsigned timeout = 0;
                while (bus.getAEN() && ++timeout < 20) {
                    bus.tick();
                    require(!bus.ready() && bus.peek(0xb8000) == 0, "DMA-owned clocks cannot complete a CPU byte");
                }
                require(timeout < 20, "DMA releases the bus");
                // Non-converted bytes restart on delayed T1; the converter
                // remains frozen for one more clock until dmaReady().
                const auto t1 = bus.cga()->getDebugState().ticks + (width == 2 ? 3 : 0);
                const auto low = byteDataClock(0xb8000, t1);
                const auto complete = width == 1 ? low :
                    1 + low + 2 + byteDataClock(0xb8001, t1 + (low + 2) * 3);
                for (unsigned clock = 1; clock < complete; ++clock) {
                    bus.tick();
                    require(!bus.ready(), "DMA-delayed access waits from its actual resumed T2 phase");
                }
                bus.tick();
                require(bus.ready(), "DMA-delayed CGA access releases READY on its oracle clock");
                bus.writeTransfer(0xb8000, width == 1 ? 0x34 : 0xa534, width, BusStatus::MemoryWrite);
                require(bus.peek(0xb8000) == 0x34 && bus.peek(0xb8001) == (width == 1 ? 0 : 0xa5),
                    "DMA-delayed write preserves byte lanes");
                bus.dmac()->setDMARequestLine(0, true);
                ticks(bus, 20);
                require(bus.ready(), "later DMA does not restart a completed CGA wait");
            }
        }
    }
    for (unsigned clocks : {0u, 1u, 3u}) {
        bus.reset();
        bus.startAccess(0xb8000, BusStatus::MemoryWrite);
        ticks(bus, clocks);
        bus.reset();
        ticks(bus, 20);
        require(bus.ready() && bus.peek(0xb8000) == 0, "reset cancels an unstarted or active byte wait");
    }
}

static void keyboardController() {
    Bus bus;
    bus.reset();
    auto read = [&](unsigned port) {
        bus.startAccess(port, BusStatus::IoRead, 1);
        return bus.readTransfer(port, 1, BusStatus::IoRead);
    };
    auto write = [&](unsigned port, uint8_t value) {
        bus.startAccess(port, BusStatus::IoWrite, 1);
        bus.writeTransfer(port, value, 1, BusStatus::IoWrite);
        require(read(0x64) & 2, "8042 input is busy after a host write");
        ticks(bus, 128);
        require(!(read(0x64) & 2), "8042 consumed the host write");
    };

    require(!(read(0x64) & 3), "8042 starts with both buffers empty");
    write(0x64, 0xaa);
    require((read(0x64) & 0x0d) == 0x0d && read(0x60) == 0x55, "8042 self-test");
    write(0x64, 0xab);
    require((read(0x64) & 1) && read(0x60) == 0, "keyboard interface self-test");
    write(0x64, 0xc0);
    require((read(0x60) & 0xe0) == 0xa0, "unlocked CGA system in normal mode");

    write(0x64, 0x60);
    write(0x60, 0x45);
    write(0x64, 0x20);
    require(read(0x60) == 0x45, "controller command byte round trip");
    write(0x64, 0xad);
    bus.enqueueScanCode(0x1e);
    ticks(bus, 2);
    require(!(read(0x64) & 1), "disabled keyboard interface holds scan codes");
    write(0x64, 0xae);
    require((bus.pic()->getIRQLines() & 2) && read(0x60) == 0x1e, "scan code asserts IRQ1");
    require(!(bus.pic()->getIRQLines() & 2), "reading keyboard data clears IRQ1");
    write(0x60, 0xff);
    require(read(0x60) == 0xfa, "keyboard acknowledges reset");
    ticks(bus, 1);
    require((bus.pic()->getIRQLines() & 2) && read(0x60) == 0xaa, "keyboard self-test follows ACK");

    auto expectBytes = [&](std::initializer_list<unsigned> bytes) {
        for (const auto byte : bytes) {
            ticks(bus, 1);
            require((read(0x64) & 1) && read(0x60) == byte, "enhanced keyboard output byte");
        }
        ticks(bus, 1);
        require(!(read(0x64) & 1), "enhanced keyboard sequence complete");
    };
    auto tap = [&](SDL_Scancode key) {
        bus.keyEvent(keyboardKey(key), true);
        bus.keyEvent(keyboardKey(key), false);
    };

    write(0x60, 0xf2);
    expectBytes({0xfa, 0xab, 0x41});
    tap(SDL_SCANCODE_RCTRL);
    tap(SDL_SCANCODE_KP_ENTER);
    expectBytes({0xe0, 0x1d, 0xe0, 0x9d, 0xe0, 0x1c, 0xe0, 0x9c});
    tap(SDL_SCANCODE_PRINTSCREEN);
    tap(SDL_SCANCODE_PAUSE);
    expectBytes({0xe0, 0x2a, 0xe0, 0x37, 0xe0, 0xb7, 0xe0, 0xaa,
                 0xe1, 0x1d, 0x45, 0xe1, 0x9d, 0xc5});

    write(0x64, 0x60);
    write(0x60, 0x05); // Disable controller translation.
    write(0x60, 0xf2);
    expectBytes({0xfa, 0xab, 0x83});
    tap(SDL_SCANCODE_UP);
    tap(SDL_SCANCODE_KP_8);
    expectBytes({0xe0, 0x75, 0xe0, 0xf0, 0x75, 0x75, 0xf0, 0x75});
    write(0x60, 0xf0);
    expectBytes({0xfa});
    write(0x60, 0);
    expectBytes({0xfa, 2});
    write(0x60, 0xf0);
    expectBytes({0xfa});
    write(0x60, 1);
    expectBytes({0xfa});
    tap(SDL_SCANCODE_A);
    expectBytes({0x1e, 0x9e});
}

int main() {
    keyboardController();
    {
        Bus bus;
        for (unsigned port : {0x0300u, 0x0301u, 0x0700u, 0xff00u, 0x0080u}) {
            bus.startAccess(port, BusStatus::IoWrite, 1);
            bus.writeTransfer(port, port == 0x0300 ? 0x02 : 0xff, 1, BusStatus::IoWrite);
        }
        require(bus.awardPostCode() == 0x02, "only port 0300h updates the Award POST code");
        bus.reset();
        require(!bus.awardPostCode(), "reset clears the Award POST code");
    }

    cgaByteTiming();
    nativeMemory();
    isaMemory();
    ioPortDecoding();
    picCascade();
    wordIo();
    resetAndDma();
    cgaDmaTiming();
}
