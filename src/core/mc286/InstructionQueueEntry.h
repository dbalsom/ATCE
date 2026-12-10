// SPDX-License-Identifier: MIT
// Copyright (C) 2026-2027 Daniel Balsom
#pragma once
#include "Instruction.h"
#include "IuTypes.h"
#include <array>
#include <string>

namespace marty::mc286 {

struct State;

// Decoded instruction FIFO entry passed from the IU to the EU.
struct InstructionQueueEntry {
    // Hardware queue fields matching US4442484 Figure 3.
    struct Physical {
        IuField<11> entryPoint;
        IuField<4> byteCount;
        struct Controls {
            std::optional<bool> word, lock, repeatZero, direction, user;
        } controls;
        IuField<3> reg;
        IuField<4> ea;
        IuField<16> imm;
        IuField<17> disp;
        IuField<2> seg;
        IuField<6> arithJump;
    } physical;

    enum class OperandPort { None, Reg, ModrmRm, Fixed };
    struct OperandRoute { OperandPort port = OperandPort::None; unsigned index = 0; };
    enum class AddressRoute { None, Modrm, Displacement };
    enum class ImmediatePort { Imm, Disp, Zero, CoprocessorCommand };
    enum class MultiplyRoute { Unknown, Group, Unsigned };

    // Emulator-side decoded metadata accompanying the hardware queue fields.
    struct Synthesized {
        // Operand and effective-address selectors (not live register values).
        OperandRoute op0, op1;
        bool directionSelectsOperands = false;
        std::optional<uint8_t> modrmAddress; // MOD and R/M only; REG comes from physical.reg.
        AddressRoute address = AddressRoute::None;
        bool usesSegment = false, segmentRegisterFromReg = false;
        std::optional<unsigned> fixedSegmentRegister;
        bool fixedBytePath = false; // Forces 8-bit operand width regardless of the W bit.
        std::array<ImmediatePort, 2> immediatePorts{}; // Order of immediate sources to consume.
        std::optional<uint16_t> coprocessorCommand; // ESC and ModR/M bytes sent to the 80287.
        unsigned immediatePortCount = 0;
        bool immediateStream = false, immediateZeroExtended = false;
        bool hasDisp = false, hasImm = false;
        std::optional<bool> loopCompareSense; // ZF value required to continue looping (1 for LOOPE, 0 for LOOPNE).
        MultiplyRoute multiply = MultiplyRoute::Unknown;
        bool invalidEncoding = false;
        bool lengthFault = false; // Set when the instruction exceeds 10 bytes.
        bool decoderBarrier = false; // PLA02 O5 barrier flag used by the timing scheduler.
        std::string unsupportedReason;

        // Instruction stream position and mode captured at decode time.
        uint16_t offset = 0;
        std::optional<bool> protectedMode;

        // Effective address offset latched by the AU when the EU issues this entry.
        struct IssueBindings { std::optional<uint16_t> effectiveOffset; } issue;

        // Direct port overrides used only by standalone microcode unit tests.
        struct InjectedPorts {
            std::optional<RegisterView> op0, op1;
            Alu alu = Alu::None;
            std::optional<BitControl> bitControl;
            std::optional<unsigned> condition;
            std::optional<bool> multiplySigned;
            unsigned width = 16;
        };
        std::optional<InjectedPorts> injected;

        // Trace snapshot populated only when IU tracing is enabled.
        FormattedInstruction diagnostics;
    } synthesized;


    unsigned entry() const { return physical.entryPoint.require(); }
    unsigned width() const;
    uint16_t nextIp() const;
    bool lockPrefix() const;
    std::optional<RegisterView> operand(unsigned port) const;
    unsigned segment() const;
    std::optional<unsigned> segmentRegister() const;
    std::optional<uint16_t> immediate(unsigned cursor = 0) const;
    std::optional<bool> repeatSense() const;
    std::optional<bool> multiplySigned() const;
    Alu binaryAlu() const;
    Alu compareAlu() const;
    Alu unaryAlu() const;
    Alu shiftAlu() const;
    Alu adjustAlu() const;
    std::optional<unsigned> condition() const;
    std::optional<BitControl> bitControl() const;
};

// Validate the decoded entry and latch its effective address at EU issue.
void bindInstruction(InstructionQueueEntry& entry, const State& state);

} // namespace marty::mc286
