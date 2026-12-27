// SPDX-License-Identifier: MIT
// Copyright (C) 2026-2027 Daniel Balsom
#pragma once
#include "constants.h"

#include "Inline.h"

namespace marty::mc286 {
// Constant microcode selectors are resolved by the compiler at each call site.
inline uint16_t ExecutionUnit::reg(unsigned index) const {
    return readRegister(index).require(0xFFFF);
}

inline const RegisterView& ExecutionUnit::checkedView(const std::optional<RegisterView>& operand) {
    if (!operand) { unsupported("instruction operand is not a register"); }

    if (operand->index >= 8 ||
        !((operand->width == 16 && operand->shift == 0) ||
          (operand->width == 8 && (operand->shift == 0 || operand->shift == 8))))
        { unsupported("invalid instruction-unit register view"); }

    return *operand;
}

inline uint16_t ExecutionUnit::view(const std::optional<RegisterView>& operand) const {
    const auto& v = checkedView(operand);
    return (reg(v.index) >> v.shift) & (v.width == 8 ? 255 : 65535);
}

MC286_FORCE_INLINE uint16_t ExecutionUnit::Sample::require(uint16_t mask) const {
    if ((knownMask & mask) != mask)
        { unknown(knownMask, mask); }

    return bits;
}

inline ExecutionUnit::Sample ExecutionUnit::readRegister(unsigned index) const {
    if (!current.regs.at(index)) { unknownRegister(index); }

    return {*current.regs[index], current.regKnownMasks[index]};
}

MC286_FORCE_INLINE ExecutionUnit::Sample ExecutionUnit::readSource(unsigned selector) const {
    if (selector <= 0x1A || selector == 0x2D) {
        return readRegister(selector);
    }

    switch (selector) {
        case 0x1B: {
            // Clear the selector's RPL and TI bits in X0 to obtain the byte offset within the descriptor table.
            return {uint16_t(readRegister(0x1A).require(0xFFFF) & 0xFFF8)};
        }
        case 0x1D: return {0};
        case 0x1F: return {0xFFFF};
        case 0x20: { const auto ax=readRegister(0);return {uint16_t(ax.bits&255),uint16_t(ax.knownMask&255)}; }
        case 0x24: { const auto ax=readRegister(0);return {uint16_t(ax.bits>>8),uint16_t(ax.knownMask>>8)}; }
        case 0x2A:
            if (!current.sigma) { unsupported("SIGMA before an ALU result"); }

            return {*current.sigma, current.sigmaKnownMask};
        case 0x2B:
            // Replicate the sign bit of SIGMA at the current operand width across the result.
            if (!current.sigma) { unsupported("SIGN_RESULT before an ALU result"); }

            if (operandWidth() != 8 && operandWidth() != 16)
                { unsupported("SIGN_RESULT width unresolved"); }

            return {uint16_t((Sample{*current.sigma, current.sigmaKnownMask}.require(
                uint16_t(1u << (operandWidth() - 1))) >> (operandWidth() - 1)) & 1 ? 0xFFFF : 0)};
        case 0x2C: {
            const auto immediate = instruction.immediate(immediateCursor);

            if (!immediate) { unsupported("INST_DATA without a decoded immediate"); }

            if (instruction.synthesized.immediateZeroExtended){
                if (*immediate>255){ unsupported("invalid byte immediate widening input"); }

                return {*immediate};
            }

            return {*immediate, uint16_t(operandWidth() == 8 ? 0xFF : 0xFFFF)};
        }
        case 0x2E: return {instruction.nextIp()};
        case 0x30:
            // BC08 and BC0B will accept the next queued bus read. Other reads will
            // reuse the last value in OPR_R, even if a newer reply is waiting.
            if (!current.regs[0x30]) { unsupported("OPR_R before an accepted response"); }

            return {*current.regs[0x30], current.regKnownMasks[0x30]};
        case 0x3A: return readRegister(instruction.segment());
        case 0x3B:
            if (!instruction.synthesized.issue.effectiveOffset) { unsupported("EA_INPUT without a decoded address"); }

            return {*instruction.synthesized.issue.effectiveOffset};
        case 0x35:
            if (!current.regs[0x35]){ unsupported("BIU_DATA before an internal read reply"); }

            return {*current.regs[0x35],current.regKnownMasks[0x35]};
        case 0x3C: {
            // Read register indexed by COUNT_TMP (decrement happens once per microstep).
            const unsigned index = reg(0x2D);

            if (index>0x1A){ unsupported("indexed source outside known register image"); }

            return readRegister(index);
        }
        case 0x3D:
            if (!instruction.segmentRegister() || *instruction.segmentRegister() < 8 || *instruction.segmentRegister() > 11)
                { unsupported("SEG_OP requires known IU segment-register selection"); }

            return readRegister(*instruction.segmentRegister());
        case 0x3E: case 0x3F: {
            const auto& operand = instructionOperands[selector == 0x3E ? 0 : 1];
            return {view(operand), uint16_t(checkedView(operand).width == 8 ? 0xFF : 0xFFFF)};
        }
        default: unsupported("source selector " + hex(selector, 2));
    }
}

MC286_FORCE_INLINE ExecutionUnit::Sample ExecutionUnit::readRSource(unsigned selector) const {
    if (selector == 0x00) { return readSource(0x00); }

    if (selector == 0x03) { return readSource(0x03); } // BX input to address adder (always 16-bit).

    if (selector == 0x04) { return readSource(0x04); } // SP input for call-gate parameter copies.

    if (selector == 0x10) { return readSource(0x20); }

    if (selector == 0x14) { return readSource(0x24); }

    if (selector == 0x09) { return readSource(0x2C); }

    if (selector == 0x0A) { return readSource(0x10); } // X9

    if (selector == 0x0B) { return readSource(0x11); } // X8 (RET SP adjustment)

    if (selector == 0x0C) { return readSource(0x12); } // X7 (incoming outer SP)

    if (selector == 0x0E) { return readSource(0x14); } // X5 (saved return-frame offset)

    if (selector == 0x1C) { return readSource(0x3E); } // IU operand 0 (shared by register divide)

    if (selector == 0x1D) { return readSource(0x3F); }

    if (selector == 0x1F) { return {0}; }

    // Constant ROM entries are always full 16-bit values.
    if (selector >= 0x20 && selector < 0x40)
        { return {data::constants[(selector & 31) ^ data::constant_index_xor]}; }

    unsupported("ALU R selection " + hex(selector, 2));
}

MC286_FORCE_INLINE void ExecutionUnit::writeDestination(unsigned selector, Sample value, FlagsWrite flagsWrite) {
    if (selector==0x1B) {
        current.regs[0x1A]=value.require(0xFFFF);
        current.regKnownMasks[0x1A]=0xFFFF;
        return;
    }

    if (selector==0x3C){
        const unsigned index = readSource(0x2D).require(0xFFFF);
        if (sequencerFlags.loadAll) {
            loadAllRegister(index, value);
            return;
        }
        if (index >= 8 && !(sequencerFlags.taskSwitchActive && index <= 0x0C)) {
            unsupported("indexed destination outside supported register bank");
        }
        current.regs[index]=value.require(0xFFFF);current.regKnownMasks[index]=0xFFFF;
        return;
    }

    if (selector==0x2A){
        if (!instruction.segmentRegister()||*instruction.segmentRegister()<8||*instruction.segmentRegister()>11)
            { unsupported("SEG_OP destination requires known IU segment selection"); }

        selector=*instruction.segmentRegister();
    }

    if (selector == 0x35 || selector == 0x30) {
        // Address register write: MD30 targets ES, MD35 targets the active operand segment.
        current.addressOffset = value.require(0xFFFF);
        current.addressSegment = selector == 0x30 ? 8 : instruction.segment();
        return;
    }

    if (selector == 0x2F) {
        current.regs[0x2F] = value.bits;
        current.regKnownMasks[0x2F] = value.knownMask;
        return;
    }

    if (selector == 0x17) {
        // LMSW will update only MSW[3:0] and cannot clear PE once set.
        // SMSW will return ones in MSW[15:4].
        const auto old = readSource(0x17).require(1);
        current.regs[0x17] = uint16_t(0xFFF0u | (value.require(0x0F) & 0x0Fu) | (old & 1u));
        current.regKnownMasks[0x17] = 0xFFFF;
        return;
    }

    if (selector == 0x3D) {
        // Masked 5-bit alias of COUNT_TMP (used by ENTER nesting level and call-gate word count).
        current.regs[0x2D] = uint16_t(value.require(0x1F) & 0x1F);
        current.regKnownMasks[0x2D] = 0xFFFF;
        return;
    }

    if (selector == 0x2D || (selector >= 0x10 && selector <= 0x16) ||
        (selector >= 0x18 && selector <= 0x1C)) {
        // Preserve per-bit validity masks when storing into internal scratch registers.
        current.regs[selector] = value.bits;
        current.regKnownMasks[selector] = value.knownMask;
        return;
    }

    if (selector == 0x2E) {
        // FLAGS_LOW (SAHF): updates SF/ZF/AF/PF/CF, forces bit 1 high, and keeps the high byte intact.
        current.regs[0x0E] = uint16_t((reg(0x0E) & 0xFF00u) | (value.require(0xD5) & 0xD5u) | 2u);
        current.regKnownMasks[0x0E] = 0xFFFF;
        return;
    }

    if (selector == 0x0E) {
        // POPF writes FLAGS at the instruction boundary (RNI). The old IF determines whether INTR
        // can be accepted at that boundary. The interrupt frame saves the new FLAGS.
        if (flagsWrite == FlagsWrite::RestoreAtRni && current.interrupts) {
            sequencerFlags.flagsBeforeRniWrite = readSource(0x0E);
        }

        const auto publish = [&](uint16_t result) {
            current.regs[0x0E] = result;
            current.regKnownMasks[0x0E] = 0xFFFF;

            // IRET restores FLAGS before the instruction boundary. If it clears IF, discard the latched
            // INTR so a later STI cannot revive a withdrawn request.
            if (flagsWrite == FlagsWrite::RestoreBeforeRni && current.interrupts && !(result & 0x200)) {
                current.interrupts->retainedIntr = false;
            }
        };

        if (operandWidth() != 16) { unsupported("FLAGS destination requires word width"); }

        if (readSource(0x17).require(1) & 1) {
            if (flagsWrite == FlagsWrite::Rollback || (sequencerFlags.taskSwitchActive && (sequencerFlags.taskFlagsLoad || flagsWrite == FlagsWrite::TaskSource))) {
                publish(uint16_t((value.require(0x7FD5)&0x7FD5)|2));
                return;
            }

            if (flagsWrite != FlagsWrite::Privileged && flagsWrite != FlagsWrite::RestoreAtRni &&
                flagsWrite != FlagsWrite::RestoreBeforeRni) {
                unsupported("protected FLAGS write outside ordinary pop completion unresolved");
            }

            if (!current.privilegeLevel || *current.privilegeLevel>3) {
                unsupported("protected FLAGS write requires known CPL");
            }

            // Intel 286 PRM 3.11.1: IOPL changes require CPL == 0; IF changes
            // require CPL <= previous IOPL. NT stays writable at any CPL.
            uint16_t preserved=0, mask=0x7FD5;

            if (*current.privilegeLevel) {
                const auto old=readSource(0x0E);
                preserved=old.require(0x3000)&0x3000;
                mask&=uint16_t(~0x3000);

                if (*current.privilegeLevel>((preserved>>12)&3)) {
                    preserved|=old.require(0x0200)&0x0200;
                    mask&=uint16_t(~0x0200);
                }
            }

            publish(uint16_t((value.require(mask)&mask)|preserved|2));
            return;
        }

        publish(uint16_t((value.require(0x0FD5) & 0x0FD5) | 2));
        return;
    }

    if (!ordinaryDestination(selector)) { unsupported("destination selector " + hex(selector, 2)); }

    RegisterView target{selector, 0, 16};

    if (selector == 0x20 || selector == 0x24) { target = {0, selector == 0x24 ? 8u : 0u, 8}; }

    if (selector == 0x3E || selector == 0x3F) {
        const auto& operand = instructionOperands[selector == 0x3F ? 0 : 1];
        target = checkedView(operand);
    }

    if (target.width == 16) { current.regs[target.index] = value.require(0xFFFF); }
    else {
        const uint16_t mask = uint16_t(0xFFu << target.shift);
        current.regs[target.index] = uint16_t((reg(target.index) & ~mask) |
                                         ((value.require(0xFF) << target.shift) & mask));
    }

    current.regKnownMasks[target.index] = 0xFFFF;

    if (selector == 0x0D) { ipWritten = true; }
}

} // namespace marty::mc286

