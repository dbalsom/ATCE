// SPDX-License-Identifier: MIT
// Copyright (C) 2026-2027 Daniel Balsom
#include "../src/core/Machine.h"
#include <stdexcept>
#include <algorithm>

static void check(bool value, const char* message) { if (!value) { throw std::runtime_error(message); } }

static void testClocks(AtCrystal crystal, unsigned cpu_hz) {
    MachineConfig config;
    config.at_crystal = crystal;
    Machine machine({}, config);
    auto& bus = *machine.getBus();
    constexpr uint8_t halt[16] = {0xf4};
    bus.loadBios(halt);
    machine.run();
    machine.run_for(1);
    check(machine.cycleCount() == 0 && bus.clock().cycles() == 0, "half a CLK carries to the next call");
    machine.run_for(1);
    check(machine.cycleCount() == 1 && bus.clock().cycles() == 1, "two crystal ticks advance CPU and bus once");

    for (uint64_t cycle = 2; cycle <= 1000; ++cycle) {
        machine.runCycles(1);
        const uint64_t elapsed = cycle * 14'318'180;
        const auto osc_ticks = elapsed / cpu_hz;
        check(bus.clock().oscHigh() == (elapsed % cpu_hz < cpu_hz / 2), "OSC pin follows the independent crystal");
        check(bus.vga().ticks() == osc_ticks, "video sees every OSC edge");
        check(bus.pit()->getTicks() == osc_ticks / 12 && (bus.pitBits() & 1) == (osc_ticks % 12 >= 6),
              "PIT clock is OSC divided by twelve");
    }
    machine.run_for(2 * (cpu_hz - 1000) - 1);
    bus.rtc().select(0x0c);
    check(!(bus.rtc().read() & 0x10), "RTC has not updated before one second");
    machine.run_for(1);
    check(machine.cycleCount() == cpu_hz && bus.clock().cycles() == cpu_hz, "one second at the selected speed");
    check(bus.vga().ticks() == 14'318'180 && machine.getElapsedPitTicks(true) == 1'193'181,
          "one second of OSC and speaker timing at either AT speed");
    check(bus.serial().port(0).clock() == 1'843'200 && (bus.rtc().read() & 0x10),
          "UART and RTC keep their independent clock rates");
    // The eight OSC periods left over at the second boundary count toward the next PIT tick.
    machine.runCycles(cpu_hz == 6'000'000 ? 2 : 3);
    check(machine.getElapsedPitTicks(false) == 1, "PIT retains fractional time across audio frames");
    machine.run_for(1);
    machine.resetMachine();
    machine.run_for(1);
    check(machine.cycleCount() == 0 && bus.clock().cycles() == 0 && bus.vga().ticks() == 0 &&
          bus.pit()->getTicks() == 0 && machine.cpuHz() == cpu_hz, "reset clears partial ticks and keeps the rate");
}

