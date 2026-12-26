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

static void writePort(Bus& bus, const uint16_t port, const uint8_t value) {
    bus.startAccess(port, BusStatus::IoWrite);
    bus.write(value);
}

static void enableVideoMemory(Bus& bus) {
    writePort(bus, 0x3c2, 3);    // Color CRTC, memory enabled.
    writePort(bus, 0x3ce, 6);
    writePort(bus, 0x3cf, 0x0d); // 32 KiB window at B8000h.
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
            ticks(bus, 2);
            require(bus.ready(), "split byte completes at T2");
            if (operation == BusStatus::MemoryWrite) { bus.writeTransfer(addr, byte, 1, operation); }
            else {
                const auto expected = bus.peek(addr);
                require(bus.readTransfer(addr, 1, operation) == expected, "split read returns addressed byte");
                require(pins.data == uint16_t(expected << (i == 0 ? 8 : 0)), "split read drives its physical lane");
            }
        }
    }
}

static void waitForNativeMemory(Bus& bus) {
    require(!bus.ready(), "native memory starts with READY low");
    bus.tick();
    require(!bus.ready(), "native memory requires one wait state");
    bus.tick();
    require(bus.ready(), "native memory completes on the third bus clock");
}

static void nativeMemory() {
    Bus bus;
    require(!bus.isRom(0xfffff0), "reset vector is unmapped until firmware is supplied");
    bus.loadBios(std::vector<uint8_t>(8192, 0x90));
    bus.reset();

    for (uint32_t address : {0x100u, 0x102u, 0x9fffeu}) {
        bus.startAccess(address, BusStatus::MemoryWrite, 2);
        bus.driveWriteData(0xa534);
        waitForNativeMemory(bus);
        bus.writeTransfer(address, 0xa534, 2, BusStatus::MemoryWrite);
        require(bus.peek(address) == 0x34 && bus.peek(address + 1) == 0xa5, "native RAM word write");
        bus.startAccess(address, BusStatus::MemoryRead, 2);
        waitForNativeMemory(bus);
        require(bus.ready() && bus.readTransfer(address, 2, BusStatus::MemoryRead) == 0xa534,
            "native RAM word read");
    }

    bus.startAccess(0xfe000, BusStatus::InstructionFetch, 2);
    waitForNativeMemory(bus);
    require(bus.ready() && bus.readTransfer(0xfe000, 2, BusStatus::InstructionFetch) ==
        (bus.peek(0xfe000) | (bus.peek(0xfe001) << 8)), "motherboard ROM fetch bypasses conversion");

    const auto last_rom_byte = bus.peek(0xffffff);

    // An odd ROM byte in an otherwise ordinary RAM page shadows just D15..8.
    bus.memory().mountRom(0x20001, std::array<uint8_t, 1>{0xab});
    bus.startAccess(0x20000, BusStatus::MemoryWrite, 2);
    bus.driveWriteData(0x1234);
    bus.writeTransfer(0x20000, 0x1234, 2, BusStatus::MemoryWrite);
    bus.startAccess(0x20000, BusStatus::InstructionFetch, 2);
    require(bus.readTransfer(0x20000, 2, BusStatus::InstructionFetch) == 0xab34 &&
            bus.memory().readRam(0x20001) == 0, "partial ROM overlay prevents direct word access on either lane");

    splitWord(bus, 0x101, 0x6e2f);
    require(bus.peek(0x101) == 0x2f && bus.peek(0x102) == 0x6e, "unaligned word across two RAM rows");

    splitWord(bus, 0xffffff, 0x5a12);
    require(bus.peek(0) == 0x5a && bus.peek(0xffffff) == last_rom_byte, "24-bit wrap preserves ROM protection");
}

