// SPDX-License-Identifier: MIT
// Copyright (C) 2026-2027 Daniel Balsom
#include "TestHost.h"
#include <iostream>

int main() {
    {
        // Omitting diagnostic snapshots must preserve every host tick and bus effect.
        // A later clock() must still return a snapshot for the current tick.
        TestHost traced, fast;
        traced.waits = fast.waits = 2;
        traced.load(0xFFFFF0, {0xB8, 0x34, 0x12, 0xA3, 1, 2, 0xA1, 1, 2, 0xF4});
        fast.memory = traced.memory;

        marty::mc286::GeneratedCpu captured(true);
        marty::mc286::CalibratedCpu uncaptured(false);
        unsigned addressPhases = 0, waitPhases = 0;

        for (unsigned n = 0; n < 250; ++n) {
            const auto cycle = captured.clock(traced);
            uncaptured.clockFast(fast);
            assert(cycle.timestamp == n);

            if (!n) { assert(cycle.address == 0xFFFFF0 && cycle.fetch); }

            addressPhases += cycle.phase == marty::mc286::GeneratedCpu::BusPhase::Address;
            waitPhases += cycle.phase == marty::mc286::GeneratedCpu::BusPhase::Wait;

            assert(traced.starts == fast.starts && traced.completions == fast.completions);
            assert(traced.ticks == fast.ticks && captured.microaddress() == uncaptured.microaddress());
            assert(captured.state().regs == uncaptured.state().regs);
            assert(captured.microstepCount() == uncaptured.microstepCount());
        }

        assert(captured.halted() && uncaptured.halted() && addressPhases && waitPhases);
        assert(traced.memory == fast.memory && traced.accesses.size() == fast.accesses.size());

        for (size_t n = 0; n < traced.accesses.size(); ++n) {
            const auto& a = traced.accesses[n]; const auto& b = fast.accesses[n];

            assert(a.address == b.address && a.bytes == b.bytes && a.fetch == b.fetch &&
                a.io == b.io && a.write == b.write && a.value == b.value);
        }

        assert(uncaptured.clock(fast).timestamp == 250);
        uint64_t covered = 0;

        for (const auto visits : captured.executionUnit().coverage()) { covered += visits; }

        assert(covered == captured.microstepCount());

        for (const auto visits : uncaptured.executionUnit().coverage()) { assert(visits == 0); }
    }

    for (unsigned waits : {0u, 1u, 4u}) {
        TestHost host; host.waits = waits;
        host.load(0xFFFFF0, {0xEA, 0, 0, 0, 0xF0});
        host.load(0xF0000, {0xB8, 0x34, 0x12, 0xA3, 1, 2, 0xA1, 1, 2,
            0xBA, 0x90, 1, 0xB0, 0xFF, 0xEE, 0xF4});

        marty::mc286::GeneratedCpu cpu;

        for (unsigned n = 0; n < 2000 && !cpu.halted(); ++n) { cpu.clockFast(host); }

        assert(cpu.halted());
        assert(cpu.state().regs[0] == 0x12FF);
        assert(cpu.instructionCount() == 8);
        assert(host.memory[0x201] == 0x34 && host.memory[0x202] == 0x12);
        assert(host.posts == std::vector<uint8_t>{0xFF});
        assert(host.starts == host.completions && host.ticks == cpu.cycle());
        assert(host.accesses.front().fetch && host.accesses.front().address == 0xFFFFF0);

        unsigned dataReads = 0, dataWrites = 0;

        for (const auto& access : host.accesses) {
            if (!access.fetch && !access.io) {
                assert(access.bytes == 1 && (access.address == 0x201 || access.address == 0x202));

                if (access.write) { ++dataWrites; } else { ++dataReads; }
            }
        }

        assert(dataReads == 2 && dataWrites == 2);

        const auto instructions = cpu.instructionCount();
        const auto ticks = host.ticks;

        assert(cpu.runFor(host, 10) == marty::mc286::GeneratedCpu::RunResult::Halt);
        assert(host.ticks == ticks + 10 && cpu.instructionCount() == instructions);
    }

    for (uint8_t table : {0x00, 0x08}) {
        // SGDT and SIDT will preserve the limit and base but always store FFh in byte 5.
        TestHost tables;
        tables.load(0x200, {0x34, 0x12, 0x78, 0x56, 0xAB, 0x00});
        tables.load(0xFFFFF0, {
            0x0F, 0x01, uint8_t(0x16 | table), 0x00, 0x02, // LGDT/LIDT [0200h]
            0x0F, 0x01, uint8_t(0x06 | table), 0x10, 0x02, // SGDT/SIDT [0210h]
            0xF4
        });

        marty::mc286::GeneratedCpu cpu;
        cpu.runFor(tables, 500);

        assert(cpu.halted());
        for (unsigned i = 0; i < 5; ++i) {
            assert(tables.memory[0x210 + i] == tables.memory[0x200 + i]);
        }
        assert(tables.memory[0x215] == 0xFF);
    }

    TestHost host;

    host.load(0xFFFFF0, {0x90, 0xF4});

    marty::mc286::GeneratedCpu cpu;

    cpu.setBreakpoint(0xF000, 0xFFF0);

    assert(cpu.runFor(host, 100) == marty::mc286::GeneratedCpu::RunResult::BreakpointHit);
    assert(cpu.instructionCount() == 0);

    cpu.clearBreakpoint();
    cpu.runFor(host, 100);

    assert(cpu.halted() && cpu.instructionCount() == 2);

    for (bool nmi : {false, true}) {
        TestHost interrupt_host;
        interrupt_host.waits = 3;
        interrupt_host.load(0xFFFFF0, {0xF4});
        interrupt_host.load(nmi ? 8 : 0x80, {0, 1, 0, 0});
        interrupt_host.load(0x100, {0xB8, 0xEF, 0xBE, 0xF4});

        marty::mc286::GeneratedCpu interrupted;
        auto initial = marty::mc286::GeneratedCpu::resetState();

        initial.regs[4] = 0x1000; initial.regs[14] = 0x202;
        interrupted.reset(initial);
        interrupted.runFor(interrupt_host, 100);

        assert(interrupted.halted());

        if (nmi) { interrupted.setNmiLine(true); } else { interrupt_host.intr = true; }

        interrupted.runFor(interrupt_host, 500);

        assert(interrupted.halted() && interrupted.state().regs[0] == 0xBEEF);
        assert(interrupt_host.acknowledgements == (nmi ? 0 : 2));
        assert(interrupt_host.starts == interrupt_host.completions);
    }

    for (unsigned entry : {0x014u, 0x600u, 0x7FFu}) {
        const auto initial = marty::mc286::GeneratedCpu::resetState();
        auto instruction = marty::mc286::decode({0x90}, initial);

        instruction.physical.entryPoint = marty::mc286::IuField<11>::value(entry);

        marty::mc286::Memory memory;
        marty::mc286::ExecutionUnit unit(memory);

        unit.start(initial, instruction);

        assert(unit.run().stop == marty::mc286::Stop::Unsupported);
        assert(unit.state().regs == initial.regs && memory.accesses.empty() && memory.requests.empty());
    }

    {
        // A device may wait longer than the microstep guard without consuming
        // that guard. Only the same committed instruction steps count.
        const auto initial = marty::mc286::GeneratedCpu::resetState();
        const auto instruction = marty::mc286::decode({0xA1, 0, 2}, initial);

        marty::mc286::Model model; model.trace = false;
        marty::mc286::Memory immediate;

        immediate.bytes[0x200] = 0x34; immediate.bytes[0x201] = 0x12;

        marty::mc286::ExecutionUnit eager(immediate, model);

        eager.start(initial, instruction);
        const auto result = eager.run();
        assert(result.stop == marty::mc286::Stop::Completed);
        model.maxSteps = result.steps;

        marty::mc286::Memory delayed;

        delayed.useClockedBus();

        marty::mc286::ExecutionUnit waiting(delayed, model);

        waiting.start(initial, instruction);
        unsigned stalls = 0;
        bool completed = false;

        while (!completed) {
            const auto step = waiting.advanceExecution();
            completed = step == marty::mc286::MicrostepResult::Completed;

            if (step == marty::mc286::MicrostepResult::Waiting) {
                if (++stalls == 100) {
                    const auto serial = delayed.busTransfers().front().serial;
                    delayed.startBusTransfer(serial);
                    delayed.supplyBusTransfer(serial, 0x1234);
                }

                assert(stalls <= 100);
            }
        }
        assert(stalls == 100 && waiting.state().regs == eager.state().regs);
    }
    {
        TestHost wrapping;

        wrapping.load(0xFFFFF0, {0xA1, 1, 0, 0xF4});
        wrapping.memory[0xFFFFFF] = 0x78; wrapping.memory[0] = 0x56;

        marty::mc286::GeneratedCpu wrap_cpu;

        auto initial = marty::mc286::GeneratedCpu::resetState();

        initial.segmentCaches[3].base = 0xFFFFFE;

        wrap_cpu.reset(initial);
        wrap_cpu.runFor(wrapping, 200);

        assert(wrap_cpu.halted() && wrap_cpu.state().regs[0] == 0x5678);

        std::vector<uint32_t> addresses;

        for (const auto& access : wrapping.accesses) {
            if (!access.fetch) { assert(access.bytes == 1); addresses.push_back(access.address); }
        }

        assert((addresses == std::vector<uint32_t>{0xFFFFFF, 0}));
    }
    {
        TestHost ports;
        ports.load(0xFFFFF0, {0xBA, 0xFF, 0xFF, 0xB8, 0x34, 0x12, 0xEF, 0xED, 0xF4});

        marty::mc286::GeneratedCpu io_cpu;

        io_cpu.runFor(ports, 200);

        assert(io_cpu.halted() && io_cpu.state().regs[0] == 0xFFFF);

        std::vector<uint32_t> addresses;

        for (const auto& access : ports.accesses) {
            if (access.io) { assert(access.bytes == 1); addresses.push_back(access.address); }
        }

        assert((addresses == std::vector<uint32_t>{0xFFFF, 0, 0xFFFF, 0}));
    }
    {
        // Real-mode CTRL 0D semantics:
        // 1) mc007 (RS=25 CS.UPPER, PE=0) overwrites CS.LOWER/AR to FF0000h/82h.
        auto initial = marty::mc286::GeneratedCpu::resetState();

        initial.regs[23] = 0xFFF0;
        initial.sigma = 0xF000;
        initial.sigmaKnownMask = 0xFFFF;
        initial.segmentCaches[1] = {0x123456, 0x1234, 0xF3};

        auto inst = marty::mc286::decode({0x90}, initial);

        inst.physical.entryPoint = marty::mc286::IuField<11>::value(0x007u);

        marty::mc286::Model model; model.trace = false; model.explicitSegmentCaches = true;
        marty::mc286::Memory mem;
        marty::mc286::ExecutionUnit unit(mem, model);

        unit.start(initial, inst);

        assert(unit.advanceExecution() == marty::mc286::MicrostepResult::Advanced); // executes mc007
        assert(unit.state().regs[9] == 0xF000);
        assert(unit.state().segmentCaches[1] == (marty::mc286::SegmentCache{0xFF0000, 0x1234, 0x82}));
    }
    {
        // 2) Post-RESET LMSW (PE=1) followed by MOV CS:[0FFF0h], AX succeeds with AR=82h.
        TestHost pm_write;
        // MOV AX, 1; LMSW AX; MOV CS:[0FFF0h], AX; HLT
        pm_write.load(0xFFFFF0, {0xB8, 0x01, 0x00, 0x0F, 0x01, 0xF0, 0x2E, 0xA3, 0xF0, 0xFF, 0xF4});

        marty::mc286::GeneratedCpu cpu;

        cpu.runFor(pm_write, 400);

        assert(cpu.halted());
        assert((cpu.state().regs[23].value_or(0) & 1) == 1);
        assert(cpu.state().segmentCaches[1].access == 0x82);
        assert(pm_write.memory[0xFFFFF0] == 0x01 && pm_write.memory[0xFFFFF1] == 0x00);
    }
    {
        // 3) Separate RS=2B PREFETCH_LIMIT vs RS=26 CS.LIMIT:
        // Start with CS.limit = 0108h; real-mode JMP 0000:0104 sets PREFETCH_LIMIT=FFFFh
        // while preserving CS.limit=0108h, so sequential NOPs pass 0108h and reach 0110h.
        TestHost split;

        split.load(0x010100, {0xEA, 0x04, 0x01, 0x00, 0x00}); // JMP 0000:0104

        for (uint32_t a = 0x000104; a < 0x000110; ++a) { split.memory[a] = 0x90; } // 12 NOPs past 0108h

        split.memory[0x000110] = 0xF4; // HLT at 0110h (> CS.limit 0108h!)

        auto initial = marty::mc286::GeneratedCpu::resetState();

        initial.regs[9] = 0x1000; initial.regs[13] = 0x0100;
        initial.segmentCaches[1] = {0x010000, 0x0108, 0x9B};
        initial.codeTransferMetadata = 0x0108;

        marty::mc286::GeneratedCpu cpu;

        cpu.reset(initial);
        cpu.runFor(split, 600);

        assert(cpu.halted());
        assert(cpu.instructionPointer() == 0x0111);
        assert(cpu.state().segmentCaches[1].limit == 0x0108);
        assert(cpu.state().segmentCaches[1].access == 0x82);
        assert(cpu.state().codeTransferMetadata == 0xFFFF);
    }
    {
        // 4) Protected-mode #DF escalation (#GP->#DF pushes 0000; #DE->#DF omits error code),
        //    triple-fault SHUTDOWN (ignores INTR even with IF=1, wakes on NMI, warmReset()).
        auto makePmFixture = [](TestHost& h, bool breakIdt8) {
            // GDT at 002000h: [1] 0008h code CPL0 (base 010000h, lim FFFFh, AR 9Bh)
            //                 [2] 0010h data CPL0 (base 020000h, lim FFFFh, AR 93h)
            //                 [3] 0018h code CPL0 (base 012000h, lim FFFFh, AR 9Bh)
            h.load(0x002008, {0xFF, 0xFF, 0x00, 0x00, 0x01, 0x9B, 0x00, 0x00});
            h.load(0x002010, {0xFF, 0xFF, 0x00, 0x00, 0x02, 0x93, 0x00, 0x00});
            h.load(0x002018, {0xFF, 0xFF, 0x00, 0x20, 0x01, 0x9B, 0x00, 0x00});
            // IDT at 003000h: vector 0 (#DE) not-present, vector 13 (#GP) not-present,
            //                 vector 2 (NMI) -> 0008:0200 (HLT), vector 8 (#DF) -> 0008:00C0 (HLT) or not-present
            h.load(0x003000, {0x40, 0x00, 0x08, 0x00, 0x00, 0x06, 0x00, 0x00}); // IDT[0] NP
            h.load(0x003010, {0x00, 0x02, 0x08, 0x00, 0x00, 0x86, 0x00, 0x00}); // IDT[2] NMI -> 0008:0200
            h.load(0x003040, {0xC0, 0x00, 0x08, 0x00, 0x00, uint8_t(breakIdt8 ? 0x06 : 0x86), 0x00, 0x00}); // IDT[8] #DF
            h.load(0x003068, {0x10, 0x01, 0x08, 0x00, 0x00, 0x06, 0x00, 0x00}); // IDT[13] NP

            h.memory[0x0100C0] = 0xF4; // #DF handler: HLT
            h.memory[0x010200] = 0xF4; // NMI handler: HLT

            auto st = marty::mc286::GeneratedCpu::resetState();

            st.regs[0] = 0xA55A; st.regs[1] = 0x0000; st.regs[4] = 0x8000;
            st.regs[8] = 0x0000; st.regs[9] = 0x0018; st.regs[10] = 0x0010; st.regs[11] = 0x0000;
            st.regs[12] = 0x0030; st.regs[13] = 0x0100; st.regs[14] = 0x0202; // IF=1
            st.regs[15] = 0x0040; st.regs[23] = 0xFFF1; // PE=1
            st.privilegeLevel = 0;
            st.segmentCaches[0] = {0, 0xFFFF, 0x00};
            st.segmentCaches[1] = {0x012000, 0xFFFF, 0x9B};
            st.segmentCaches[2] = {0x020000, 0xFFFF, 0x93};
            st.segmentCaches[3] = {0, 0xFFFF, 0x00}; // null DS -> #GP(0) on MOV AX,[0200h]
            st.codeTransferMetadata = 0xFFFF;
            st.globalTable = {0x002000, 0x003F, 0xFF};
            st.localTable = {0x006000, 0x007F, 0xFF};
            st.interruptTable = {0x003000, 0x00FF, 0xFF};
            st.taskState = {0x004000, 0x002B, 0xFF};

            return st;
        };
        // 4a) #GP -> #DF pushes 0000 error code (SP: 8000 -> 7FF8)
        {
            TestHost h;
            auto st = makePmFixture(h, false);
            h.load(0x012100, {0xA1, 0x00, 0x02}); // MOV AX, [0200h] -> null DS #GP -> #DF
            marty::mc286::GeneratedCpu cpu;
            cpu.reset(st);
            cpu.runFor(h, 600);
            assert(cpu.halted() && !cpu.shutdown());
            assert(cpu.instructionSegment() == 0x0008 && cpu.instructionPointer() == 0x00C1);
            assert(cpu.state().regs[4] == 0x7FF8);
            assert(h.memory[0x027FF8] == 0x00 && h.memory[0x027FF9] == 0x00);
        }
        // 4b) #DE -> #DF omits error code on Harris 80C286 (SP: 8000 -> 7FFA)
        {
            TestHost h;
            auto st = makePmFixture(h, false);
            h.load(0x012100, {0xF7, 0xF1}); // DIV CX (CX=0) -> #DE -> #DF
            marty::mc286::GeneratedCpu cpu;
            cpu.reset(st);
            cpu.runFor(h, 600);
            assert(cpu.halted() && !cpu.shutdown());
            assert(cpu.instructionSegment() == 0x0008 && cpu.instructionPointer() == 0x00C1);
            assert(cpu.state().regs[4] == 0x7FFA);
        }
        // 4c) Triple-fault SHUTDOWN ignores INTR (even with IF=1), wakes on NMI, and warmReset() restores real mode
        {
            TestHost h;

            auto st = makePmFixture(h, true);

            h.load(0x012100, {0xA1, 0x00, 0x02}); // MOV AX,[0200h] -> #GP -> #DF -> SHUTDOWN

            marty::mc286::GeneratedCpu cpu;

            cpu.reset(st);
            cpu.runFor(h, 600);

            assert(cpu.halted() && cpu.shutdown());

            h.intr = true;
            cpu.runFor(h, 50);

            assert(cpu.shutdown()); // INTR must be ignored in SHUTDOWN even with IF=1

            h.intr = false;
            cpu.setNmiLine(true);
            cpu.runFor(h, 500);

            assert(!cpu.shutdown() && cpu.halted());
            assert(cpu.instructionSegment() == 0x0008 && cpu.instructionPointer() == 0x0201);
            assert(h.memory[0x027FFA] == 0x03 && h.memory[0x027FFB] == 0x01); // 5B7 RNI advanced IP to 0103h

            // Verify warmReset() returns to real mode with CS=F000/base=FF0000/AR=82 and preserved GPRs/GDTR
            h.memory[0xFFFFF0] = 0xF4;
            cpu.warmReset();

            assert(cpu.state().regs[0] == 0xA55A);
            assert(cpu.state().regs[9] == 0xF000 && cpu.state().regs[13] == 0xFFF0);
            assert(cpu.state().regs[23] == 0xFFF0);
            assert(cpu.state().segmentCaches[1] == (marty::mc286::SegmentCache{0xFF0000, 0xFFFF, 0x82}));
            assert(cpu.state().globalTable == (marty::mc286::SegmentCache{0x002000, 0x003F, 0xFF}));

            cpu.runFor(h, 100);

            assert(cpu.halted() && cpu.instructionPointer() == 0xFFF1);
        }
    }
    {
        // 5) Non-REP OUTSW (6Fh) with odd I/O port and CPL>IOPL advances saved IP to nextIp on Harris 80C286.
        auto runOutsw = [](uint16_t port) {
            TestHost h;
            h.load(0x002008, {0xFF, 0xFF, 0x00, 0x00, 0x01, 0x9B, 0x00, 0x00}); // 0008h CPL0 code
            h.load(0x002010, {0xFF, 0xFF, 0x00, 0x00, 0x02, 0x93, 0x00, 0x00}); // 0010h CPL0 stack
            h.load(0x003068, {0x10, 0x01, 0x08, 0x00, 0x00, 0x86, 0x00, 0x00}); // IDT[13] #GP -> 0008:0110
            h.load(0x004000, {0x00, 0x00, 0x00, 0x80, 0x10, 0x00});             // TSS SP0=8000, SS0=0010
            h.memory[0x010110] = 0xF4;                                           // #GP handler: HLT
            h.memory[0x012100] = 0x6F;                                           // OUTSW at 0100h

            auto st = marty::mc286::GeneratedCpu::resetState();

            st.regs[2] = port; st.regs[4] = 0x4000; st.regs[6] = 0x0200;
            st.regs[9] = 0x001B; st.regs[10] = 0x0023; st.regs[11] = 0x002B;
            st.regs[13] = 0x0100; st.regs[14] = 0x0002; st.regs[15] = 0x0040; st.regs[23] = 0xFFF1;   // CPL3, IOPL0
            st.privilegeLevel = 3;
            st.segmentCaches[1] = {0x012000, 0xFFFF, 0xFB};
            st.segmentCaches[2] = {0x030000, 0xFFFF, 0xF3};
            st.segmentCaches[3] = {0x028000, 0xFFFF, 0xF3};
            st.codeTransferMetadata = 0xFFFF;
            st.globalTable = {0x002000, 0x003F, 0xFF};
            st.interruptTable = {0x003000, 0x00FF, 0xFF};
            st.taskState = {0x004000, 0x002B, 0xFF};

            marty::mc286::GeneratedCpu cpu;

            cpu.reset(st);
            cpu.runFor(h, 600);

            assert(cpu.halted() && cpu.instructionSegment() == 0x0008 && cpu.instructionPointer() == 0x0111);

            return uint16_t(h.memory[0x027FF6] | (uint16_t(h.memory[0x027FF7]) << 8)); // saved IP on CPL0 stack
        };
        assert(runOutsw(0x1234) == 0x0100);
        assert(runOutsw(0x1235) == 0x0101);
    }
    {
        // 6) Interrupt (#DB) and protection fault (#GP) entry do NOT flush the prefetch queue
        //    until the handler executes BC13; u5C4 (TST_FAULT_CLASS) uses 2-word shadow with
        //    GeneralZero fall-through (7 steps u5C4->u5DE), IoPrivilege PLA col 30 (8 steps),
        //    and StackZero u5D7 (10 steps); u5CB (0x0F) uses 3-word shadow (9 steps u5CB->u5DE).
        auto makePm = [](TestHost& h) {
            h.load(0x002008, {0xFF, 0xFF, 0x00, 0x00, 0x01, 0x9B, 0x00, 0x00}); // 0008h CPL0 code
            h.load(0x002010, {0xFF, 0xFF, 0x00, 0x00, 0x02, 0x93, 0x00, 0x00}); // 0010h CPL0 stack
            h.load(0x003008, {0x80, 0x00, 0x08, 0x00, 0x00, 0x86, 0x00, 0x00}); // IDT[1] #DB -> 0008:0080
            h.load(0x003060, {0x00, 0x01, 0x08, 0x00, 0x00, 0x86, 0x00, 0x00}); // IDT[12] #SS -> 0008:0100
            h.load(0x003068, {0x10, 0x01, 0x08, 0x00, 0x00, 0x86, 0x00, 0x00}); // IDT[13] #GP -> 0008:0110
            h.load(0x004000, {0x00, 0x00, 0x00, 0x80, 0x10, 0x00});             // TSS SP0=8000, SS0=0010

            h.memory[0x010080] = 0xF4;
            h.memory[0x010100] = 0xF4;
            h.memory[0x010110] = 0xF4;

            auto st = marty::mc286::GeneratedCpu::resetState();

            st.regs[4] = 0x0400; st.regs[9] = 0x001B; st.regs[10] = 0x0023; st.regs[11] = 0x002B;
            st.regs[13] = 0x0100; st.regs[14] = 0x0002; st.regs[15] = 0x0040; st.regs[23] = 0xFFF1;
            st.privilegeLevel = 3;
            st.segmentCaches[1] = {0x012000, 0xFFFF, 0xFB};
            st.segmentCaches[2] = {0x030000, 0x0200, 0xF3};
            st.segmentCaches[3] = {0x028000, 0x0200, 0xF3};
            st.codeTransferMetadata = 0xFFFF;
            st.globalTable = {0x002000, 0x003F, 0xFF};
            st.interruptTable = {0x003000, 0x00FF, 0xFF};
            st.taskState = {0x004000, 0x002B, 0xFF};

            return st;
        };
        // 6a) #DB entry preserves fetchGeneration until BC13
        {
            TestHost h;

            auto st = makePm(h);
            st.regs[14] = 0x0102; // TF=1

            h.load(0x012100, {0x90, 0x90, 0xF4});

            marty::mc286::GeneratedCpu cpu;
            cpu.reset(st);

            const auto gen0 = cpu.executionUnit().biu().fetchGeneration();
            bool sawEntryWithoutFlush = false;

            for (unsigned n = 0; n < 400 && !cpu.halted(); ++n) {
                cpu.clockFast(h);

                if (cpu.microaddress() == 0x53E) {
                    assert(cpu.executionUnit().biu().fetchGeneration() == gen0);
                    sawEntryWithoutFlush = true;
                }
            }

            assert(sawEntryWithoutFlush && cpu.halted() && cpu.instructionPointer() == 0x0081);
            assert(cpu.executionUnit().biu().fetchGeneration() == gen0 + 1);
        }
        // 6b) Fault-class step counts (u5C4->u5DE and u5CB->u5DE) and non-flush at u5B9
        auto measureFaultSteps = [&](std::initializer_list<uint8_t> code, uint16_t startPc, bool expect5B9NoFlush) {

            TestHost h;
            auto st = makePm(h);
            h.load(0x012100, code);

            marty::mc286::GeneratedCpu cpu;
            cpu.reset(st);

            const auto gen0 = cpu.executionUnit().biu().fetchGeneration();
            uint64_t startStep = 0;
            uint64_t endStep = 0;
            bool saw5B9 = false;

            for (unsigned n = 0; n < 600 && !cpu.halted(); ++n) {
                if (cpu.microaddress() == 0x5B9 && !saw5B9) {
                    assert(cpu.executionUnit().biu().fetchGeneration() == gen0);
                    saw5B9 = true;
                }

                if (cpu.microaddress() == startPc && startStep == 0) {
                    startStep = cpu.microstepCount();
                }

                if (cpu.microaddress() == 0x5DE && startStep != 0 && endStep == 0) {
                    endStep = cpu.microstepCount();
                }

                cpu.clockFast(h);
            }

            assert(cpu.halted() && startStep != 0 && endStep > startStep);

            if (expect5B9NoFlush) { assert(saw5B9); }

            return endStep - startStep;
        };

        assert(measureFaultSteps({0x88, 0x06, 0x01, 0x02}, 0x5C4, true) == 7);        // GeneralZero (#GP limit)
        assert(measureFaultSteps({0xE4, 0x90}, 0x5C4, true) == 8);                    // IoPrivilege (#GP IOPL)
        assert(measureFaultSteps({0x36, 0x88, 0x06, 0x01, 0x02}, 0x5C4, true) == 10); // StackZero (#SS limit)
        assert(measureFaultSteps({0x0F, 0x06}, 0x5CB, false) == 9);                   // CPL3 CLTS -> u5CB (3-word shadow)
    }
    {
        // 7) Calibrated Ts/Tc/Ti bus waveforms, concurrent prefetch, HALT (0002h)
        //    and SHUTDOWN (0000h) bus cycle callbacks.
        struct HaltCapturingHost : TestHost {
            std::vector<std::pair<uint64_t, uint32_t>> haltStarts;
            unsigned haltCompletions = 0;

            void startHalt(uint32_t addr) {
                assert(!active);
                active = true;
                remaining = waits;
                haltStarts.emplace_back(ticks, addr);
            }

            void completeHalt() {
                assert(active && remaining == 0);
                active = false;
                ++haltCompletions;
            }
        };
        // 7a) Zero-wait reset fetch Ts/Tc rhythm and HALT bus cycle at address 0x0002.
        {
            HaltCapturingHost h;
            h.load(0xFFFFF0, {0x90, 0x90, 0xF4}); // NOP; NOP; HLT

            marty::mc286::GeneratedCpu cpu;

            const auto c0 = cpu.clock(h);
            const auto c1 = cpu.clock(h);
            const auto c2 = cpu.clock(h);
            const auto c3 = cpu.clock(h);

            assert(c0.phase == marty::mc286::GeneratedCpu::BusPhase::Address && c0.fetch && c0.address == 0xFFFFF0 && c0.bytes == 2);
            assert(c1.phase == marty::mc286::GeneratedCpu::BusPhase::Complete && c1.fetch && c1.data == 0x9090);
            assert(c2.phase == marty::mc286::GeneratedCpu::BusPhase::Address && c2.fetch && c2.address == 0xFFFFF2 && c2.bytes == 2);
            assert(c3.phase == marty::mc286::GeneratedCpu::BusPhase::Complete && c3.fetch);

            cpu.runFor(h, 40);

            assert(cpu.halted() && !cpu.shutdown() && cpu.haltedOnBus());
            assert(h.haltStarts.size() == 1 && h.haltStarts[0].second == 0x0002 && h.haltCompletions == 1);
        }
        // 7b) Wait-state HALT bus cycle holds Tw until READY and completes cleanly.
        {
            HaltCapturingHost h;
            h.waits = 3;
            h.load(0xFFFFF0, {0xF4}); // HLT

            marty::mc286::GeneratedCpu cpu;
            cpu.runFor(h, 60);

            assert(cpu.halted() && cpu.haltedOnBus());
            assert(h.haltStarts.size() == 1 && h.haltStarts[0].second == 0x0002 && h.haltCompletions == 1);
            assert(!h.active && h.starts == h.completions);
        }
        // 7c) Triple-fault SHUTDOWN issues bus cycle at address 0x0000 (A1=0).
        {
            HaltCapturingHost h;
            h.load(0x002008, {0xFF, 0xFF, 0x00, 0x00, 0x01, 0x9B, 0x00, 0x00});
            h.load(0x002010, {0xFF, 0xFF, 0x00, 0x00, 0x02, 0x93, 0x00, 0x00});
            h.load(0x003040, {0xC0, 0x00, 0x08, 0x00, 0x00, 0x06, 0x00, 0x00}); // IDT[8] NP
            h.load(0x003068, {0x10, 0x01, 0x08, 0x00, 0x00, 0x06, 0x00, 0x00}); // IDT[13] NP
            h.load(0x010100, {0xA1, 0x00, 0x02}); // MOV AX,[0200h] with null DS -> #GP -> #DF -> SHUTDOWN

            auto st = marty::mc286::GeneratedCpu::resetState();
            st.regs[4] = 0x8000; st.regs[9] = 0x0008; st.regs[10] = 0x0010; st.regs[11] = 0x0000;
            st.regs[13] = 0x0100; st.regs[14] = 0x0002; st.regs[23] = 0xFFF1;
            st.segmentCaches[1] = {0x010000, 0xFFFF, 0x9B};
            st.segmentCaches[2] = {0x020000, 0xFFFF, 0x93};
            st.segmentCaches[3] = {0, 0xFFFF, 0x00};
            st.globalTable = {0x002000, 0x003F, 0xFF};
            st.interruptTable = {0x003000, 0x00FF, 0xFF};

            marty::mc286::GeneratedCpu cpu;
            cpu.reset(st);
            cpu.runFor(h, 400);

            assert(cpu.halted() && cpu.shutdown() && cpu.haltedOnBus());
            assert(h.haltStarts.size() == 1 && h.haltStarts[0].second == 0x0000 && h.haltCompletions == 1);
        }
    }
    std::cout << "PASS: reset, 24-bit fetch, odd words, I/O, READY, halt, INTR/INTA, NMI, breakpoint, invalid microaddresses, CTRL 0D/PREFETCH_LIMIT, #DF/SHUTDOWN/OUTSW, non-flush/u5C4/u5CB, Ts/Tc/HALT/SHUTDOWN\n";
}