static void testVgaBios() {
    // Initialize the embedded option ROM, then call INT 10h from a RAM loop.
    constexpr uint8_t reset[16] = {
        0xbc, 0x00, 0x80,             // mov sp,8000h
        0x9a, 0x03, 0x00, 0x00, 0xc0, // call far C000:0003
        0xea, 0x00, 0x10, 0x00, 0x00  // jmp far 0000:1000
    };
    constexpr uint8_t caller[] = {
        0x31, 0xc0, 0x8e, 0xd8, 0x8e, 0xc0, // xor ax,ax / mov ds,ax / mov es,ax
        0xbd, 0x00, 0x08,                   // mov bp,0800h (string source)
        0xa1, 0x00, 0x07,                   // mov ax,[0700h]
        0x8b, 0x1e, 0x02, 0x07,             // mov bx,[0702h]
        0x8b, 0x0e, 0x04, 0x07,             // mov cx,[0704h]
        0x8b, 0x16, 0x06, 0x07,             // mov dx,[0706h]
        0xcd, 0x10, 0xeb, 0xe4              // int 10h / jmp short 1000h
    };
    Machine machine;
    auto& bus = *machine.getBus();
    bus.loadBios(reset);
    for (unsigned i = 0; i < sizeof(caller); ++i) { bus.writeMemoryByte(0x1000 + i, caller[i]); }
    machine.setBreakpoint(0, 0x1000);
    machine.run();
    machine.run_for(6000000);
    check(machine.breakpointHit() && machine.peekPhysical(0x449) == 3, "VGA BIOS initializes mode 03h");

    auto word = [&](unsigned address, uint16_t value) {
        bus.writeMemoryByte(address, static_cast<uint8_t>(value));
        bus.writeMemoryByte(address + 1, static_cast<uint8_t>(value >> 8));
    };
    auto video = [&](uint16_t ax, uint16_t bx = 0, uint16_t cx = 0, uint16_t dx = 0) {
        word(0x700, ax);
        word(0x702, bx);
        word(0x704, cx);
        word(0x706, dx);
        machine.run();
        machine.run_for(6000000);
        check(machine.breakpointHit(), "VGA BIOS returns to caller");
        return machine.cpuState().regs[0].value();
    };
    auto cursor = [&] {
        const auto& crtc = bus.vga().registers().crtc;
        return (crtc[0x0e] << 8) | crtc[0x0f];
    };
    video(0x0958, 0x001e, 2);
    video(0x0e41, 0x0100); // BH is ignored, and the attribute is preserved.
    check(machine.peekPhysical(0xb8000) == 'A' && machine.peekPhysical(0xb8001) == 0x1e &&
          cursor() == 1, "VGA teletype writes the active page and advances the CRTC");
    video(0x0a42, 0, 1);
    check(video(0x0800) == 0x1e42 && cursor() == 1, "VGA character-only write and readback");
    video(0x0200, 0x0100, 0, 0x024f);
    check(cursor() == 1, "VGA inactive page cursor leaves the CRTC alone");
    video(0x0501);
    video(0x0e57);
    video(0x0300, 0x0100);
    check(machine.cpuState().regs[2] == 0x0300 && cursor() == 2048 + 240, "VGA page one line wrap");
    video(0x0500);
    word(0x800, 0x2a43);
    word(0x802, 0x3b44);
    video(0x1302, 0, 2, 0x0200);
    check(cursor() == 1 && machine.peekPhysical(0xb8140) == 'C' &&
          machine.peekPhysical(0xb8143) == 0x3b, "VGA attributed string preserves the cursor");
    word(0x800, 0x4645);
    video(0x1301, 7, 2, 0xff00);
    check(cursor() == 3 && machine.peekPhysical(0xb8004) == 'F', "VGA string at the current position");
    word(0x800, 0x0d47);
    word(0x802, 'H');
    video(0x1301, 7, 3, 0x0305);
    check(cursor() == 3 * 80 + 1 && machine.peekPhysical(0xb8000 + 2 * 240) == 'H' &&
          machine.peekPhysical(0xb8000 + 2 * 245) == 'G', "VGA string handles embedded carriage return");
    video(0x0200, 0, 0, 0x184f);
    video(0x0e5a);
    check(cursor() == 24 * 80 && machine.peekPhysical(0xb8000 + 2 * (24 * 80 - 1)) == 'Z',
          "VGA bottom-right teletype scrolls once");
    video(0x0001);
    video(0x0200, 0, 0, 39);
    video(0x0e49);
    check(machine.peekPhysical(0x451) == 1 && cursor() == 40, "VGA 40-column wrap");
    auto scanout = [&]() -> const Vga::Frame& {
        auto& card = bus.vga();
        const auto target = card.frameCount() + 2;
        for (unsigned i = 0; i < 600000 && card.frameCount() < target; ++i) {
            bus.tick();
        }
        check(card.frameCount() == target, "VGA BIOS mode produces sync");
        return card.frontBuffer();
    };
    video(0x0007);
    video(0x0e4a);
    check(machine.peekPhysical(0xb0000) == 'J' && cursor() == 1, "VGA monochrome text aperture");
    const auto& mono = scanout();
    check(mono.width == 720 && mono.height == 400, "mode 07h programs the monochrome CRTC");
    video(0x0004);
    video(0x0c03, 0, 17, 7);
    check(video(0x0d00, 0, 17, 7) == 0x0d03, "VGA CGA-compatible pixel fallback");
    const auto& color = scanout();
    check(color.width == 640 && color.height == 400 && color.pixels[14 * 640 + 34] != Vga::Pixel{},
          "mode 04h displays the BIOS pixel after switching from monochrome");
    video(0x0013);
    video(0x0cfe, 0, 319, 199);
    check(video(0x0d00, 0, 319, 199) == 0x0dfe, "VGA linear pixel keeps bit seven");
    video(0x0c0e, 0, 319, 199);
    const auto& packed = scanout();
    check(packed.width == 640 && packed.height == 400 && packed.pixels.back() != Vga::Pixel{},
          "mode 13h shifts out the last pixel of the last scanline");
    video(0x0012);
    video(0x0c09, 0, 7, 20);
    video(0x0c05, 0, 6, 20);
    video(0x0c83, 0, 7, 20);
    check(video(0x0d00, 0, 7, 20) == 0x0d0a && video(0x0d00, 0, 6, 20) == 0x0d05,
          "VGA planar XOR preserves neighboring pixels");
}

