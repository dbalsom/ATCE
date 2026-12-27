// SPDX-License-Identifier: MIT
// Copyright (C) 2026-2027 Daniel Balsom
#include "GeneratedCpu.h"
#include <cassert>
#include <iostream>

using namespace marty::mc286;

// Ordinary destinations share the register write path. FLAGS, MSW and indexed
// writes have their own side effects and must bypass it.
static_assert(ordinaryDestination(0x0D) && ordinaryDestination(0x3F));
static_assert(!ordinaryDestination(0x0E) && !ordinaryDestination(0x17));
static_assert(!ordinaryDestination(0x3C) && !ordinaryDestination(0x40));

int main() {
    {
        InstructionUnit traced, quiet;
        Biu tracedBus, quietBus;

        for (uint8_t byte : {0xB8, 0x34, 0x12}) {
            const auto a = tracedBus.requestPrefetch(1), b = quietBus.requestPrefetch(1);

            assert(a && b);
            assert(tracedBus.completePrefetch(*a, byte) && quietBus.completePrefetch(*b, byte));

            const auto first = traced.clock(tracedBus.prefetchQueue(), false, iuPlas(), true, true);
            const auto second = quiet.clock(quietBus.prefetchQueue(), false, iuPlas(), true, false);

            assert(first == second && traced.lastCycle() && !quiet.lastCycle());
            assert(traced.timing().cycles == quiet.timing().cycles && traced.timing().bytes == quiet.timing().bytes);
            assert(traced.timing().transitions == quiet.timing().transitions && traced.state() == quiet.state());
        }

        assert(traced.size() == 1 && quiet.size() == 1);
        assert(traced.front().entry() == quiet.front().entry() && traced.front().immediate() == quiet.front().immediate());

        traced.clock(tracedBus.prefetchQueue(), false, iuPlas(), false, false);

        assert(!traced.lastCycle());
    }

    // POPA's indexed pop uses the pre-decrement register number. The BIU
    // interlock must hold all three destinations until the reply arrives.
    {
        auto initial = GeneratedCpu::resetState();
        initial.regs[0x2D] = 7;
        initial.addressOffset = 0x1000;
        initial.addressStride = 2;
        initial.addressSegment = 10;

        auto instruction = decode({0x61}, initial);
        instruction.physical.entryPoint = IuField<11>::value(0x2F0);

        Memory memory;
        memory.useClockedBus();

        ExecutionUnit cpu(memory);

        cpu.start(initial, instruction);
        memory.read(0x1000, 16, 0);
        const auto serial = memory.busTransfers().front().serial;
        memory.startBusTransfer(serial);

        for (int attempt = 0; attempt < 2; ++attempt) {
            assert(cpu.advanceExecution() == MicrostepResult::Waiting);

            assert(cpu.microaddress() == 0x2F0 && cpu.coverage()[0x2F0] == 0);
            assert(cpu.state().regs == initial.regs && cpu.state().addressOffset == 0x1000);
        }

        const auto waiting = cpu.run();
        assert(waiting.stop == Stop::Waiting && waiting.steps == 0);

        memory.supplyBusTransfer(serial, 0x4321);
        const auto resumed = cpu.advanceExecution();
        assert(resumed == MicrostepResult::Advanced);

        assert(cpu.state().regs[7] == 0x4321 && cpu.state().regs[6] == initial.regs[6]);
        assert(cpu.state().regs[0x2D] == 6 && cpu.countCondition() == 6);
        assert(cpu.state().addressOffset == 0x1002 && cpu.state().regs[0x30] == 0x4321);
        assert(cpu.coverage()[0x2F0] == 1 && !memory.pending());
    }

    // A read waits for a free request slot. The following barrier holds until
    // the new transfer completes, even after the bus has started it.
    {
        auto initial = GeneratedCpu::resetState();
        initial.addressOffset = 0x1000;
        initial.addressSegment = 11;
        auto instruction = decode({0xA1, 0, 0x10}, initial);

        instruction.physical.entryPoint = IuField<11>::value(0x01B);

        Memory memory;
        memory.useClockedBus();

        ExecutionUnit cpu(memory);
        cpu.start(initial, instruction);

        memory.write(0x2000, 16, 0x1234);

        const auto writeSerial = memory.busTransfers().front().serial;
        memory.startBusTransfer(writeSerial);
        assert(cpu.advanceExecution() == MicrostepResult::Waiting);
        assert(memory.pendingReads() == 0 && cpu.coverage()[0x01B] == 0);

        memory.supplyBusTransfer(writeSerial, 0);
        assert(cpu.advanceExecution() == MicrostepResult::Advanced);
        assert(memory.pendingReads() == 1 && cpu.microaddress() == 0x01C);

        const auto readSerial = memory.busTransfers().front().serial;
        memory.startBusTransfer(readSerial);
        assert(cpu.advanceExecution() == MicrostepResult::Waiting);
        assert(cpu.coverage()[0x01C] == 0);

        memory.supplyBusTransfer(readSerial, 0x5678);
        assert(cpu.advanceExecution() == MicrostepResult::Advanced);
        assert(cpu.coverage()[0x01C] == 1 && memory.pendingReads() == 1);
    }

    const std::vector<std::vector<uint8_t>> programs = {
        {0x90}, {0xB8, 0x34, 0x12}, {0xB4, 0xA5}, {0x89, 0xD8}, {0x88, 0xE3},
        {0x01, 0xD8}, {0x11, 0xD8}, {0x19, 0xD8}, {0x29, 0xD8}, {0x31, 0xD8},
        {0x21, 0xD8}, {0x09, 0xD8}, {0x39, 0xD8}, {0x85, 0xD8}, {0x40}, {0x4B},
        {0xF7, 0xD0}, {0xF7, 0xD8}, {0xD1, 0xE0}, {0xD1, 0xE8}, {0xD1, 0xF8},
        {0xD1, 0xD0}, {0xD1, 0xD8}, {0xA1, 0, 2}, {0xA3, 0, 2}, {0x50}, {0x58},
        {0xEB, 2}, {0x74, 2}, {0x75, 2}, {0xE2, 2}, {0xF8}, {0xF9},
        {0xD3, 0xE0}, {0xD3, 0xE8}, {0xD3, 0xF8}, {0xD3, 0xD0}, {0xD3, 0xD8},
        {0xD2, 0xE0}, {0xD2, 0xF8}, {0xE8, 2, 0}, {0xC3}, {0xC2, 6, 0},
        {0x9C}, {0x9D}, {0x68, 0x34, 0x12}, {0x6A, 0xFD}
    };

    unsigned checked = 0;

    for (unsigned seed = 0; seed < 32; ++seed) {
        auto initial = GeneratedCpu::resetState();

        for (unsigned r = 0; r < 8; ++r) { initial.regs[r] = uint16_t(seed * 0x8421u + r * 0x1234u); }

        initial.regs[1] = 3; initial.regs[4] = 0x1000;
        initial.regs[14] = uint16_t(2 | (seed & 1) | ((seed & 2) << 5) | ((seed & 4) << 5));

        for (const auto& bytes : programs) {
            Memory fastMemory, tracedMemory;
            fastMemory.bytes = {{0x200, 0x78}, {0x201, 0x56}, {0x1000, 0xCD}, {0x1001, 0xAB}};
            tracedMemory.bytes = fastMemory.bytes;

            Model fastModel; fastModel.trace = false; fastModel.explicitSegmentCaches = true;

            Model tracedModel = fastModel; tracedModel.trace = true;

            ExecutionUnit fast(fastMemory, fastModel), traced(tracedMemory, tracedModel);

            const auto instruction = decode(bytes, initial);
            fast.start(initial, instruction); traced.start(initial, instruction);
            const auto a = fast.run(), b = traced.run();

            assert(a.stop == Stop::Completed && b.stop == Stop::Completed && a.steps == b.steps);

            const auto& x = fast.state(); const auto& y = traced.state();

            assert(x.regs == y.regs && x.regKnownMasks == y.regKnownMasks);
            assert(x.sigma == y.sigma && x.sigmaKnownMask == y.sigmaKnownMask && x.comparisonFlags == y.comparisonFlags);
            assert(x.addressOffset == y.addressOffset && x.addressStride == y.addressStride && x.addressSegment == y.addressSegment);
            assert(x.codeOffset == y.codeOffset && x.fetchAddress == y.fetchAddress && x.segmentCaches == y.segmentCaches);
            assert(x.multiplyContext == y.multiplyContext && x.divideContext == y.divideContext);
            assert(x.stackRecoveryEligible == y.stackRecoveryEligible && x.repeatControlActive == y.repeatControlActive);
            assert(fast.microaddress() == traced.microaddress() && fast.coverage() == traced.coverage());
            assert(fast.countCondition() == traced.countCondition() && fast.microReturnAddress() == traced.microReturnAddress());
            assert(fastMemory.bytes == tracedMemory.bytes && fastMemory.accesses == tracedMemory.accesses && fastMemory.requests == tracedMemory.requests);

            ++checked;
        }
    }

    std::cout << "PASS: " << checked << " direct/traced instruction comparisons\n";
}
