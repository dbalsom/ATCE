// SPDX-License-Identifier: MIT
// Copyright (C) 2026-2027 Daniel Balsom
#include "Decode.h"
#include "Control.h"

namespace marty::mc286 {

InstructionQueueEntry decode(const std::vector<uint8_t>& code, const State& initial, const IuPlas& plas) {
    std::optional<bool> pe;

    if (initial.regs[23] && (initial.regKnownMasks[23] & 1)) {
        pe = bool(*initial.regs[23] & 1);
    }

    auto entry = queueInstruction(code, pe, plas);

    if (!initial.regs[13] || initial.regKnownMasks[13] != 0xFFFF) {
        unsupported("missing initial register lanes 0D");
    }

    entry.synthesized.offset = *initial.regs[13];
    bindInstruction(entry, initial);

    return entry;
}

void synthesizeInstruction(InstructionQueueEntry& q, const FormattedInstruction& f) {
    // Decode operand selections and addressing modes that the PLA outputs do not specify.
    using Port = InstructionQueueEntry::OperandPort;
    using Literal = InstructionQueueEntry::ImmediatePort;
    using Address = InstructionQueueEntry::AddressRoute;
    auto& s = q.synthesized;

    s.hasDisp = f.first.has_value();
    s.hasImm = f.second.has_value();
    s.invalidEncoding = f.invalidEncoding;

    if (f.invalidEncoding) {
        return;
    }

    const unsigned op = f.escaped ? 0x0F : f.opcode;

    auto literal = [&](Literal port) {
        if (port == Literal::Imm && !s.hasImm) {
            unsupported("IU immediate port unavailable");
        }

        if (port == Literal::Disp && !s.hasDisp) {
            unsupported("IU first literal port unavailable");
        }

        if (s.immediatePortCount >= s.immediatePorts.size()) {
            unsupported("IU immediate port capacity exceeded");
        }

        s.immediatePorts[s.immediatePortCount++] = port;
    };

    auto segment = [&]() {
        s.usesSegment = true;

        if (!q.physical.seg.known) {
            q.physical.seg = IuField<2>::value(f.segmentOverride.value_or(11) - 8);
        }
    };

    auto modrm = [&](bool direction) {
        if (!f.modrm) {
            unsupported("IU ModR/M port unavailable");
        }

        s.modrmAddress = uint8_t(*f.modrm & 0xC7);
        s.address = Address::Modrm;
        s.op0 = {Port::ModrmRm};
        s.op1 = {Port::Reg};
        s.directionSelectsOperands = direction;

        if ((*f.modrm >> 6) != 3) {
            segment();
        }
    };

    try {
        if (op == 0x0F) {
            if (f.opcode != 5 && f.opcode != 6) {
                if (f.opcode > 3) {
                    s.unsupportedReason = "two-byte instruction-unit opcode " + hex(f.opcode, 2);
                    return;
                }

                modrm(false);

                if (f.opcode<2) { s.op1 = {}; }

                const auto extension = q.physical.reg.require();

                if (f.opcode==0) {
                    if (extension > 5) {
                        s.unsupportedReason = "system group 0F00 extension " + std::to_string(extension);
                    }
                } else if (f.opcode==1 && extension > 4 && extension != 6) {
                    s.unsupportedReason = "system group 0F01 extension " + std::to_string(extension);
                }
            }
        } else if (op == 0xF5 || (op >= 0xF8 && op <= 0xFD)) {
            // AJ04 reads the ARITH/JUMP field directly.
        } else if (op == 0x86 || op == 0x87) {
            modrm(false);
        } else if (op >= 0x90 && op <= 0x97) {
            s.op0 = {Port::Fixed, 0}; s.op1 = {Port::Reg};
        } else if (f.opcodeControls & 0x80) {
            s.fixedSegmentRegister = 8 + (op >> 3);
        } else if (op == 0x8E || op == 0x8C) {
            modrm(false); s.segmentRegisterFromReg = true; s.op1 = {};
        } else if (op == 0xC4 || op == 0xC5 || op == 0x8D) {
            modrm(false);
        } else if (op == 0xD7) {
            s.fixedBytePath = true; segment();
        } else if (op >= 0xD8 && op <= 0xDF) {
            modrm(false);
            // For ESC, the opcode and ModR/M byte encode an 80287 command. Clear the CPU register operands.
            s.op0 = {}; s.op1 = {};
            s.coprocessorCommand = uint16_t(op | (*f.modrm << 8));
            literal(Literal::CoprocessorCommand);
        } else if (op >= 0x88 && op <= 0x8B) {
            modrm(true);
        } else if (op >= 0xB0 && op <= 0xBF) {
            s.op0 = {Port::Reg}; literal(Literal::Imm);
        } else if (op == 0xC6 || op == 0xC7) {
            modrm(false); literal(Literal::Imm);
        } else if (op >= 0xA0 && op <= 0xA3) {
            s.op1 = {Port::Fixed, 0}; s.address = Address::Displacement; segment();
        } else if ((op >= 0xA4 && op <= 0xA7) || (op >= 0xAA && op <= 0xAF)) {
            s.op1 = {Port::Fixed, 0}; segment();
        } else if (op >= 0x6C && op <= 0x6F) {
            segment();
        } else if (op == 0xD4 || op == 0xD5) {
            s.fixedBytePath = true; literal(Literal::Imm); s.immediateZeroExtended = true;
            s.multiply = InstructionQueueEntry::MultiplyRoute::Unsigned;
        } else if (op == 0x69 || op == 0x6B) {
            modrm(false); literal(Literal::Imm);
        } else if (op == 0x98 || op == 0x99 || op == 0x9B || op == 0xF4) {
            // The microcode selects the operands directly for these opcodes.
        } else if (op == 0x9E || op == 0x9F || op == 0x27 || op == 0x2F || op == 0x37 || op == 0x3F) {
            s.fixedBytePath = true;
        } else if (op < 0x40 && (op & 7) <= 3) {
            modrm(true);
        } else if (op < 0x40 && ((op & 7) == 4 || (op & 7) == 5)) {
            s.op1 = {Port::Fixed, 0}; literal(Literal::Imm);
        } else if (op >= 0x80 && op <= 0x83) {
            modrm(false); literal(Literal::Imm);
        } else if (op == 0x84 || op == 0x85) {
            modrm(false);
        } else if (op == 0xA8 || op == 0xA9) {
            s.op1 = {Port::Fixed, 0}; literal(Literal::Imm);
        } else if (op >= 0x40 && op <= 0x5F) {
            s.op0 = {Port::Reg};
        } else if (op == 0x60 || op == 0x61 || op == 0x9C || op == 0x9D || op == 0xC9) {
            // The microcode selects the operands directly for these opcodes.
        } else if (op == 0x68 || op == 0x6A) {
            literal(Literal::Imm);
        } else if (op == 0x8F) {
            modrm(false); s.op1 = {};
        } else if (op >= 0x70 && op <= 0x7F) {
            literal(Literal::Disp);
        } else if (op == 0xC8) {
            s.immediateStream = true; literal(Literal::Imm); literal(Literal::Disp);
        } else if (op == 0xEA || op == 0x9A) {
            s.immediateStream = true; literal(Literal::Disp); literal(Literal::Imm);
        } else if (op == 0xC2 || op == 0xC3 || op == 0xCA || op == 0xCB) {
            literal(s.hasImm ? Literal::Imm : Literal::Zero);
        } else if (op == 0xE8 || op == 0xE9 || op == 0xEB) {
            literal(Literal::Disp);
        } else if (op == 0xFE || op == 0xFF) {
            modrm(false); s.op1 = {};
        } else if (op == 0xC0 || op == 0xC1 || (op >= 0xD0 && op <= 0xD3)) {
            modrm(false); s.op1 = {};

            if (s.hasImm) {
                literal(Literal::Imm);
            }
        } else if (op == 0xD6) {
            // SALC uses AL and CF directly in microcode.
        } else if (op == 0xCF) {
            // Protected-mode IRET shares the RET stack-adjustment microcode and consumes a zero immediate.
            if (s.protectedMode == true) { literal(Literal::Zero); }

            if (!s.protectedMode) { unsupported("IRET requires known mode"); }
        } else if (op == 0xCC || op == 0xCD || op == 0xCE) {
            if (s.hasImm) {
                literal(Literal::Imm); s.immediateZeroExtended = true;
            }
        } else if ((op >= 0xE4 && op <= 0xE7) || (op >= 0xEC && op <= 0xEF)) {
            s.op0 = {Port::Fixed, 0}; s.op1 = {Port::Fixed, 0};

            if (s.hasImm) {
                literal(Literal::Imm); s.immediateZeroExtended = true;
            }
        } else if (op >= 0xE0 && op <= 0xE3) {
            literal(Literal::Disp);

            if (op < 0xE2) {
                s.loopCompareSense = bool(op & 1);
            }
        } else if (op == 0x62 || op == 0x63) {
            modrm(false);
        } else if (op == 0xF6 || op == 0xF7) {
            modrm(false); s.op1 = {};
            s.multiply = InstructionQueueEntry::MultiplyRoute::Group;

            if (q.physical.reg.require() <= 1) {
                literal(Literal::Imm);
            }
        } else {
            s.unsupportedReason = "instruction-unit operand controls for opcode " + hex(op, 2);
        }
    } catch (const Unsupported& error) {
        // Report the error only if the execution unit issues this instruction. A branch may discard it first.
        s.unsupportedReason = error.what();
    }
}

} // namespace marty::mc286