static void testShutdownReset() {
    Machine machine;
    auto& bus = *machine.getBus();

    constexpr uint8_t reset[16] = {0xea, 0, 0x10, 0, 0}; // JMP 0000:1000
    bus.loadBios(reset);

    const auto install = [&](unsigned address, const auto& bytes) {
        for (uint8_t byte : bytes) {
            bus.writeMemoryByte(address++, byte);
        }
    };

    constexpr uint8_t tables[] = {
        0, 0, 0, 0, 0, 0,       // Empty IDT
        15, 0, 0, 3, 0, 0,      // GDT at 0300h
    };
    constexpr uint8_t code[] = {0xff, 0xff, 0, 0, 0, 0x9b, 0, 0};
    constexpr uint8_t program[] = {
        0xbc, 0, 8,                // MOV SP,0800h
        0x0f, 1, 0x16, 6, 2,      // LGDT [0206h]
        0x0f, 1, 0x1e, 0, 2,      // LIDT [0200h]
        0xb8, 1, 0,                // MOV AX,1
        0x0f, 1, 0xf0,             // LMSW AX
        0xea, 0x18, 0x10, 8, 0,    // JMP 0008:1018
        0xcc,                      // INT 3 with no IDT forces a triple fault
    };

    install(0x200, tables);
    install(0x308, code);
    install(0x1000, program);

    bus.rtc().select(0x0f);
    bus.rtc().write(9);
    bus.writeMemoryByte(0x467, 0xde);

    machine.setBreakpoint(8, 0x1018);
    machine.run();
    machine.runCycles(2000);
    check(machine.breakpointHit() && (machine.cpuState().regs[23].value() & 1), "entered protected mode");

    const auto cycles = machine.cycleCount();
    machine.setBreakpoint(0xf000, 0xfff0);
    machine.run();
    machine.runCycles(2000);

    check(machine.breakpointHit() && machine.segmentBase(1) == 0xff0000 && !(machine.cpuState().regs[23].value() & 1),
          "AT resets the 286 on shutdown and resumes at the real-mode BIOS reset vector");
    check(machine.cycleCount() > cycles && machine.cycleCount() == bus.clock().cycles() &&
          bus.rtc().read() == 9 && bus.peek(0x467) == 0xde, "shutdown preserves clocks, CMOS and BIOS return data");
}

