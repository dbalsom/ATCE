// SPDX-License-Identifier: MIT
// Copyright (C) 2026-2027 Daniel Balsom
#include "IuDecoder.h"
#include "Control.h"

namespace marty::mc286 {

IuAction iuAction(IuState state) {
    switch (state) {
        case IuState::Opcode: 
        case IuState::PrefixOpcode:
            return IuAction::Opcode;
        case IuState::GroupF6: 
        case IuState::GroupF7:
        case IuState::Modrm: 
        case IuState::ModrmImm8:
        case IuState::ModrmSignedImm8: 
        case IuState::ModrmImm16:
        case IuState::ShiftModrm: 
        case IuState::GroupFeFf:
            return IuAction::Modrm;
        case IuState::FirstLow:
        case IuState::FirstLowThenImm8:
        case IuState::FirstLowThenImm16: 
        case IuState::FirstLowThenSignedImm8:
        case IuState::FirstSignedByte: 
        case IuState::FirstSignedByteThenImm8:
        case IuState::FirstSignedByteThenImm16: 
        case IuState::FirstSignedByteThenSignedImm8:
            return IuAction::FirstLow;
        case IuState::FirstHigh: 
        case IuState::FirstHighThenImm8:
        case IuState::FirstHighThenImm16: 
        case IuState::FirstHighThenSignedImm8:
            return IuAction::FirstHigh;
        case IuState::FirstExtend: 
        case IuState::FirstExtendThenImm8:
        case IuState::FirstExtendThenImm16: 
        case IuState::FirstExtendThenSignedImm8:
            return IuAction::FirstExtend;
        case IuState::SecondByte: 
        case IuState::SecondLow: 
        case IuState::SecondSignedByte:
            return IuAction::SecondLow;
        case IuState::SecondHigh:
            return IuAction::SecondHigh;
        case IuState::SecondExtend:
            return IuAction::SecondExtend;
        case IuState::Unassigned:
            return IuAction::Unassigned;
    }
    unsupported("invalid IU state code");
}

void IuDecoder::finishStructure() {
    if (entries[0].bits != entries[1].bits || entries[0].invalidEncoding != entries[1].invalidEncoding) {
        unsupported("IU entry selection requires known PE input");
    }

    decoded.entry = entries[0].bits;
    decoded.invalidEncoding = entries[0].invalidEncoding;

    // Invalid encodings still finish their PLA02 byte states (for example,
    // 0x64..0x67 transition to SecondByte and advance IP by 2 bytes).
    if (decoded.invalidEncoding) {
        done = currentState == IuState::Opcode || currentState == IuState::PrefixOpcode ||
            currentState == IuState::Unassigned;
        return;
    }

    if (!(decoded.opcodeControls & 0x400) && !decoded.modrm) {
        unsupported("IU structural completion unresolved");
    }

    done = currentState == IuState::Opcode;
}

bool IuDecoder::needsByte() const {
    if (done) {
        return false;
    }

    const auto capture = action();

    if (capture == IuAction::Unassigned) {
        unsupported("unresolved IU state " + hex(unsigned(currentState), 2));
    }

    return decoded.length < 10 && capture != IuAction::FirstExtend && capture != IuAction::SecondExtend;
}

bool IuDecoder::clock(std::optional<uint8_t> byte, const IuPlas& plas) {
    if (done) {
        unsupported("IU formatter advanced after publication");
    }

    const auto capture = action();
    
    if (decoded.length >= 10 && capture != IuAction::FirstExtend && capture != IuAction::SecondExtend) {
        // The decoder has consumed ten bytes and still needs another. Report the length fault before reading it.
        decoded.lengthFault = true;
        done = true;
        return true;
    }
    
    if (capture == IuAction::Unassigned) {
        unsupported("unresolved IU state " + hex(unsigned(currentState), 2));
    }

    const bool consumed = capture != IuAction::FirstExtend && capture != IuAction::SecondExtend;

    if (consumed) {
        if (!byte) {
            unsupported("IU formatter requires a code byte");
        }

        lastByte = *byte;
        ++decoded.length;
    }

    auto transition = [&]() {
        const bool direct = capture == IuAction::Modrm && (lastByte & 0xC7) == 6;
        const auto input = iuControlInputs(unsigned(currentState), lastByte, decoded.escaped, direct);
        const auto output = plas.control.at(input);
        barrierLatch = barrierLatch || bool(output & 0x20);

        if (traceHistory) {
            decoded.steps.push_back({unsigned(currentState), lastByte, decoded.length, consumed, uint16_t(input), output});
        }

        // Each time O4 is asserted, latch the low six bits of the current byte as the ARITH/JUMP field.
        if (output & 0x40) {
            arithJumpLatch = IuField<6>::value(lastByte);
        }

        currentState = static_cast<IuState>(output & 31);
        currentAction = iuAction(currentState);
        return output;
    };

    auto recordEntry = [&](unsigned input0, unsigned input1) {
        const auto a = plas.entry.at(input0), b = plas.entry.at(input1);

        if (traceHistory) {
            decoded.entrySteps.push_back({uint16_t(input0), uint16_t(0xFFF & ~(input0 ^ input1)),
                a.bits, uint16_t(0x7FF & ~(a.bits ^ b.bits))});
        }

        return std::array<EntryPlaOutput, 2>{a, b};
    };
    
    if (capture == IuAction::Opcode) {
        const auto controls = transition();
        entries = recordEntry(iuOpcodeInputs(lastByte, decoded.escaped, decoded.repeatWhileZF.has_value(), protectedMode.value_or(false)),
                              iuOpcodeInputs(lastByte, decoded.escaped, decoded.repeatWhileZF.has_value(), protectedMode.value_or(true)));

        if (!(controls & 0x400) && currentState == IuState::PrefixOpcode && !entries[0].invalidEncoding && !entries[1].invalidEncoding) {
            switch (lastByte) {
                case 0x26: decoded.segmentOverride = 8; break;
                case 0x2E: decoded.segmentOverride = 9; break;
                case 0x36: decoded.segmentOverride = 10; break;
                case 0x3E: decoded.segmentOverride = 11; break;
                case 0xF0: decoded.lock = true; break;
                case 0xF2: case 0xF3: decoded.repeatWhileZF = bool(lastByte & 1); break;
                case 0x0F: decoded.escaped = true; break;
                case 0xF1: decoded.icePrefix = true; break;
                default: unsupported("unresolved IU prefix latch selection");
            }
            return false;
        }

        decoded.opcode = lastByte;
        decoded.opcodeControls = controls;
        decoded.width = !(controls & 0x200) ||
            (lastByte & ((controls & 0x100) ? 8 : 1)) ? 16 : 8;

        if (action() != IuAction::Modrm) {
            finishStructure();
        }
    } else if (capture == IuAction::Modrm) {
        decoded.modrm = lastByte;
        decoded.modrmControls = transition();
        const auto before = entries;
        const auto input0 = iuFeedbackInputs(entries[0].bits & 63, lastByte, decoded.escaped);
        const auto input1 = iuFeedbackInputs(entries[1].bits & 63, lastByte, decoded.escaped);

        if (!before[0].invalidEncoding || !before[1].invalidEncoding) {
            entries = recordEntry(input0, input1);

            for (unsigned n = 0; n < 2; ++n) {
                if (before[n].invalidEncoding) {
                    entries[n] = before[n];
                }
            }
        }

        if (!(decoded.modrmControls & 0x400)) {
            unsupported("IU ModR/M structural completion unresolved");
        }

        finishStructure();
    } else {
        if (++literalTransitions > 32) {
            unsupported("IU literal-state transition limit reached");
        }

        switch (capture) {
            case IuAction::FirstLow:
                decoded.first = uint16_t(lastByte); break;
            case IuAction::FirstHigh:
                if (!decoded.first) {
                    unsupported("IU first high byte without low byte");
                }

                decoded.first = uint16_t(*decoded.first | (lastByte << 8)); break;
            case IuAction::SecondLow:
                decoded.second = uint16_t(lastByte); break;
            case IuAction::SecondHigh:
                if (!decoded.second) {
                    unsupported("IU immediate high byte without low byte");
                }

                decoded.second = uint16_t(*decoded.second | (lastByte << 8)); break;
            case IuAction::FirstExtend:
                if (!decoded.first) {
                    unsupported("IU first extension without low byte");
                }

                decoded.first = uint16_t(*decoded.first | ((*decoded.first & 0x80) ? 0xFF00 : 0)); break;
            case IuAction::SecondExtend:
                if (!decoded.second) {
                    unsupported("IU immediate extension without low byte");
                }

                decoded.second = uint16_t(*decoded.second | ((*decoded.second & 0x80) ? 0xFF00 : 0)); break;
            default: 
                unsupported("unresolved IU literal capture state " + hex(unsigned(currentState), 2));
        }
        
        if (transition() & 0x7E0) {
            unsupported("unresolved IU literal control outputs");
        }

        if (currentState == IuState::Opcode) {
            done = true;
        }
    }

    if (!done && action() == IuAction::Unassigned) {
        unsupported("unresolved IU next state " + hex(unsigned(currentState), 2));
    }
    
    return done;
}

} // namespace marty::mc286
