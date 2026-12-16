// SPDX-License-Identifier: MIT
// Copyright (C) 2026-2027 Daniel Balsom
#include "TestHost.h"

using namespace marty::mc286;

static void loadAll(unsigned waits, bool protectedMode) {
    TestHost host;
    host.waits = waits;
    host.load(0xfffff0, {0x0f, 0x05, 0xf4});

    const auto word = [&](unsigned address, uint16_t value) {
        host.memory[address] = uint8_t(value);
        host.memory[address + 1] = uint8_t(value >> 8);
    };

    word(0x804, 0xbeef);
    word(0x806, 0x000a);
    word(0x816, 0x1122);
    word(0x818, 0x7001);
    word(0x81a, 0x0120);
    word(0x81c, 0x3344);

    for (unsigned i = 0; i < 12; ++i) {
        word(0x834 - 2 * i, uint16_t(0x5000 + i));
    }

    const SegmentCache caches[] = {
        {0x210001, 0x1234, 0x93}, {0x023000, 0x5678, 0x9b},
        {0x017000, 0xffff, uint8_t(protectedMode ? 0xd3 : 0x93)}, {0x110001, 0x2345, 0x93},
        {0x034500, 0x004f, 0x00}, {0x043200, 0x007f, 0x82},
        {0x067800, 0x03ff, 0x00}, {0x076500, 0x002b, 0x83}
    };

    unsigned address = 0x836;

    for (const auto& cache : caches) {
        word(address, uint16_t(*cache.base));
        word(address + 2, uint16_t((*cache.base >> 16) | (*cache.access << 8)));
        word(address + 4, *cache.limit);
        address += 6;
    }

    host.load(0x23120, {0xa1, 0x24, 0x00, 0xf4}); // MOV AX,[0024h] / HLT
    word(0x110025, 0xa286);

    CalibratedCpu cpu;
    auto initial = cpu.resetState();

    if (protectedMode) {
        initial.regs[23] = 0xfff1;
    }

    cpu.reset(initial);

    while (!cpu.instructionCount() && cpu.cycle() < 2000) {
        cpu.clockFast(host);
    }

    assert(cpu.instructionCount() == 1);
    const auto& state = cpu.state();

    for (unsigned i = 0; i < 12; ++i) {
        assert(state.regs[i] == 0x5000 + i);
    }

    assert(state.regs[12] == 0x3344 && state.regs[13] == 0x0120);
    assert(state.regs[14] == (protectedMode ? 0x7003 : 0x0003));
    assert(state.regs[15] == 0x1122 && state.regs[24] == 0xbeef);
    assert(state.regs[23] == (protectedMode ? 0xfffb : 0xfffa));
    assert(state.privilegeLevel == (protectedMode ? 2 : 0));
    assert(state.codeTransferMetadata == caches[1].limit);

    for (unsigned i = 0; i < 4; ++i) {
        assert(state.segmentCaches[i] == caches[i]);
    }

    assert(state.globalTable == caches[4] && state.localTable == caches[5]);
    assert(state.interruptTable == caches[6] && state.taskState == caches[7]);

    unsigned next = 0x800;

    for (const auto& access : host.accesses) {
        if (access.fetch) {
            continue;
        }
        assert(!access.io && !access.write && access.bytes == 2 && access.address == next);
        next += 2;
    }

    assert(next == 0x866);

    if (!protectedMode) {
        while (!cpu.halted() && cpu.cycle() < 3000) {
            cpu.clockFast(host);
        }
        assert(cpu.halted() && cpu.state().regs[0] == 0xa286);
    }
}

static void rejectUnprivilegedLoadAll() {
    TestHost host;
    host.load(0xfffff0, {0x0f, 0x05});
    CalibratedCpu cpu;
    auto initial = cpu.resetState();
    initial.regs[23] = 0xfff1;
    initial.privilegeLevel = 3;
    initial.segmentCaches[1].access = 0xfb;
    initial.interruptTable = {0x18000, 0x7ff, 0};
    cpu.reset(initial);

    // The first operand access must be to the #GP gate, before any image read.
    for (unsigned i = 0; i < 500; ++i) {
        cpu.clockFast(host);
        if (!host.accesses.empty() && !host.accesses.back().fetch) {
            const auto& access = host.accesses.back();
            assert(!access.io && !access.write && access.address / 8 == 0x18000 / 8 + 13);
            return;
        }
    }
    assert(false && "LOADALL failed to enter #GP");
}

int main() {
    rejectUnprivilegedLoadAll();
    for (unsigned waits : {0u, 1u, 4u}) {
        loadAll(waits, false);
        loadAll(waits, true);
    }
}
