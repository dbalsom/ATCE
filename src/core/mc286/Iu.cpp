// SPDX-License-Identifier: MIT
// Copyright (C) 2026-2027 Daniel Balsom
#include "Iu.h"
#include "Decode.h"
#include "Biu.h"
#include "Errors.h"
#include "Control.h"
#include "generated/pla_data.h"
#include <algorithm>

namespace marty::mc286 {

const IuPlas& iuPlas() {
    static const IuPlas tables{data::pla01_table, data::pla02_table};
    return tables;
}

unsigned iuOpcodeInputs(unsigned byte, bool escaped, bool repeat, bool protectedMode) {
    // I0..I11: 0 E !REP PE B7 B6 B5 B4 B3 B2 B1 B0.
    return (unsigned(escaped) << 10) | (unsigned(!repeat) << 9) |
        (unsigned(protectedMode) << 8) | byte;
}

unsigned iuFeedbackInputs(unsigned selector, unsigned modrm, bool escaped) {
    // I0..I11: 1 E !S0 M S5 S4 R2 R1 R0 S3 S2 S1.
    return 0x800 | (unsigned(escaped) << 10) | (unsigned(!(selector & 1)) << 9) |
        (unsigned((modrm >> 6) != 3) << 8) | ((selector & 0x30) << 2) |
        (((modrm >> 3) & 7) << 3) | ((selector >> 1) & 7);
}

unsigned iuControlInputs(unsigned state, unsigned byte, bool escaped, bool direct) {
    // Source input-pair indices are zero-based; I0 is the most significant bit.
    static constexpr auto byteInputs = [] {
        std::array<uint16_t, 256> inputs{};
        constexpr unsigned pins[] = {11, 2, 4, 6, 8, 10, 12, 14}; // B7..B0

        for (unsigned value = 0; value < inputs.size(); ++value) {
            for (unsigned bit = 0; bit < 8; ++bit) {
                inputs[value] |= uint16_t(((value >> (7 - bit)) & 1) << (14 - pins[bit]));
            }
        }

        return inputs;
    }();
    static constexpr auto stateInputs = [] {
        std::array<uint16_t, 32> inputs{};

        for (unsigned value = 0; value < inputs.size(); ++value) {
            for (unsigned bit = 0; bit < 5; ++bit) {
                inputs[value] |= uint16_t(((value >> bit) & 1) << (13 - 2 * bit));
            }
        }

        return inputs;
    }();
    return byteInputs[byte & 255] | stateInputs[state & 31] |
        (unsigned(escaped) << 14) | (unsigned(direct) << 1);
}

namespace {
void capture(InstructionQueueEntry& q, const IuDecoder& formatter, uint16_t offset) {
    const auto& f = formatter.formatted();

    if (formatter.tracing()) { q.synthesized.diagnostics = f; }

    q.synthesized.offset = offset;
    q.synthesized.protectedMode = formatter.mode();

    if (!f.lengthFault) {
        q.physical.entryPoint = IuField<11>::value(f.entry);
    }

    q.physical.byteCount = IuField<4>::value(f.length);
    q.physical.controls.word = f.width == 16;
    q.physical.controls.lock = f.lock;
    q.physical.controls.repeatZero = f.repeatWhileZF;
    q.physical.arithJump = formatter.arithJump();
    q.synthesized.decoderBarrier = formatter.decoderBarrier();

    if (f.lengthFault) {
        q.synthesized.lengthFault = true;
        return;
    }

    if (f.icePrefix) {
        // Defer the 0xF1 ICE-prefix error until EU issue so speculative decode
        // past a branch or sentinel does not abort prematurely.
        q.synthesized.unsupportedReason = "ICE prefix not implemented";
        return;
    }

    if (f.modrm) {
        q.physical.reg = IuField<3>::value((*f.modrm >> 3) & 7);
        const unsigned mod = *f.modrm >> 6, rm = *f.modrm & 7;

        if (mod != 3) {
            const bool bp = rm == 2 || rm == 3 || (rm == 6 && mod != 0);
            q.physical.seg = IuField<2>::value(f.segmentOverride.value_or(bp ? 10 : 11) - 8);
        }

        if (!f.escaped && ((f.opcode < 0x40 && (f.opcode & 7) <= 3) ||
            (f.opcode >= 0x88 && f.opcode <= 0x8B))) {
            q.physical.controls.direction = bool(f.opcode & 2);
        }
    } else if (f.opcodeControls & 0x100) {
        q.physical.reg = IuField<3>::value(f.opcode & 7);
    }

    if (f.segmentOverride) {
        q.physical.seg = IuField<2>::value(*f.segmentOverride - 8);
    }

    if (f.first) {
        // Only the low 16 bits of DISP are used; bit 16 is left unknown.
        q.physical.disp = IuField<17>::value(*f.first, 0xFFFF);
    }

    if (f.second) {
        q.physical.imm = IuField<16>::value(*f.second);
    }

    // Leave the four-bit EA field, the USER flag, and unused queue bits unknown.
    synthesizeInstruction(q, f);
}
}

void InstructionUnit::clear() {
    for (auto& entry : entries) {
        entry.reset();
    }

    head = count = 0;
    partial.reset();
    partialOffset = 0;
}

void InstructionUnit::reset() {
    clear();
    elapsed = {};
    last.reset();
}

IuProgress InstructionUnit::recordCycle(bool trace, IuState before, IuProgress progress, bool consumed, bool barrierPublished) {
    if (trace) { last = IuCycle{elapsed.cycles, before, state(), iuAction(before), progress, consumed, barrierPublished}; }
    else { last.reset(); }

    ++elapsed.cycles;
    switch (progress) {
        case IuProgress::NeedBytes: ++elapsed.emptyStalls; break;
        case IuProgress::Full: ++elapsed.fullStalls; break;
        case IuProgress::Disabled: ++elapsed.disabledCycles; break;
        case IuProgress::Advanced: case IuProgress::Published:
            ++elapsed.transitions;

            if (consumed) {
                ++elapsed.bytes;
            } else {
                ++elapsed.internalCycles;
            }

            break;
    }
    return progress;
}

IuProgress InstructionUnit::clock(PrefetchQueue& queue, std::optional<bool> pe, const IuPlas& plas, bool enabled, bool trace) {
    const auto before = state();

    if (!enabled) {
        return recordCycle(trace, before, IuProgress::Disabled, false);
    }

    if (!partial && count == capacity) {
        return recordCycle(trace, before, IuProgress::Full, false);
    }

    const bool consumed = !partial || partial->needsByte();

    if (consumed && queue.empty()) {
        return recordCycle(trace, before, IuProgress::NeedBytes, false);
    }

    // Record the first byte's offset when starting an instruction so later bytes do not change its start IP.
    if (!partial) {
        partial.emplace(pe, trace);
        partialOffset = queue.entry(0).address;
    }

    const bool done = partial->clock(consumed ? std::optional<uint8_t>(queue.front()) : std::nullopt, plas);

    if (done) {
        auto& slot = entries[(head + count) % capacity];
        slot.emplace();
        capture(*slot, *partial, partialOffset);
    }

    if (consumed) {
        queue.pop_front();
    }

    if (done) {
        const bool barrier = partial->decoderBarrier();
        ++count;
        partial.reset();
        return recordCycle(trace, before, IuProgress::Published, consumed, barrier);
    }

    return recordCycle(trace, before, IuProgress::Advanced, consumed);
}

const InstructionQueueEntry& InstructionUnit::front() const {
    if (!count) {
        unsupported("empty instruction FIFO");
    }

    return *entries[head];
}
InstructionQueueEntry& InstructionUnit::front() {
    if (!count) { unsupported("empty instruction FIFO"); }

    return *entries[head];
}
const InstructionQueueEntry& InstructionUnit::back() const {
    if (!count) {
        unsupported("empty instruction FIFO");
    }

    return *entries[(head + count - 1) % capacity];
}
void InstructionUnit::pop() {
    (void)front();
    entries[head].reset();
    head = (head + 1) % capacity;
    --count;
}

InstructionQueueEntry queueInstruction(const std::vector<uint8_t>& code,
    std::optional<bool> protectedMode, const IuPlas& plas) {
    InstructionUnit iu;
    Biu biu;
    unsigned supplied = 0;
    while (!iu.size()) {
        if (supplied < code.size() && biu.prefetchQueue().freeSpace()) {
            const unsigned n = std::min(2u, std::min(biu.prefetchQueue().freeSpace(), unsigned(code.size() - supplied)));
            const auto request = biu.requestPrefetch(n);
            uint16_t response = code[supplied];

            if (n == 2) { response |= uint16_t(code[supplied + 1]) << 8; }

            if (!request || !biu.completePrefetch(*request, response)) {
                unsupported("single-instruction code supplier lost its request");
            }

            supplied += n;
        }

        if (iu.clock(biu.prefetchQueue(), protectedMode, plas) == IuProgress::NeedBytes) {
            unsupported("truncated instruction input");
        }
    }
    return iu.front();
}

FormattedInstruction formatInstruction(const std::vector<uint8_t>& code,
    std::optional<bool> protectedMode, const IuPlas& plas) {
    return queueInstruction(code, protectedMode, plas).synthesized.diagnostics;
}

} // namespace marty::mc286