int main(int argc, char** argv) {
    if (argc == 2) {
        auto config = loadMachineConfig(argv[1], {});
        config.nvram.clear(); // Run POST independently of the user's CMOS image.

        Machine at({}, config);

        constexpr uint8_t jump[] = {0xea, 0x5b, 0xe0, 0x00, 0xf0};

        for (unsigned i = 0; i < sizeof(jump); ++i) {
            check(at.peekPhysical(0xfffff0 + i) == jump[i] && at.peekPhysical(0xffff0 + i) == jump[i],
                  "Award U27/U47 reset bytes and low BIOS alias");
        }
        at.stepInstruction();

        check(at.segmentBase(1) == 0xf0000 && at.getInstructionPointer() == 0xe05b,
              "Award far jump from the reset alias to F000:E05B");

        at.setBreakpoint(0xf000, 0x82b8);
        at.run();
        at.run_for(30000000);

        check(at.breakpointHit() && (at.cpuState().regs[0].value_or(0) & 0xff) == 0xa0,
              "Award POST completes the keyboard controller self-test and reads its input port");

        return 0;
    }
    testClocks(AtCrystal::MHz12, 6'000'000);
    testClocks(AtCrystal::MHz16, 8'000'000);
    testShutdownReset();
    testVgaBios();
    Machine machine;
    // A far jump reloads CS from its special reset base, then run 286 PUSH imm16.
    std::vector<uint8_t> bios(8192, 0x90);
    constexpr uint8_t reset[] = {0xea,0,0xe0,0,0xf0};
    constexpr uint8_t program[] = {0xbc,0,8,0x68,0x34,0x12,0x58,0xa3,1,2,0xa1,1,2,0xf4};

    std::copy(std::begin(reset), std::end(reset), bios.end()-16);
    std::copy(std::begin(program), std::end(program), bios.begin());

    machine.getBus()->loadBios(bios);
    machine.resetMachine();

    check(machine.segmentBase(1) == 0xff0000 && machine.peekPhysical(0xfffff0) == 0xea, "24-bit reset vector");

    machine.setBreakpoint(0xf000, 0xe000);
    machine.run(); machine.run_for(3000);

    check(machine.breakpointHit() && machine.segmentBase(1) == 0xf0000, "far jump / code breakpoint");

    machine.clearBreakpoint();
    machine.setLogInstructions(true);
    machine.setCycleLogging(true);
    machine.run();
    machine.stepInstruction();

    check(machine.registers()[reg_to_idx(Register::SP)] == 0x800, "instruction step");

    machine.run_for(3000);

    check(machine.peekPhysical(0x201) == 0x34 && machine.peekPhysical(0x202) == 0x12, "286 bus write");
    check(machine.cpuState().regs[0] == 0x1234 && machine.instructionCount() == 7, "architectural result");

    const auto& trace = machine.getCycleLogBuffer();

    for (auto op : {"MEMW", "MEMR"}) {
        auto hasPhysicalTransfer = [&](const char* pins) {
            return std::ranges::any_of(trace, [&](const std::string& line) {
                return line.find("complete") != line.npos && line.find(op) != line.npos && line.find(pins) != line.npos;
            });
        };
        check(hasPhysicalTransfer("000201   1   0    34--") && hasPhysicalTransfer("000202   0   1    --12"),
              "odd word takes an upper-lane cycle then a lower-lane cycle");
    }

    check(!machine.getHistory(10).empty() && !machine.getCycleLogBuffer().empty(), "debug captures");
    const auto history = machine.getHistory(10);

    check(std::any_of(history.begin(), history.end(), [](const auto& instruction) {
        return instruction.disassembly.find("PUSH 1234") != std::string::npos;
    }), "debugger decodes PUSH imm16");

    auto* bus = machine.getBus();
    bus->startAccess(0x100200, BusStatus::MemoryWrite, 2);
    bus->writeTransfer(0x100200, 0xabcd, 2, BusStatus::MemoryWrite);

    check(bus->peek(0x100201) == 0xab && bus->peek(0x201) == 0x34, "extended RAM and A20");

    auto writePort = [&](uint16_t port, uint8_t value) {
        bus->startAccess(port, BusStatus::IoWrite);
        bus->write(value);
    };
    writePort(0x70, 0x0f);
    writePort(0x71, 0x06);
    writePort(0x80, 0x23);
    machine.setBreakpoint(0xf000, 0xfff0);
    machine.run();

    writePort(0x64, 0xfd); // Pulse output pin 1 only.
    machine.run_for(600);
    check(machine.isRunning() && machine.getRealIP() == 0xe00e, "8042 leaves the halted CPU alone when pin 0 is high");

    const auto haltedCycles = machine.cycleCount();
    const auto retired = machine.instructionCount();
    writePort(0x64, 0xfe); // Pulse the CPU reset pin.
    machine.run_for(3000);
    check(machine.breakpointHit() && machine.segmentBase(1) == 0xff0000, "8042 reset wakes the CPU at the reset vector");
    check(machine.cycleCount() > haltedCycles && machine.instructionCount() == retired, "warm reset preserves machine counters");
    bus->startAccess(0x71, BusStatus::IoRead);
    check(bus->read() == 0x06 && bus->postCode() == 0x23 && bus->peek(0x201) == 0x34,
          "8042 reset preserves CMOS shutdown status, POST code and RAM");

    machine.run();
    machine.run_for(3000);
    check(machine.isRunning() && machine.getRealIP() == 0xe00e, "CPU resumes from the reset vector after one pulse");
}