static void isaMemory(VideoAdapter adapter) {
    Bus bus(640, 0, {adapter});
    bus.reset();
    splitWord(bus, 0x9ffff, 0xa534);
    require(bus.peek(0x9ffff) == 0x34 && bus.peek(0xa0000) == 0xff, "video RAM is disabled at reset");
    enableVideoMemory(bus);
    bus.writeMemoryByte(0xb07d0, 0xa5);
    require(bus.peek(0xb07d0) == 0xff, "the color window leaves monochrome memory unmapped");

    for (auto operation : {BusStatus::MemoryRead, BusStatus::MemoryWrite, BusStatus::InstructionFetch,
                           BusStatus::Passive, BusStatus::Halt, BusStatus::InterruptAcknowledge}) {
        for (uint32_t address : {0xb7fffu, 0xb8000u, 0xbffffu, 0xc0000u, 0xfe000u}) {
            bus.startAccess(address, operation);
            ticks(bus, 2);
            require(bus.ready(), "a single video byte needs no extra wait state");
        }
    }

    splitWord(bus, 0xb7fff, 0xa534);
    require(bus.peek(0xb7fff) == 0xff && bus.peek(0xb8000) == 0xa5, "word crosses into video memory");
    splitWord(bus, 0xbffff, 0xa534);
    require(bus.peek(0xbffff) == 0x34 && bus.peek(0xc0000) == 0xff, "word crosses out of video memory");

    for (uint32_t address : {0xb8000u, 0xbbffeu, 0xbc000u, 0xbfffeu}) {
        bus.startAccess(address, BusStatus::MemoryWrite, 2);
        bus.driveWriteData(0xa534);
        require(!bus.ready(), "ISA word holds READY at T1");
        bus.tick();
        require(!bus.ready(), "ISA word holds READY at T2");
        bus.tick();
        require(!bus.ready() && bus.peek(address) == 0x34 && bus.peek(address + 1) != 0xa5,
                "first ISA memory byte commits alone while the CPU waits");
        ticks(bus, 3);
        require(!bus.ready() && bus.peek(address + 1) != 0xa5, "high byte waits for its own data phase");
        bus.tick();
        require(bus.ready() && bus.peek(address + 1) == 0xa5, "READY rises after the high memory byte");
        bus.writeTransfer(address, 0xa534, 2, BusStatus::MemoryWrite);

        bus.startAccess(address, BusStatus::MemoryRead, 2);
        ticks(bus, 2);
        require(!bus.ready(), "ISA word read holds READY after its low byte");
        ticks(bus, 4);
        require(bus.ready() && bus.readTransfer(address, 2, BusStatus::MemoryRead) == 0xa534,
                "ISA memory assembles both bytes");
    }

    bus.startAccess(0xb8000, BusStatus::MemoryWrite);
    ticks(bus, 2);
    bus.writeTransfer(0xb8000, 0x78, 1, BusStatus::MemoryWrite);
    require(bus.peek(0xbc000) == 0x34 && bus.peek(0xb8001) == 0xa5, "video byte writes leave other offsets alone");
    bus.startAccess(0xb8000, BusStatus::InstructionFetch, 2);
    ticks(bus, 2);
    bus.writeMemoryByte(0xb8000, 0x99);
    bus.writeMemoryByte(0xb8001, 0x56);
    ticks(bus, 4);
    require(bus.ready() && bus.readTransfer(0xb8000, 2, BusStatus::InstructionFetch) == 0x5678,
            "video fetch latches each byte on its separate data phase");
    bus.writeMemoryByte(0xb8001, 0xee);
    require(bus.readTransfer(0xb8000, 2, BusStatus::InstructionFetch) == 0x5678,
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

    write(0x046e, 0xaa);
    ticks(bus, bus.clock().busHz() / 1'000'000 * 27);
    require((read(0x0064) & 1) && read(0x046a) == 0x55, "8042 status and data mirrors share the output buffer");

    write(0x046f, 3);
    require((read(0x0061) & 3) == 3, "odd keyboard-bank ports select system port B");

    write(0x07d4, 0x0f);
    write(0x03d5, 0x52);
    require(read(0x07d5) == 0x52 && read(0x03b5) == 0xff, "color CRTC decodes ten address bits");
    write(0x03c2, 0);
    require(read(0x03b5) == 0x52 && read(0x03d5) == 0xff, "misc output selects the monochrome CRTC");
    require(read(0x03f4) != 0xff && read(0x03e4) == 0xff && read(0x03fc) == 0 &&
            read(0x07f4) == 0xff, "the primary diskette range ends before COM1 modem control");
}

static void initPicCascade(Bus& bus, uint8_t secondary_mask) {
    writePort(bus, 0x20, 0x11);
    writePort(bus, 0xa0, 0x11);
    writePort(bus, 0x21, 0x08);
    writePort(bus, 0xa1, 0x70);
    writePort(bus, 0x21, 4);
    writePort(bus, 0xa1, 2);
    writePort(bus, 0x21, 1);
    writePort(bus, 0xa1, 1);
    writePort(bus, 0x21, 0xfb); // Enable the cascade on primary IRQ2.
    writePort(bus, 0xa1, secondary_mask);
}

static uint8_t acknowledge(Bus& bus) {
    bus.startAccess(0, BusStatus::InterruptAcknowledge);
    bus.read();
    return bus.read();
}

static void videoInterrupt(VideoAdapter adapter) {
    Bus bus(640, 0, {adapter});
    bus.reset();
    initPicCascade(bus, 0xfd); // Unmask IRQ9.
    writePort(bus, 0x3d4, 0x11);
    writePort(bus, 0x3d5, 0x14);
    writePort(bus, 0x3d4, 6);
    writePort(bus, 0x3d5, 8);
    writePort(bus, 0x3d4, 7);
    writePort(bus, 0x3d5, 0);
    writePort(bus, 0x3d4, 0x10);
    writePort(bus, 0x3d5, 1); // Retrace starts on scanline 1 and ends on scanline 4.
    const auto& status = bus.vga().crtcStatus();
    for (unsigned i = 0; i < 1024 && !status.vsync; ++i) {
        bus.tick();
    }
    require(status.vsync && !bus.interruptPending(), "retrace starts before the monitor sync event");
    for (unsigned i = 0; i < 4096 && !status.begin_vsync; ++i) {
        bus.tick();
    }
    require(status.begin_vsync && !status.vsync, "monitor sync follows the programmed retrace pulse");
    if (adapter == VideoAdapter::EGA) {
        require(bus.interruptPending() && acknowledge(bus) == 0x71, "EGA retrace reaches IRQ9 on the AT");
        writePort(bus, 0x3d4, 0x11);
        writePort(bus, 0x3d5, 4);
        require(!bus.vga().interruptPending(), "CRTC write clears the video interrupt");
    } else {
        require(!bus.interruptPending(), "VGA does not raise the EGA retrace interrupt");
    }
}

static void picCascade() {
    Bus bus;
    bus.reset();
    initPicCascade(bus, 0xf7); // Enable IRQ11 and mask IRQ12.

    bus.setIRQLine(12, true);
    require(!bus.interruptPending(), "masked IRQ12 leaves the cascade low");

    bus.setIRQLine(11, true);
    require(bus.interruptPending() && acknowledge(bus) == 0x73, "IRQ11 immediately supplies its secondary vector");

    bus.setIRQLine(11, false);
    writePort(bus, 0xa1, 0xe7);
    require(!bus.interruptPending(), "IRQ12 waits while IRQ11 is in service");

    writePort(bus, 0xa0, 0x20);
    require((bus.getIRQLines() & 4) && !bus.interruptPending(), "secondary EOI raises IRQ2 for pending IRQ12");

    writePort(bus, 0x20, 0x20);
    require(bus.interruptPending() && acknowledge(bus) == 0x74, "primary EOI admits the next cascaded interrupt");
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
    ticks(bus, 6);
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
    ticks(bus, 4);
    require(!bus.ready(), "first I/O cycle includes a wait state");

    bus.tick();
    // Change address after its low byte was read; preserve the byte pointer.
    bus.dmac()->write(0, 0xab);
    bus.dmac()->write(0, 0xcd);
    ticks(bus, 6);
    require(!bus.ready(), "READY remains low between I/O reads");

    bus.tick();
    require(bus.ready() && bus.readTransfer(0, 2, BusStatus::IoRead) == 0x7812,
        "I/O word read latches low address and high count at separate times");

    bus.dmac()->write(1, 0xff);
    bus.dmac()->write(1, 0xee);
    require(bus.readTransfer(0, 2, BusStatus::IoRead) == 0x7812, "I/O completion does not reread ports");

    bus.startAccess(0x10082, BusStatus::IoWrite, 2);
    bus.driveWriteData(0x9876);
    ticks(bus, 12);
    require(bus.ready(), "word I/O write completes with stable CPU data");

    bus.writeTransfer(0x10082, 0x9876, 2, BusStatus::IoWrite);
    bus.startAccess(0x10082, BusStatus::IoRead, 2);
    ticks(bus, 12);
    require(bus.readTransfer(0x10082, 2, BusStatus::IoRead) == 0x9876, "I/O addresses wrap at 16 bits");

    bus.startAccess(0x83, BusStatus::IoRead, 1);
    require(bus.readTransfer(0x83, 1, BusStatus::IoRead) == 0x98 && bus.dataBus().data == 0x9800,
            "odd I/O byte travels on D15..8");
}

static void enableDmaChannelZero(Bus& bus) {
    bus.secondaryDmac()->write(0x0b, 0xc0); // Channel 4 cascades the primary controller.
    bus.secondaryDmac()->write(0x0a, 0);
    bus.dmac()->write(0x0a, 0);
}

static uint8_t readPort(Bus& bus, const uint16_t port) {
    bus.startAccess(port, BusStatus::IoRead);
    return bus.read();
}

static void writeDmaRegister(Bus& bus, const uint16_t port, const uint16_t value) {
    writePort(bus, port, static_cast<uint8_t>(value));
    writePort(bus, port, static_cast<uint8_t>(value >> 8));
}

static void systemControlPortB() {
    Bus bus;
    bus.reset();
    const auto status = readPort(bus, 0x61) & 0xf0;
    writePort(bus, 0x61, 0xff);
    require(readPort(bus, 0x61) == (status | 0x0f), "port 61h only latches the four control bits");
    writePort(bus, 0x046f, 0);
    require(readPort(bus, 0x61) == status, "clearing port B through a mirror preserves hardware status");

    writePort(bus, 0x43, 0xb0); // Channel 2, mode 0, low and high count bytes.
    writePort(bus, 0x42, 4);
    writePort(bus, 0x42, 0);
    writePort(bus, 0x61, 2); // Enable the speaker with the timer gate closed.
    ticks(bus, 48);
    require(!(readPort(bus, 0x61) & 0x20) && !bus.speakerLevel(), "channel 2 waits for the port B gate");
    writePort(bus, 0x61, 3);
    ticks(bus, 48);
    require((readPort(bus, 0x61) & 0x20) && bus.speakerLevel(), "PIT OUT2 drives bit 5 and the enabled speaker");
    writePort(bus, 0x61, 1);
    require((readPort(bus, 0x61) & 0x20) && !bus.speakerLevel(), "muting the speaker leaves OUT2 readable");
}

static void dmaPageRegisters() {
    Bus bus;
    bus.reset();
    for (uint16_t slot = 0; slot < 16; ++slot) {
        writePort(bus, 0x80 + slot, static_cast<uint8_t>(0xa0 + slot));
    }

    writePort(bus, 0xda, 0); // Secondary controller master clear.
    writePort(bus, 0x0d, 0); // Primary controller master clear.
    for (uint16_t slot = 0; slot < 16; ++slot) {
        require(readPort(bus, 0x0490 + slot) == 0xa0 + slot, "each DMA page slot retains its own byte");
        writePort(bus, 0x0180 + slot, 0);
        writePort(bus, 0x0280 + slot, 0);
        require(readPort(bus, 0x80 + slot) == 0xa0 + slot, "A8 or A9 high deselects the DMA pages");
        writePort(bus, 0xfc90 + slot, static_cast<uint8_t>(0x5f - slot));
        require(readPort(bus, 0x80 + slot) == 0x5f - slot, "page register mirrors share storage");
    }
    require(bus.postCode() == 0xa0, "only a write to exact port 80h also updates the POST card");
}

static void wordDma() {
    struct Adapter : Bus::WordDmaDevice {
        uint16_t next_word = 0x1234;
        std::vector<uint16_t> received;
        unsigned completions = 0;

        uint16_t readDmaWord() override { return next_word++; }
        void writeDmaWord(const uint16_t word) override { received.push_back(word); }
        void dmaTerminalCount() override { ++completions; }
    } adapter;

    Bus bus;
    bus.reset();
    bus.attachWordDmaDevice(5, &adapter);
    bus.attachWordDmaDevice(6, &adapter);
    bus.attachWordDmaDevice(7, &adapter);

    // The controllers have independent low/high byte pointers.
    writePort(bus, 0x00, 0x78);
    writePort(bus, 0x04c4, 0xff);
    writePort(bus, 0x00, 0x56);
    writePort(bus, 0xc4, 0xff);
    require(bus.dmac()->getAddress(0) == 0x5678 && bus.secondaryDmac()->getAddress(1) == 0xffff,
            "interleaved primary and secondary address writes retain both bytes");
    require(readPort(bus, 0x01c4) == 0xff, "A8 deselects the secondary controller");

    writeDmaRegister(bus, 0xc6, 1); // Two words starting at the last word of the page.
    writePort(bus, 0x049b, 0x23);
    require(readPort(bus, 0x8b) == 0x23, "channel 5 page register mirrors on the planar");
    writePort(bus, 0xd6, 0x45); // Single transfer, device to memory.
    bus.setDMARequestLine(5, true);
    ticks(bus, 30);
    require(adapter.next_word == 0x1234 && (readPort(bus, 0xd0) & 0x20), "masked DREQ5 waits for service");
    writePort(bus, 0xd4, 1);
    ticks(bus, 40);
    require(bus.peek(0x23fffe) == 0x34 && bus.peek(0x23ffff) == 0x12 &&
            bus.peek(0x220000) == 0x35 && bus.peek(0x220001) == 0x12, "word DMA wraps inside its 128 KiB page");
    require(adapter.completions == 1 && adapter.next_word == 0x1236, "terminal count masks a held request");
    require(readPort(bus, 0xd0) == 0x22 && readPort(bus, 0xd0) == 0x20, "status read clears TC and retains DREQ");
    bus.setDMARequestLine(5, false);

    writePort(bus, 0x89, 0x22);
    writeDmaRegister(bus, 0xc8, 0);
    writeDmaRegister(bus, 0xca, 1);
    writePort(bus, 0xd6, 0xaa); // Channel 6, block read with decrement.
    writePort(bus, 0xd2, 6); // Software request for local channel 2.
    writePort(bus, 0xd4, 2);
    ticks(bus, 40);
    require(adapter.received == std::vector<uint16_t>{0x1235, 0x1234} && adapter.completions == 2,
            "channel 6 reads little-endian words in descending address order");

    writePort(bus, 0x8a, 0x55);
    writeDmaRegister(bus, 0xcc, 2);
    writeDmaRegister(bus, 0xce, 0);
    writePort(bus, 0xd6, 0x57); // Channel 7, single write with auto-initialize.
    writePort(bus, 0xd4, 3);
    writePort(bus, 0xd2, 7);
    ticks(bus, 30);
    require(bus.peek(0x540004) == 0x36 && bus.peek(0x540005) == 0x12 &&
            bus.secondaryDmac()->getAddress(3) == 2 && adapter.completions == 3,
            "channel 7 ignores page bit zero and reloads its word address at terminal count");
}

static void floppyMediaDetection() {
    Bus bus;
    bus.reset();
    const auto command = [&](std::initializer_list<uint8_t> bytes) {
        for (const auto byte : bytes) {
            writePort(bus, 0x3f5, byte);
        }
    };
    const auto readId = [&](uint8_t drive = 0) {
        command({0x4a, drive});
        require(bus.fdc()->pollIrq(), "READ ID signals IRQ6 when its result is ready");
        std::array<uint8_t, 7> result{};
        for (auto& byte : result) {
            byte = readPort(bus, 0x3f5);
        }
        require(!bus.fdc()->pollIrq(), "reading the result acknowledges IRQ6");
        return result;
    };

    require(bus.fdc()->loadDisk(0, std::vector<uint8_t>(360 * 1024)), "mount 360 KB disk");
    writePort(bus, 0x3f2, 0x18);
    writePort(bus, 0x3f2, 0x1c);
    for (unsigned i = 0; i < 22; ++i) {
        bus.fdc()->tick();
    }
    for (unsigned drive = 0; drive < 4; ++drive) {
        command({0x08});
        require(readPort(bus, 0x3f5) == (0xc0 | drive) && readPort(bus, 0x3f5) == 0,
                "reset reports each drive once");
    }
    command({0x08});
    require(readPort(bus, 0x3f5) == 0x80 && !(readPort(bus, 0x3f4) & 0x40),
            "Sense Interrupt with no pending completion has one result byte");

    writePort(bus, 0x3f4, OPC_CHECK_STATUS);
    writePort(bus, 0x3f4, 0);
    require(readPort(bus, 0x3f4) & MSR_DIO, "reading 3F4h reports the 765 result phase");
    require(readPort(bus, 0x3f5) == (ST3_TRACK0 | ST3_READY),
            "the 765 accepts both command and parameter bytes at 3F4h");

    writePort(bus, 0x3f7, 0);
    require(readId()[1] == 1, "500 kbit/s cannot read a 360 KB disk in the AT drive");
    writePort(bus, 0x3f7, 1);
    require(readPort(bus, 0x3f7) & 0x80, "writing the data rate preserves disk change");
    command({0x0f, 0, 4});
    bus.fdc()->tick();
    require(bus.fdc()->pollIrq(), "seek signals IRQ6");
    command({0x08});
    require(readPort(bus, 0x3f5) == 0x20 && readPort(bus, 0x3f5) == 4,
            "Sense Interrupt returns seek end and physical cylinder");
    require(!(readPort(bus, 0x3f7) & 0x80), "stepping a mounted disk clears disk change");
    const auto id = readId();
    require(id[0] == 0 && id[3] == 2, "300 kbit/s reads disk cylinder 2 at physical cylinder 4");

    command({0x07, 0});
    command({0x08});
    require(readPort(bus, 0x3f5) == 0x20 && readPort(bus, 0x3f5) == 0,
            "recalibration reports seek end at cylinder zero");
    const std::vector<uint8_t> image720(720 * 1024);
    require(!bus.fdc()->loadDisk(0, image720) && bus.fdc()->hasDisk(0),
            "5.25-inch drive rejects 3.5-inch media without ejecting");
    require(bus.fdc()->loadDisk(1, image720, true), "mount 720 KB disk in B");
    require(!(readPort(bus, 0x3f7) & 0x80), "loading B does not change A");
    writePort(bus, 0x3f2, 0x3d);
    require(readPort(bus, 0x3f7) & 0x80, "drive B has its own change line");
    writePort(bus, 0x3f7, 2);
    require(readId(1)[0] == 1, "250 kbit/s reads double-density 3.5-inch media in B");
    command({0x0f, 1, 5});
    bus.fdc()->tick();
    command({0x08});
    require(readPort(bus, 0x3f5) == 0x21 && readPort(bus, 0x3f5) == 5 && readId(1)[3] == 5,
            "B advances by one track per step");
    require(!(readPort(bus, 0x3f7) & 0x80), "B clears its own change line");
    writePort(bus, 0x3f7, 3);
    require(readId(1)[1] == 1, "reserved AT rate cannot read a sector ID");
    writePort(bus, 0x3f2, 0x3c);
    writePort(bus, 0x3f7, 1);
    require(readId()[3] == 0, "switching drives preserves the head position of A");
    bus.fdc()->ejectDisk(0);
    require(readPort(bus, 0x3f7) & 0x80, "ejecting a disk asserts disk change");
    require(bus.fdc()->isWriteProtected(1), "ejecting A preserves B");

    FDC dd({FloppyDriveType::K360, FloppyDriveType::K720});
    require(dd.loadDisk(0, std::vector<uint8_t>(360 * 1024)) && dd.loadDisk(1, image720), "DD drives accept DD disks");
    require(!dd.loadDisk(0, std::vector<uint8_t>(1200 * 1024)) &&
            !dd.loadDisk(1, std::vector<uint8_t>(1440 * 1024)), "DD drives reject HD disks");
    dd.writeIO(PORT_DOR, 0x1c);
    dd.writeIO(PORT_CCR, 2);
    for (uint8_t data : {0x0f, 0, 3}) { dd.writeIO(PORT_DATA, data); }
    dd.tick();
    dd.writeIO(PORT_DATA, 0x08);
    dd.readIO(PORT_DATA);
    dd.readIO(PORT_DATA);
    dd.writeIO(PORT_DATA, 0x4a);
    dd.writeIO(PORT_DATA, 0);
    require(dd.readIO(PORT_DATA) == 0 && dd.readIO(PORT_DATA) == 0 &&
            dd.readIO(PORT_DATA) == 0 && dd.readIO(PORT_DATA) == 3, "360 KB drive single-steps at 250 kbit/s");
}

static void floppyDmaCascade() {
    Bus bus;
    bus.reset();
    std::vector<uint8_t> disk(360 * 1024);
    disk[0] = 0x36;
    disk[511] = 0xa5;
    require(bus.fdc()->loadDisk(0, disk), "mount DMA test disk");

    writePort(bus, 0x81, 0x12);
    writeDmaRegister(bus, 0x04, 0xff00);
    writeDmaRegister(bus, 0x05, 511);
    writePort(bus, 0x0b, 0x46); // Floppy to memory on channel 2.
    writePort(bus, 0x0a, 2);
    writePort(bus, 0x3f2, 0x1c);
    writePort(bus, 0x3f7, 1); // 360 KB disk in the AT's 1.2 MB drive.
    for (const uint8_t byte : {0x46, 0, 0, 0, 1, 2, 1, 0x1b, 0xff}) {
        writePort(bus, 0x3f5, byte);
    }

    ticks(bus, 40);
    require((readPort(bus, 0xd0) & 0x10) && bus.dmac()->getAddress(2) == 0xff00,
            "primary HRQ reaches masked channel 4 without consuming floppy data");
    require(bus.fdc()->loadDisk(1, std::vector<uint8_t>(1440 * 1024), true), "mount B while A awaits DMA");
    writePort(bus, 0x3f2, 0x3d); // Select B but leave both motors running.
    writePort(bus, 0xd6, 0xc0);
    writePort(bus, 0xd4, 0);
    writePort(bus, 0xd2, 5);
    writePort(bus, 0xd4, 1); // Channel 5 competes with the cascade at fixed priority.
    ticks(bus, 30);
    require(bus.dmac()->getAddress(2) != 0xff00 && bus.secondaryDmac()->getAddress(1) == 0,
            "channel 4 grants the pending floppy request ahead of channel 5");
    ticks(bus, 9000);
    require(bus.secondaryDmac()->getAddress(1) == 1, "word channel proceeds after the primary releases HRQ");
    require(bus.peek(0x12ff00) == 0x36 && bus.peek(0x1200ff) == 0xa5 && bus.peek(0x2ff00) == 0,
            "DMA remains on A and wraps within its 24-bit address page when B is selected");
    require((readPort(bus, 0x08) & 4) && (bus.getIRQLines() & 0x40), "floppy receives terminal count and raises IRQ6");
    require(bus.secondaryDmac()->getAddress(0) == 0 && !(readPort(bus, 0xd0) & 0x11),
            "cascade acknowledges the primary without advancing channel 4 or setting its terminal count");
}

static void refreshWithDmaMasked() {
    Bus bus;
    bus.reset();
    writePort(bus, 0x43, 0x54); // PIT channel 1, low byte, rate generator.
    writePort(bus, 0x41, 18);
    writePort(bus, 0x8f, 0xab);
    const auto initial = readPort(bus, 0x61) & 0x10;
    unsigned rows = 0;
    for (unsigned clock = 0; clock < bus.clock().busHz() / 200 && rows < 257; ++clock) {
        bus.tick();
        if (bus.getBusOperation() == BusStatus::MemoryRead) {
            require(bus.getDMAAddress() == (0xab0000u | (rows & 0xff)),
                    "refresh uses port 8Fh and wraps its row counter within the page");
            ++rows;
        }
    }
    require(rows == 257, "PIT channel 1 issues refresh cycles with both DMA controllers masked");
    for (unsigned poll = 0; poll < 25; ++poll) {
        ticks(bus, 8); // Allow the port read to finish before issuing another.
        if ((readPort(bus, 0x61) & 0x10) != initial) {
            require(bus.dmac()->getRequestLines() == 0 && bus.dmac()->getAddress(0) == 0,
                    "refresh leaves ISA channel 0 available");
            return;
        }
    }
    require(false, "AT refresh toggles port 61h even when both DMA controllers are masked");
}

static void resetAndDma() {
    Bus bus;
    bus.reset();
    enableVideoMemory(bus);
    bus.startAccess(0xb8000, BusStatus::MemoryWrite, 2);
    bus.driveWriteData(0x5634);
    ticks(bus, 2);
    require(bus.peek(0xb8000) == 0x34 && !bus.ready(), "reset test reaches partially converted word");
    bus.reset();
    enableVideoMemory(bus);
    ticks(bus, 12);
    require(bus.ready() && bus.peek(0xb8001) == 0, "reset cancels pending high-byte write");

    constexpr unsigned word_clock = 6;
    enableDmaChannelZero(bus);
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
    bus.setDMARequestLine(0, false);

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

static void keyboardController(AtCrystal crystal) {
    Bus bus(Memory::kMaxConventionalKiB, Memory::kMaxExtendedKiB, {}, {}, kDefaultFloppyDrives, crystal);
    bus.reset();
    auto read = [&](unsigned port) {
        bus.startAccess(port, BusStatus::IoRead, 1);
        return bus.readTransfer(port, 1, BusStatus::IoRead);
    };
    auto write = [&](unsigned port, uint8_t value) {
        bus.startAccess(port, BusStatus::IoWrite, 1);
        bus.writeTransfer(port, value, 1, BusStatus::IoWrite);
        require(read(0x64) & 2, "8042 input is busy after a host write");
        ticks(bus, bus.clock().busHz() / 1'000'000 * 27);
        require(!(read(0x64) & 2), "8042 consumed the host write");
    };

    require(!(read(0x64) & 3), "8042 starts with both buffers empty");
    write(0x64, 0xaa);
    require((read(0x64) & 0x0d) == 0x0d && read(0x60) == 0x55, "8042 self-test");
    write(0x64, 0xab);
    require((read(0x64) & 1) && read(0x60) == 0, "keyboard interface self-test");
    write(0x64, 0xc0);
    require((read(0x60) & 0xe0) == 0xa0, "unlocked system with color display in normal mode");

    // Award switches A20 repeatedly before issuing the keyboard reset command.
    bus.writeMemoryByte(0x200, 0x12);
    bus.writeMemoryByte(0x100200, 0x34);
    for (const uint8_t pins : {0xdd, 0xdf, 0xdd, 0xdf}) {
        write(0x64, 0xd1);
        write(0x60, pins);
        require(!(read(0x64) & 1), "an output-port write produces no keyboard reply");
        write(0x64, 0xd0);
        require((read(0x60) & 0xcf) == (pins & 0xcf), "D0h reads back the programmed output pins");
        const bool a20 = (pins & 2) != 0;
        bus.startAccess(0x100200, BusStatus::InstructionFetch);
        require(bus.readTransfer(0x100200, 1, BusStatus::InstructionFetch) == (a20 ? 0x34 : 0x12),
                "the A20 gate selects the physical address on a CPU fetch");
        bus.startAccess(0x300200, BusStatus::MemoryWrite);
        bus.writeTransfer(0x300200, pins, 1, BusStatus::MemoryWrite);
        require(bus.peek(a20 ? 0x300200 : 0x200200) == pins, "gating A20 preserves higher address bits");
    }

    write(0x64, 0x60);
    write(0x60, 0x45);
    write(0x64, 0x20);
    require(read(0x60) == 0x45, "controller command byte round trip");

    write(0x64, 0xad);
    const unsigned frame = 880 * (bus.clock().busHz() / 1'000'000); // 11 bits at 12.5 kHz
    bus.enqueueScanCode(0x1e);
    ticks(bus, frame);
    require(!(read(0x64) & 1), "disabled keyboard interface holds scan codes");

    write(0x64, 0xae);
    require(!(read(0x64) & 1), "enabling the keyboard starts a serial transfer");
    ticks(bus, frame);
    require((bus.pic()->getIRQLines() & 2) && read(0x60) == 0x1e, "scan code asserts IRQ1");
    require(!(bus.pic()->getIRQLines() & 2), "reading keyboard data clears IRQ1");

    write(0x60, 0xff);
    require(read(0x60) == 0xfa, "keyboard acknowledges reset");
    ticks(bus, 1);
    require((bus.pic()->getIRQLines() & 2) && read(0x60) == 0xaa, "keyboard self-test follows ACK");

    auto expectBytes = [&](std::initializer_list<unsigned> bytes) {
        for (const auto byte : bytes) {
            // A translated break consumes two keyboard frames. Controller
            // replies can already be available when the command completes.
            for (unsigned i = 0; i < 2 * frame && !(read(0x64) & 1); ++i) {
                bus.tick();
            }

            require((read(0x64) & 1) && read(0x60) == byte, "enhanced keyboard output byte");
        }

        ticks(bus, 2 * frame);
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

    std::array<bool, SDL_SCANCODE_COUNT> held{};
    sendKeyCombination(bus, held, {SDL_SCANCODE_LCTRL, SDL_SCANCODE_LALT, SDL_SCANCODE_ESCAPE});
    expectBytes({0x1d, 0x38, 0x01, 0x81, 0xb8, 0x9d});

    sendKeyCombination(bus, held, {SDL_SCANCODE_LCTRL, SDL_SCANCODE_LALT, SDL_SCANCODE_DELETE});
    expectBytes({0x1d, 0x38, 0xe0, 0x53, 0xe0, 0xd3, 0xb8, 0x9d});

    sendKeyCombination(bus, held, {SDL_SCANCODE_LCTRL, SDL_SCANCODE_PAUSE});
    expectBytes({0x1d, 0xe0, 0x46, 0xe0, 0xc6, 0x9d});

    sendKeyCombination(bus, held, {SDL_SCANCODE_PAUSE});
    expectBytes({0xe1, 0x1d, 0x45, 0xe1, 0x9d, 0xc5});

    sendKeyCombination(bus, held, {SDL_SCANCODE_PRINTSCREEN});
    expectBytes({0xe0, 0x2a, 0xe0, 0x37, 0xe0, 0xb7, 0xe0, 0xaa});

    sendKeyCombination(bus, held, {SDL_SCANCODE_LALT, SDL_SCANCODE_PRINTSCREEN});
    expectBytes({0x38, 0x54, 0xd4, 0xb8});

    sendKeyCombination(bus, held, {SDL_SCANCODE_LALT, SDL_SCANCODE_TAB});

    // Windows 3.1's DOS prompt hooks IRQ1 and reads port 60h before
    // chaining to the BIOS, which reads the same scan code a second time.
    unsigned elapsed = 0;
    for (const auto byte : {0x38, 0x0f, 0x8f, 0xb8}) {
        ticks(bus, (byte & 0x80 ? 2 : 1) * frame - elapsed - 1);
        require(!(read(0x64) & 1), "no output until the scan code has arrived");

        bus.tick();
        require((read(0x64) & 1) && (bus.pic()->getIRQLines() & 2), "each scan code asserts IRQ1");

        ticks(bus, frame);
        require(read(0x60) == byte, "IRQ1 hook reads the expected Alt+Tab byte");

        elapsed = frame / 8;
        ticks(bus, elapsed);
        require(!(read(0x64) & 1) && !(bus.pic()->getIRQLines() & 2), "hook clears OBF and IRQ1");
        require(read(0x60) == byte, "chained BIOS handler sees the same latched byte");
    }

    sendKeyCombination(bus, held, {SDL_SCANCODE_LCTRL, SDL_SCANCODE_ESCAPE});
    expectBytes({0x1d, 0x01, 0x81, 0x9d});

    held[SDL_SCANCODE_LCTRL] = true;
    bus.keyEvent(keyboardKey(SDL_SCANCODE_LCTRL), true);
    expectBytes({0x1d});
    sendKeyCombination(bus, held, {SDL_SCANCODE_LCTRL, SDL_SCANCODE_PAUSE});
    expectBytes({0xe0, 0x46, 0xe0, 0xc6});
    held[SDL_SCANCODE_LCTRL] = false;
    bus.keyEvent(keyboardKey(SDL_SCANCODE_LCTRL), false);
    expectBytes({0x9d});

    // SDL released Shift before focus loss, leaving a regular key and right Alt down.
    for (auto key : {SDL_SCANCODE_LSHIFT, SDL_SCANCODE_RALT, SDL_SCANCODE_A}) {
        held[key] = true;
        bus.keyEvent(keyboardKey(key), true);
    }

    held[SDL_SCANCODE_LSHIFT] = false;
    bus.keyEvent(keyboardKey(SDL_SCANCODE_LSHIFT), false);
    releaseHeldKeys(bus, held);
    require(held == decltype(held){}, "focus loss clears guest key tracking");
    releaseHeldKeys(bus, held);
    expectBytes({0x2a, 0xe0, 0x38, 0x1e, 0xaa, 0x9e, 0xe0, 0xb8});

    // Simulate Alt being stuck in the guest after the frontend lost track of it.
    bus.keyEvent(keyboardKey(SDL_SCANCODE_LALT), true);
    for (auto key : {SDL_SCANCODE_RCTRL, SDL_SCANCODE_LSHIFT, SDL_SCANCODE_A, SDL_SCANCODE_UP}) {
        held[key] = true;
        bus.keyEvent(keyboardKey(key), true);
    }

    expectBytes({0x38, 0xe0, 0x1d, 0x2a, 0x1e, 0xe0, 0x48});
    resetGuestKeyboard(bus, held);
    require(held == decltype(held){}, "Reset Keyboard clears frontend key tracking");
    expectBytes({0x9e, 0xe0, 0xc8, 0xaa, 0xb6, 0x9d, 0xe0, 0x9d, 0xb8, 0xe0, 0xb8});

    ticks(bus, bus.clock().busHz() / 2);
    require(!(read(0x64) & 1), "Reset Keyboard stops typematic repeat");

    tap(SDL_SCANCODE_PRINTSCREEN);
    expectBytes({0xe0, 0x2a, 0xe0, 0x37, 0xe0, 0xb7, 0xe0, 0xaa});

    write(0x64, 0x60);
    write(0x60, 0x05); // Disable controller translation.
    resetGuestKeyboard(bus, held);
    expectBytes({0xf0, 0x12, 0xf0, 0x59, 0xf0, 0x14, 0xe0, 0xf0, 0x14, 0xf0, 0x11, 0xe0, 0xf0, 0x11});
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

static void ioReadyWaitStates() {
    for (const auto crystal : {AtCrystal::MHz12, AtCrystal::MHz16}) {
        Bus bus(640, 0, {}, {}, kDefaultFloppyDrives, crystal);
        bus.reset();

        for (const uint16_t port : {0x0043, 0x0061, 0x046f, 0x01f1}) {
            for (const auto operation : {BusStatus::IoRead, BusStatus::IoWrite}) {
                bus.startAccess(port, operation);

                for (unsigned elapsed = 0; elapsed < 5; ++elapsed) {
                    require(!bus.ready(), "8-bit I/O holds READY through four wait states");
                    bus.tick();
                }

                require(bus.ready(), "8-bit I/O completes on the sixth bus clock");
            }
        }

        for (const auto operation : {BusStatus::IoRead, BusStatus::IoWrite}) {
            bus.startAccess(IdeController::kDataPort, operation, 2);
            require(!bus.ready(), "IDE data starts with READY low");

            bus.tick();
            require(!bus.ready(), "IDE data requires one wait state");

            bus.tick();
            require(bus.ready(), "native IDE data completes on the third bus clock");
        }
    }
}

static void postCard() {
    Bus bus;
    bus.reset();
    writePort(bus, 0x0080, 0x00);
    require(bus.postCode() == 0, "port 80h latches even a zero checkpoint");

    writePort(bus, 0x0080, 0x13);

    for (const uint16_t port : {0x0081, 0x0090, 0x0300, 0x0480}) {
        writePort(bus, port, 0xff);
    }

    readPort(bus, 0x0080);
    require(bus.postCode() == 0x13, "the POST card retains its checkpoint across reads and unrelated writes");

    bus.reset();
    require(!bus.postCode(), "reset clears the POST card");
}

int main() {
    keyboardController(AtCrystal::MHz12);
    keyboardController(AtCrystal::MHz16);
    systemControlPortB();
    ioReadyWaitStates();
    postCard();

    nativeMemory();
    isaMemory(VideoAdapter::EGA);
    isaMemory(VideoAdapter::VGA);
    ioPortDecoding();
    picCascade();
    videoInterrupt(VideoAdapter::EGA);
    videoInterrupt(VideoAdapter::VGA);
    wordIo();
    dmaPageRegisters();
    resetAndDma();
    wordDma();
    floppyMediaDetection();
    floppyDmaCascade();
    refreshWithDmaMasked();
}
