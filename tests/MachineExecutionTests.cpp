// SPDX-License-Identifier: MIT
// Copyright (C) 2026-2027 Daniel Balsom
#include "../src/core/Machine.h"
#include <stdexcept>
#include <algorithm>

static void check(bool value, const char* message) { if (!value) { throw std::runtime_error(message); } }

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
}
