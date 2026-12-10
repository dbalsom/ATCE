// SPDX-License-Identifier: MIT
// Copyright (C) 2026-2027 Daniel Balsom
#include "InstructionQueueEntry.h"
#include "State.h"
#include "Control.h"

namespace marty::mc286 {

unsigned InstructionQueueEntry::width() const {
    if (synthesized.injected) {
        return synthesized.injected->width;
    }

    if (!physical.controls.word) {
        unsupported("instruction FIFO W is unknown");
    }

    return synthesized.fixedBytePath || !*physical.controls.word ? 8 : 16;
}

uint16_t InstructionQueueEntry::nextIp() const {
    return uint16_t(synthesized.offset + physical.byteCount.require());
}

bool InstructionQueueEntry::lockPrefix() const {
    if (!physical.controls.lock) {
        unsupported("instruction FIFO LOCK is unknown");
    }

    return *physical.controls.lock;
}

std::optional<RegisterView> InstructionQueueEntry::operand(unsigned port) const {
    if (port > 1) {
        unsupported("invalid IU operand port");
    }

    if (synthesized.injected) {
        return port ? synthesized.injected->op1 : synthesized.injected->op0;
    }

    if (synthesized.directionSelectsOperands) {
        if (!physical.controls.direction) {
            unsupported("instruction FIFO DIR is unknown");
        }

        port ^= unsigned(*physical.controls.direction);
    }

    const auto route = port ? synthesized.op1 : synthesized.op0;
    unsigned index = route.index;
    switch (route.port) {
        case OperandPort::None: return std::nullopt;
        case OperandPort::Reg: index = physical.reg.require(); break;
        case OperandPort::ModrmRm:
            if (!synthesized.modrmAddress) {
                unsupported("synthesized ModR/M address selector is unavailable");
            }

            if ((*synthesized.modrmAddress >> 6) != 3) {
                return std::nullopt;
            }

            index = *synthesized.modrmAddress & 7;
            break;
        case OperandPort::Fixed: break;
    }
    const unsigned bits = width();
    return RegisterView{bits == 8 ? index & 3 : index, bits == 8 && index >= 4 ? 8u : 0u, bits};
}

unsigned InstructionQueueEntry::segment() const { return 8 + physical.seg.require(); }

std::optional<unsigned> InstructionQueueEntry::segmentRegister() const {
    if (synthesized.segmentRegisterFromReg) {
        return 8 + physical.reg.require();
    }

    return synthesized.fixedSegmentRegister;
}

std::optional<uint16_t> InstructionQueueEntry::immediate(unsigned cursor) const {
    if (!synthesized.immediatePortCount) {
        return std::nullopt;
    }

    if (!synthesized.immediateStream) {
        cursor = 0;
    }

    if (cursor >= synthesized.immediatePortCount) {
        unsupported("exhausted IU immediate-word stream");
    }

    switch (synthesized.immediatePorts[cursor]) {
        case ImmediatePort::Imm: return uint16_t(physical.imm.require());
        case ImmediatePort::Disp: return uint16_t(physical.disp.require(0xFFFF));
        case ImmediatePort::Zero: return 0;
        case ImmediatePort::CoprocessorCommand: return synthesized.coprocessorCommand;
    }
    unsupported("unknown IU literal port");
}

std::optional<bool> InstructionQueueEntry::repeatSense() const {
    return synthesized.loopCompareSense ? synthesized.loopCompareSense : physical.controls.repeatZero;
}

std::optional<bool> InstructionQueueEntry::multiplySigned() const {
    if (synthesized.injected) {
        return synthesized.injected->multiplySigned;
    }

    if (synthesized.multiply == MultiplyRoute::Unsigned) {
        return false;
    }

    if (synthesized.multiply == MultiplyRoute::Group) {
        const auto operation = physical.arithJump.require(0x38) >> 3;

        if (operation == 4 || operation == 5) {
            return operation == 5;
        }

        unsupported("captured multiply selector is unresolved");
    }

    return std::nullopt;
}

Alu InstructionQueueEntry::binaryAlu() const {
    if (synthesized.injected) {
        return synthesized.injected->alu;
    }

    constexpr Alu routes[] = {Alu::Add, Alu::Or, Alu::Adc, Alu::Sbb, Alu::And, Alu::Sub, Alu::Xor, Alu::Cmp};
    return routes[physical.arithJump.require(0x38) >> 3];
}

Alu InstructionQueueEntry::compareAlu() const {
    if (synthesized.injected) {
        return synthesized.injected->alu;
    }

    switch (physical.arithJump.require(0x38) >> 3) {
        case 7: return Alu::Cmp;
        case 0: case 1: case 5: return Alu::Test;
        default: unsupported("captured compare selector is unresolved");
    }
}

Alu InstructionQueueEntry::unaryAlu() const {
    if (synthesized.injected) {
        return synthesized.injected->alu;
    }

    constexpr Alu routes[] = {Alu::Inc, Alu::Dec, Alu::Not, Alu::Neg};
    const auto selector = physical.arithJump.require(0x38) >> 3;

    if (selector >= 4) {
        unsupported("captured unary selector is unresolved");
    }

    return routes[selector];
}

Alu InstructionQueueEntry::shiftAlu() const {
    if (synthesized.injected) {
        return synthesized.injected->alu;
    }

    constexpr Alu routes[] = {Alu::Rol, Alu::Ror, Alu::Rcl, Alu::Rcr, Alu::Shl, Alu::Shr, Alu::Shl, Alu::Sar};
    return routes[physical.arithJump.require(0x38) >> 3];
}

Alu InstructionQueueEntry::adjustAlu() const {
    if (synthesized.injected) {
        return synthesized.injected->alu;
    }

    return physical.arithJump.require(8) ? Alu::Sub : Alu::Add;
}

std::optional<unsigned> InstructionQueueEntry::condition() const {
    if (synthesized.injected) {
        return synthesized.injected->condition;
    }

    return physical.arithJump.require(15);
}

std::optional<BitControl> InstructionQueueEntry::bitControl() const {
    if (synthesized.injected) {
        return synthesized.injected->bitControl;
    }

    // Map normalized AJ04 ARITH/JUMP codes (Q[3:0]) to flag bit operations.
    const auto q = physical.arithJump.require(15);
    const auto action = (q & 1) ? BitAction::Set : BitAction::Clear;

    if ((q & 6) == 0) {
        return BitControl{14, 0, action};
    }

    if ((q & 6) == 2) {
        return BitControl{14, 9, action};
    }

    if ((q & 14) == 12) {
        return BitControl{14, 10, action};
    }

    if (q == 5) {
        return BitControl{14, 0, BitAction::Toggle};
    }

    if (q == 6) {
        return BitControl{23, 3, BitAction::Clear};
    }

    return std::nullopt;
}

void bindInstruction(InstructionQueueEntry& q, const State& state) {
    if (q.synthesized.lengthFault) {
        if (!q.synthesized.protectedMode.has_value()) {
            unsupported("unknown-mode instruction-length fault delivery unresolved");
        }

        (void)q.physical.byteCount.require();
        return;
    }

    (void)q.entry();
    (void)q.nextIp();
    (void)q.lockPrefix();

    if (q.width() != 8 && q.width() != 16) {
        unsupported("unsupported instruction width");
    }

    if (q.synthesized.injected) {
        return; // Testbench ports are supplied directly.
    }

    if (!q.synthesized.unsupportedReason.empty()) {
        unsupported(q.synthesized.unsupportedReason);
    }

    if (q.synthesized.hasDisp) {
        (void)q.physical.disp.require(0xFFFF);
    }

    if (q.synthesized.hasImm) {
        (void)q.physical.imm.require();
    }

    (void)q.operand(0);
    (void)q.operand(1);
    (void)q.segmentRegister();

    if (q.synthesized.usesSegment) {
        (void)q.segment();
    }

    auto reg = [&](unsigned index) {
        if (!state.regs[index] || state.regKnownMasks[index] != 0xFFFF) {
            unsupported("missing initial register lanes " + hex(index, 2));
        }

        return *state.regs[index];
    };
    std::optional<uint16_t> address;

    if (q.synthesized.address == InstructionQueueEntry::AddressRoute::Displacement) {
        address = uint16_t(q.physical.disp.require(0xFFFF));
    } else if (q.synthesized.address == InstructionQueueEntry::AddressRoute::Modrm) {
        if (!q.synthesized.modrmAddress) {
            unsupported("synthesized ModR/M address selector is unavailable");
        }

        const auto m = *q.synthesized.modrmAddress;

        if ((m >> 6) != 3) {
            uint16_t offset = 0;
            switch (m & 7) {
                case 0: offset = reg(3) + reg(6); break;
                case 1: offset = reg(3) + reg(7); break;
                case 2: offset = reg(5) + reg(6); break;
                case 3: offset = reg(5) + reg(7); break;
                case 4: offset = reg(6); break;
                case 5: offset = reg(7); break;
                case 6:
                    if ((m >> 6) != 0) {
                        offset = reg(5);
                    }

                    break;
                case 7: offset = reg(3); break;
            }

            if (q.synthesized.hasDisp) {
                offset += uint16_t(q.physical.disp.require(0xFFFF));
            }

            address = offset;
        }
    }

    q.synthesized.issue.effectiveOffset = address;
}

} // namespace marty::mc286
