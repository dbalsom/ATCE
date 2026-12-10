// SPDX-License-Identifier: MIT
// Copyright (C) 2026-2027 Daniel Balsom
#pragma once
#include "IuPla.h"
#include "IuTypes.h"

namespace marty::mc286 {

// The decoder state values match the recovered five-bit PLA02 feedback codes.
// First* states assemble the literal stored in the instruction queue's DISP
// field; Second* states assemble the literal stored in IMM. The instruction
// determines how those field values are used.
enum class IuState : uint8_t {
    Opcode = 0x00, 
    PrefixOpcode = 0x01,
    GroupF6 = 0x02, 
    GroupF7 = 0x03,
    FirstLow = 0x04, 
    FirstLowThenImm8 = 0x05,
    FirstLowThenImm16 = 0x06, 
    FirstLowThenSignedImm8 = 0x07,
    FirstHigh = 0x08, 
    FirstHighThenImm8 = 0x09,
    FirstHighThenImm16 = 0x0A, 
    FirstHighThenSignedImm8 = 0x0B,
    FirstSignedByte = 0x0C, FirstSignedByteThenImm8 = 0x0D,
    FirstSignedByteThenImm16 = 0x0E, 
    FirstSignedByteThenSignedImm8 = 0x0F,
    Modrm = 0x10, 
    ModrmImm8 = 0x11, 
    ModrmSignedImm8 = 0x12, 
    ModrmImm16 = 0x13,
    Unassigned = 0x14,
    SecondByte = 0x15, 
    SecondLow = 0x16, 
    SecondSignedByte = 0x17,
    FirstExtend = 0x18, 
    FirstExtendThenImm8 = 0x19,
    FirstExtendThenImm16 = 0x1A, 
    FirstExtendThenSignedImm8 = 0x1B,
    ShiftModrm = 0x1C, 
    GroupFeFf = 0x1D,
    SecondHigh = 0x1E, 
    SecondExtend = 0x1F
};

enum class IuAction {
    Opcode, 
    Modrm, 
    FirstLow, 
    FirstHigh, 
    FirstExtend,
    SecondLow, 
    SecondHigh, 
    SecondExtend, 
    Unassigned
};

IuAction iuAction(IuState state);

// The instruction unit (IU) decodes each instruction with a five-bit PLA state machine,
// performing one state transition per clock plus one clock for sign extension.
// The IU retains this decoder until the instruction finishes assembling.
class IuDecoder {

public:
    explicit IuDecoder(std::optional<bool> pe, bool trace = true) : protectedMode(pe), traceHistory(trace) {}

    IuState state() const { return currentState; }
    IuAction action() const { return currentAction; }
    bool needsByte() const;
    bool complete() const { return done; }
    bool tracing() const { return traceHistory; }
    const FormattedInstruction& formatted() const { return decoded; }
    const IuField<6>& arithJump() const { return arithJumpLatch; }
    bool decoderBarrier() const { return barrierLatch; }
    std::optional<bool> mode() const { return protectedMode; }

private:
    friend class InstructionUnit;

    bool clock(std::optional<uint8_t> byte, const IuPlas& plas);
    void finishStructure();
    IuState currentState = IuState::Opcode;
    IuAction currentAction = IuAction::Opcode;
    bool done = false; // Set once assembly finishes.
    FormattedInstruction decoded;
    IuField<6> arithJumpLatch;
    bool barrierLatch = false; // Set when PLA02 asserts O5 (decoder barrier) during assembly.
    std::optional<bool> protectedMode;
    bool traceHistory = true;
    unsigned lastByte = 0, literalTransitions = 0;
    std::array<EntryPlaOutput, 2> entries{};
};

} // namespace marty::mc286
