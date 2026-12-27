// SPDX-License-Identifier: MIT
// Copyright (C) 2026-2027 Daniel Balsom
#pragma once

#include "generated/cpp_features.h"
#include "Control.h"
#include "Biu.h"
#include "Decode.h"
#include "Errors.h"
#include "Memory.h"
#include "Protection.h"

#include <array>
#include <cstdint>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

namespace marty::mc286 {

namespace TimingFlag {
inline constexpr uint16_t EaInput         = 1u << 0;  // MS == 0x3B
inline constexpr uint16_t RepeatBranch    = 1u << 1;  // AJ == 0x47 || AJ == 0x4B
inline constexpr uint16_t Barrier         = 1u << 2;  // BC == 0x02 && AJ != 0x4E
inline constexpr uint16_t NpxSync         = 1u << 3;  // BC == 0x02 && AJ == 0x4E
inline constexpr uint16_t WriteCheck      = 1u << 4;  // BC == 0x05
inline constexpr uint16_t FetchRedirect   = 1u << 5;  // BC == 0x13 && (CTRL == 0x13 || CTRL == 0x17)
inline constexpr uint16_t WaitCheck       = 1u << 6;  // MD==0x19 && MS==0x17 && RS==0x2A && CT==0 && AJ==0x6B && BC==0
inline constexpr uint16_t FaultAbort      = 1u << 7;  // BC == 0x07
inline constexpr uint16_t ConsumeRead     = 1u << 8;  // BC == 0x08 || BC == 0x0B
inline constexpr uint16_t SelectAfterRead = 1u << 9;  // CTRL == 0x08 && AJ == 0x60
inline constexpr uint16_t DescAddrSetup   = 1u << 10; // MD == 0x37 && BC == 0x0C
} // namespace TimingFlag

extern const uint16_t wordTimingFlagsTable[1536];
MC286_NODISCARD("Use the timing flags to schedule this microinstruction")
inline uint16_t wordTimingFlags(uint16_t address) {
    return address < 1536u ? wordTimingFlagsTable[address] : 0u;
}

// Execution unit configuration, hardwired ROM entry addresses, and tracing controls.
struct Model {
    unsigned branchDelay = 1;
    bool qualifyRni = true;
    bool publishSub0Flags = false;
    unsigned readLatency = 2; // Standalone read latency in microsteps (unused in clocked mode).
    unsigned maxSteps = 1048576; // Per-instruction microstep guard, sized for a full 65536-iteration REP.
    bool explicitSegmentCaches = false; // When true, segment addressing uses cached bases/limits instead of (seg << 4).
    // Hardwired ROM entry addresses for exceptions, interrupts, and shutdown.
    std::optional<uint16_t> divideErrorEntry = 0x24A;
    std::optional<uint16_t> nmiEntry = 0x24F;
    std::optional<uint16_t> intrEntry = 0x237;
    std::optional<uint16_t> singleStepEntry = 0x245;
    std::optional<uint16_t> faultEntry = 0x5B9;
    std::optional<uint16_t> doubleFaultEntry = 0x5AB;
    std::optional<uint16_t> shutdownEntry = 0x5B4;
    std::optional<uint16_t> coprocessorOverrunEntry = 0x2DC;
    bool trace = true; // Record microcode trace strings and IU cycle history.
    bool collectCoverage = true; // Count visits per microaddress.
};

enum class MC286_NODISCARD("Check whether the microstep stalled, advanced or completed") MicrostepResult { Waiting, Advanced, Completed };
enum class Stop { Completed, Halted, Unsupported, StepLimit, Waiting };
struct MC286_NODISCARD("Check the stop reason before resuming execution") Result {
    Stop stop;
    std::string reason;
    unsigned steps;
    std::vector<UnresolvedEffect> unresolved = {};
};

class ExecutionUnit {
public:
    explicit ExecutionUnit(Memory& memory, Model model = {});
    void start(State initial, InstructionQueueEntry instruction);
    // Streaming execution interface driven by the external bus scheduler.
    void startStream(State initial);
    std::optional<PrefetchRequest> requestCode(unsigned count);
    bool supplyCode(const PrefetchRequest& request, uint16_t data);
    bool supplyCodeLanes(const PrefetchRequest& request, PrefetchLanes data);
    IuProgress clockIu(const IuPlas& plas = iuPlas(), bool enabled = true);
    bool issueNext();
    MicrostepResult advanceExecution();
    // Sample external interrupt pins. NMI is edge-latched even while blocked; INTR is gated by IF.
    void setInterruptInputs(bool intr, bool nmi);
    void setCoprocessorInputs(bool busy, bool error);
    struct CoprocessorOperand { uint32_t base, offset; uint16_t limit; bool readMemory; };
    std::optional<CoprocessorOperand> takeCoprocessorOperand();
    void admitCoprocessorOverrun();
    void admitCodeLimitFault();
    bool admitPendingInterrupt();
    bool deliveringInterrupt() const { return eventDelivery; }
    bool executing() const { return active && !isHalted; }
    bool halted() const { return isHalted; }
    bool shutdown() const { return isShutdown; }
    const Biu& biu() const { return busInterface; }
    const InstructionUnit& iu() const { return frontEnd; }
    Result run();
    const State& state() const { return current; }
    const std::vector<std::string>& trace() const { return log; }
    void clearTrace() { log.clear(); }
    const std::array<unsigned, 1536>& coverage() const { return visits; }
    uint16_t microaddress() const { return pc; }
    unsigned immediateWordsConsumed() const { return immediateCursor; }
    unsigned operandWidth() const { return executionWidthOverride.value_or(instructionWidth); }
    const InstructionQueueEntry& activeInstruction() const { return instruction; }
    // Returns the sampled loop counter when all 16 bits are known.
    std::optional<uint16_t> countCondition() const {
        return countSampleKnownMask == 0xFFFF ? countSample : std::nullopt;
    }
    // Saved microcode return address from an active CALL (single-level).
    std::optional<uint16_t> microReturnAddress() const { return returnAddress; }
private:
    enum class Event { Nmi, Intr, SingleStep };
    struct Branch { uint16_t next; bool taken; bool returning = false; };
    static constexpr unsigned MicrocodeSize = 1536;
    enum class FlagsWrite { None, Privileged, RestoreAtRni, RestoreBeforeRni, Rollback, TaskSource };
    // Operand bits sampled before the microinstruction executes. require(mask) throws if any requested bit is unknown.
    struct Sample {
        uint16_t bits, knownMask = 0xFFFF;
        uint16_t require(uint16_t mask) const;
        [[noreturn]] static void unknown(uint16_t knownMask, uint16_t required);
    };
    // Internal microsequencer state flags.
    struct SequencerFlags {
        bool taskFlagsLoad : 1;
        bool misc2 : 1;
        bool misc1 : 1;
        bool npxRegister : 1;
        bool hardwareEvent : 1;
        bool tssAccess : 1;
        bool errorCodePresent : 1;
        bool faultCleanupPrepared : 1;
        bool gateEntryActive : 1;
        bool repeatOrTaskSetup : 1; // Set by AJ34, cleared by AJ2E, tested by AJ54.
        bool privilegeFaultQualified : 1;
        bool protectionQueryFailed : 1;
        bool taskSwitchActive : 1;
        bool loadAll : 1;
        bool prefixReadQualified : 1;
        bool haltRequested : 1;
        bool shutdownRequested : 1;
        bool repeatRestart : 1;
        bool loadsStackSegment : 1;
        std::optional<bool> inhibitNewlyEnabledIntr = false;
        std::optional<Sample> flagsBeforeRniWrite;
    };
    SequencerFlags sequencerFlags{};
    Memory& memory;
    Model model;
    State current;
    Biu busInterface;
    InstructionUnit frontEnd;
    bool streaming = false, active = false;
    // Active halt/shutdown state entered after BC14 completes.
    bool isHalted = false;
    bool isShutdown = false;
    InstructionQueueEntry instruction;
    unsigned instructionWidth = 16;
    std::array<std::optional<RegisterView>, 2> instructionOperands;
    std::optional<unsigned> executionWidthOverride; // Forces 16-bit width during event/fault handlers.
    uint16_t pc = 0;
    std::optional<Branch> pendingBranch;
    // Each committed microinstruction will decrement `remaining`. At zero,
    // the sequencer will jump to `target`. Stalls will leave the count unchanged.
    struct ProtectionRedirect { uint16_t target; unsigned remaining; };
    std::optional<ProtectionRedirect> protectionRedirect;
    std::optional<CoprocessorOperand> preparedCoprocessorOperand;
    void prepareCoprocessorOperand();
    bool pendingCompletion = false;
    bool ipWritten = false; // Tracks whether microcode explicitly wrote IP before RNI.
    bool eventDelivery = false;
    std::optional<bool> trapOnEntry;
    bool previousSsInhibit = false;
    std::optional<Event> repeatExitEvent;
    std::optional<bool> repeatRestartEligible;
    // Tracks the two-cycle INTA handshake driven by AJ32 and BC10.
    enum class AckPhase { AwaitPreparation, Prepared, First, Second };
    std::optional<AckPhase> acknowledgePhase;
    bool faultDelivery = false;
    bool instructionFaultPending = false;
    enum class DeliveryStage {
        None,
        BenignDelivering,
        ContributoryEntering,
        ContributoryDelivering,
        DoubleFaultEntering,
        DoubleFaultDelivering,
        ShutdownEntering
    };
    DeliveryStage deliveryStage = DeliveryStage::None;
    bool drainingFaultTransfers = false;
    bool divideErrorOrigin = false;
    bool shutdownKeepIp = false;
    enum class TaskCause { Jump, Nested, Return };
    std::optional<TaskCause> taskCause;
    struct StackTransition { SegmentCache code, stack; std::optional<uint8_t> privilege; };
    std::optional<StackTransition> stackTransition;
    std::optional<ProtectionFault> pendingFault;
    void validateFaultEntry(std::optional<uint16_t> entry, const ProtectionFault* fault = nullptr) const;
    std::optional<Event> interruptCandidate(bool allowStep = true) const;
    std::optional<Event> pendingPinInterrupt() const;
    uint16_t prepareInterrupt(Event event, bool pendingReads, bool branchOutstanding,
        bool arithmeticActive, uint16_t offset, std::optional<uint16_t>& codeRedirect) const;
    void acceptInterrupt(Event event);
    bool wakeFromHalt();
    // Tracks forwarded read-modify-write handshakes: both BC09 and the
    // forwarded write must commit before the head read response is popped.
    enum class ForwardPhase { None, Acknowledged, Written };
    ForwardPhase forwardPhase = ForwardPhase::None;
    std::optional<uint16_t> countSample;
    uint16_t countSampleKnownMask = 0;
    std::optional<uint16_t> returnAddress;
    std::vector<std::string> log;
    std::array<unsigned, 1536> visits{};
    unsigned ticks = 0;
    unsigned immediateCursor = 0;
    uint16_t reg(unsigned index) const;
    uint16_t view(const std::optional<RegisterView>& operand) const;
    [[noreturn]] static void unknownRegister(unsigned index);
    Sample readRegister(unsigned index) const;
    static const RegisterView& checkedView(const std::optional<RegisterView>& operand);
    Sample readSource(unsigned selector) const;
    Sample readRSource(unsigned selector) const;
    void writeDestination(unsigned selector, Sample value, FlagsWrite flagsWrite = FlagsWrite::None);
    void loadAllRegister(unsigned index, Sample value);
    void loadAllCacheWord(Sample value);
    enum class Logic { And, Or, Xor };
    struct AluControls {
        bool arithmetic = false, complementM = false, complementR = false;
        bool carryIn = false, invertCarry = false, overflowFromCarry = false;
        bool publishResult = true;
        bool publishComparison = false; // Internal arithmetic condition latch, independent of architectural FLAGS.
        unsigned width = 0; // Zero selects the decoded operand width. Address calculations use 16 bits.
        Logic logic = Logic::Xor;
        uint16_t flagMask = 0;
    };
    void alu(Sample m, Sample r, AluControls controls);
    void binary(Sample m, Sample r);
    void compare(Sample m, Sample r);
    bool opcodeCondition() const;
    void unary(Sample m, Sample r, unsigned primaryDestination);
    void shift(Sample m);
    void adjust(Sample m, bool asciiMode);
    void multiply(Sample high, Sample operand, bool signedMode, bool terminal);
    void multiplyFinish();
    enum class DivideOp { StartSigned, Iterate, Restore, CorrectRemainder };
    template<DivideOp op> bool divide(Sample m, Sample r);
    bool correctQuotient(Sample m);
    void divideFinish();
    void explainStop(const std::string& reason);
    void beginInstruction(InstructionQueueEntry&& decoded);
    void resetInstructionState();
    MicrostepResult step();
    MicrostepResult executeMicrocode();
    struct MC286_NODISCARD("Check for a protection fault before using the address") AddressResult {
        uint32_t address; // Valid only when fault is empty.
        std::optional<ProtectionFault> fault;
    };
    enum class BranchMode { Conditional, Exclusive, Return };
    Branch branchTo(int target, bool taken, BranchMode mode) const;
    void testDescriptor(unsigned command, Sample descriptor);
    void testSelector(unsigned command, Sample input);
    void testIdtGate(unsigned command, Sample descriptor);
    void testGate(unsigned command);
    std::optional<ProtectionFault> controlBit(unsigned destination);
    bool retireWhen(bool condition) const;
    Sample operandFromBusQueue() const;
    void acceptOperand(Sample reply);
    void acknowledgeForward();
    bool canIssueTransfer(const AddressResult& pins, bool write) const;
    void recordTransfer(uint32_t address, bool write, bool prefix, bool io);
    std::optional<ProtectionFault> readBus(const AddressResult& pins, bool io, bool allowPrefix);
    std::optional<ProtectionFault> writeBus(const AddressResult& pins, Sample data, bool io, bool forward, bool endPrefix);
    unsigned rejectDescriptorQuery();
    bool applyCoprocessorProtection(unsigned test, Sample msw, bool statusPoll, unsigned& nextPc);
    void beginCoprocessorFault(uint16_t target);
    void redirectFetch(std::optional<ProtectionFault>& fault);
    void redirectCode(uint16_t offset);
    void requestHalt();
    void abortFaultTransfer();
    void acknowledgeBusInterrupt();
    void dispatchProtectionFault(ProtectionFault fault, uint16_t restartIp);
    void beginFaultDelivery(uint16_t restartIp);
    static bool isContributoryFaultEntry(unsigned addr);
    void beginEscalatedFault(uint16_t restartIp, DeliveryStage nextStage);
    AddressResult busAddress(bool write = false) const;
    AddressResult portAddress() const;
};

} // namespace marty::mc286

#include "Datapath.inl"

