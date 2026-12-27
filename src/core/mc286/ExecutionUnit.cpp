// SPDX-License-Identifier: MIT
// Copyright (C) 2026-2027 Daniel Balsom
#include "ExecutionUnit.h"
#include "Protection.h"
#include "constants.h"
#include <algorithm>

// Execution unit core: microcode ALU, protection checks, and sequencer control.

namespace marty::mc286 {

namespace {
// PF reflects even parity in the low byte. ZF and SF use the selected operand width.
constexpr auto parityFlags = [] {
    std::array<uint8_t, 256> table{};
    table[0] = 4;

    for (unsigned n = 1; n < table.size(); ++n) {
        table[n] = uint8_t(table[n >> 1] ^ ((n & 1) ? 4 : 0));
    }

    return table;
}();

uint16_t pzsFlags(uint16_t value, unsigned width) {
    value &= width == 8 ? 0xFF : 0xFFFF;
    return uint16_t(parityFlags[value & 0xFF] | (value == 0 ? 0x40 : 0) |
        ((value & (1u << (width - 1))) ? 0x80 : 0));
}
}

ExecutionUnit::ExecutionUnit(Memory& bus, Model config)
    : memory(bus), model(config) {
    if (model.branchDelay > 1 || model.maxSteps == 0 || model.readLatency == 0)
        { throw std::invalid_argument("invalid execution model"); }
}

[[noreturn]] void ExecutionUnit::Sample::unknown(uint16_t knownMask, uint16_t required) {
    unsupported("source has unknown required lanes: known=" + hex(knownMask) + " required=" + hex(required));
}
[[noreturn]] void ExecutionUnit::unknownRegister(unsigned index) {
    unsupported("read of unknown " + std::string(data::source_names[index]));
}

void ExecutionUnit::start(State initial, InstructionQueueEntry decoded) {
    previousSsInhibit = false;
    bindInstruction(decoded, initial);
    current = std::move(initial);
    beginInstruction(std::move(decoded));
    streaming = false;
    busInterface.flushPrefetch(0);
    frontEnd.reset();
    log.clear();
    visits.fill(0);
}

void ExecutionUnit::beginInstruction(InstructionQueueEntry&& decoded) {
    bool lockFault = false;

    if (!decoded.synthesized.lengthFault && decoded.lockPrefix() &&
        current.regs[23] && (current.regKnownMasks[23] & 1) && (*current.regs[23] & 1)) {
        if (current.privilegeLevel && current.regs[14] && (current.regKnownMasks[14] & 0x3000) == 0x3000) {
            const unsigned iopl = (*current.regs[14] >> 12) & 3;

            if (*current.privilegeLevel > iopl) {
                lockFault = true;
            }
        }
    }

    const bool entryFault = decoded.synthesized.lengthFault || lockFault;

    if (entryFault && (!model.faultEntry || *model.faultEntry >= MicrocodeSize)) {
        unsupported("instruction fault entry dispatch unknown/outside ROM");
    }

    const auto entry = entryFault ? *model.faultEntry : decoded.entry();
    instructionWidth = decoded.width();
    instructionOperands = {decoded.operand(0), decoded.operand(1)};
    instruction = std::move(decoded);
    pc = uint16_t(entry);
    resetInstructionState();

    if (current.regs[14] && (current.regKnownMasks[14] & 0x100)) {
        trapOnEntry = (*current.regs[14] & 0x100) != 0;
    }

    instructionFaultPending = entryFault;
}

void ExecutionUnit::resetInstructionState() {
    sequencerFlags = {};
    
    isHalted = false;
    isShutdown = false;
    pendingBranch.reset();
    protectionRedirect.reset();
    pendingCompletion = false;
    ipWritten = false;
    
    eventDelivery = false;
    trapOnEntry.reset();
    faultDelivery = false;
    instructionFaultPending = false;
    drainingFaultTransfers = false;
    deliveryStage = DeliveryStage::None;
    divideErrorOrigin = false;
    shutdownKeepIp = false;

    taskCause.reset();  
    stackTransition.reset();
    pendingFault.reset();
    repeatExitEvent.reset();
    
    repeatRestartEligible.reset();
    acknowledgePhase.reset();
    forwardPhase = ForwardPhase::None;
    countSample.reset();
    countSampleKnownMask = 0;
    returnAddress.reset();
    executionWidthOverride.reset();
    ticks = 0;
    immediateCursor = 0;
    active = true;
}

namespace {
std::optional<bool> iuMode(const State& state) {
    if (state.regs[23] && (state.regKnownMasks[23] & 1)) {
        return bool(*state.regs[23] & 1);
    }

    return std::nullopt;
}
}

void ExecutionUnit::startStream(State initial) {
    if (!initial.regs[13] || initial.regKnownMasks[13] != 0xFFFF) {
        unsupported("code stream requires known initial IP");
    }

    const auto offset = *initial.regs[13];
    previousSsInhibit = false;
    current = std::move(initial);
    preparedCoprocessorOperand.reset();
    instruction = {};
    pc = 0;
    resetInstructionState();
    frontEnd.reset();
    log.clear();
    visits.fill(0);
    active = false;
    streaming = true;
    busInterface.flushPrefetch(offset);
}

std::optional<PrefetchRequest> ExecutionUnit::requestCode(unsigned count) {
    if (!streaming) {
        unsupported("code request outside streaming execution");
    }

    if (isHalted) { return std::nullopt; }

    return busInterface.requestPrefetch(count);
}
bool ExecutionUnit::supplyCode(const PrefetchRequest& request, uint16_t data) {
    if (!streaming) {
        unsupported("code response outside streaming execution");
    }

    return busInterface.completePrefetch(request, data);
}

bool ExecutionUnit::supplyCodeLanes(const PrefetchRequest& request, PrefetchLanes data) {
    if (!streaming) { unsupported("code reply outside streaming execution"); }

    return busInterface.completePrefetchLanes(request, data);
}
IuProgress ExecutionUnit::clockIu(const IuPlas& plas, bool enabled) {
    if (!streaming) {
        unsupported("IU clock outside streaming execution");
    }

    return frontEnd.clock(busInterface.prefetchQueue(), iuMode(current), plas, enabled && !sequencerFlags.haltRequested && !isHalted, model.trace);
}
bool ExecutionUnit::issueNext() {
    if (!streaming || active) {
        unsupported("instruction FIFO issue requires an idle streaming EU");
    }

    if (!frontEnd.size()) {
        return false;
    }

    auto& queued = frontEnd.front();

    if (queued.synthesized.offset != reg(13)) {
        unsupported("instruction FIFO head does not match execution IP");
    }

    // On real 80286 silicon, the IU latches each decoded entry (including its
    // ROM entry point) using the live PE bit at decode time. If LMSW sets PE=1
    // without a flush, already-queued FIFO entries still issue with their
    // decoded entry point (e.g. the standard "LMSW AX; JMP $+2" sequence).
    // Validate the queue entry before removing it from the instruction unit.
    bindInstruction(queued, current);
    beginInstruction(std::move(queued));
    frontEnd.pop();
    return true;
}

MicrostepResult ExecutionUnit::advanceExecution() {
    if (isHalted && !wakeFromHalt()) {
        return MicrostepResult::Waiting;
    }

    if (!active) {
        unsupported("microinstruction requested without an active instruction");
    }

    if (ticks >= model.maxSteps) {
        unsupported("microstep limit reached");
    }

    const auto result = step();
    if (result != MicrostepResult::Waiting) {
        ++ticks;
    }

    if (result == MicrostepResult::Completed) {
        if (isHalted) {
            return MicrostepResult::Advanced;
        }
        active = false;
    }

    return result;
}

void ExecutionUnit::setInterruptInputs(bool intr, bool nmi) {
    if (!current.interrupts) {
        current.interrupts = State::InterruptInputs{false, false, false, false};
    }

    auto& pins = *current.interrupts;
    const bool ifSet = (readSource(0x0E).require(0x200) & 0x200) != 0;

    if (!ifSet) {
        pins.retainedIntr = false;
    } else if (intr && !eventDelivery && !faultDelivery && !isShutdown) {
        pins.retainedIntr = true;
    }

    if (nmi && !pins.nmi) {
        pins.pendingNmi = true;
    }

    pins.intr = intr;
    pins.nmi = nmi;
}

void ExecutionUnit::setCoprocessorInputs(bool busy, bool error) {
    current.coprocessorBusy = busy;
    current.coprocessorError = error;
}

std::optional<ExecutionUnit::Event> ExecutionUnit::interruptCandidate(bool allowStep) const {
    if (current.asynchronousEventPending != false) {
        unsupported("unclassified or unknown asynchronous-event input");
    }

    if (eventDelivery || faultDelivery || pendingFault) {
        return std::nullopt;
    }

    if (allowStep && trapOnEntry == true) { return Event::SingleStep; }

    const auto external = pendingPinInterrupt();

    if (external && allowStep && !trapOnEntry) { unsupported("single-step state at interrupt boundary unknown"); }

    return external;
}

std::optional<ExecutionUnit::Event> ExecutionUnit::pendingPinInterrupt() const {
    if (current.interrupts) {
        const auto& inputs = *current.interrupts;

        if (inputs.pendingNmi) {
            if (!current.nmiBlocked) { unsupported("NMI inhibition state is unknown"); }

            if (!*current.nmiBlocked) { return Event::Nmi; }
        }

        if (inputs.intr || inputs.retainedIntr) {
            const auto flags = sequencerFlags.flagsBeforeRniWrite ? *sequencerFlags.flagsBeforeRniWrite : readSource(0x0E);

            if (flags.require(0x200) & 0x200) { return Event::Intr; }
        }
    }

    return std::nullopt;
}

uint16_t ExecutionUnit::prepareInterrupt(Event event, bool pendingReads, bool branchOutstanding,
    bool arithmeticActive, uint16_t offset, std::optional<uint16_t>& codeRedirect) const {
    if ((event != Event::SingleStep && !current.interrupts) ||
        returnAddress || branchOutstanding || pendingReads || arithmeticActive) {
        unsupported("interrupt entry mode or overlapping ownership unresolved");
    }

    const auto entry = event == Event::SingleStep ? model.singleStepEntry :
                       event == Event::Nmi ? model.nmiEntry : model.intrEntry;

    if (!entry || *entry >= MicrocodeSize) {
        unsupported("interrupt entry dispatch unknown/outside ROM");
    }

    (void)offset;
    (void)codeRedirect;
    return *entry;
}

void ExecutionUnit::acceptInterrupt(Event event) {
    if (event == Event::Nmi) {
        current.interrupts->pendingNmi = false;
        current.nmiBlocked = true;
    } else if (event == Event::Intr) {
        current.interrupts->retainedIntr = false;
    }
}

bool ExecutionUnit::wakeFromHalt() {
    if (current.asynchronousEventPending != false) {
        unsupported("halt wake priority against unclassified asynchronous inputs unresolved");
    }

    if (!current.interrupts) { return false; }

    std::optional<Event> event;

    if (isShutdown) {
        const auto& inputs = *current.interrupts;

        if (inputs.pendingNmi) {
            if (!current.nmiBlocked) { unsupported("NMI inhibition state is unknown"); }

            if (!*current.nmiBlocked) {
                event = (trapOnEntry == true) ? Event::SingleStep : Event::Nmi;
            }
        }
    } else {
        event = interruptCandidate();
    }

    if (!event) { return false; }

    std::optional<uint16_t> codeRedirect;
    const auto target = prepareInterrupt(*event, memory.pending(), pendingBranch.has_value(),
        current.multiplyContext.has_value() || current.divideContext.has_value(), streaming ? reg(13) : 0, codeRedirect);
    // Waking from HALT starts interrupt-entry microcode. That microcode saves FLAGS on the stack,
    // looks up the interrupt vector, and transfers control to the handler.
    acceptInterrupt(*event);

    if (codeRedirect) { frontEnd.clear(); busInterface.flushPrefetch(*codeRedirect); }

    pc = target;
    isHalted = false;
    isShutdown = false;
    sequencerFlags = {};
    eventDelivery = true;
    faultDelivery = false;
    deliveryStage = DeliveryStage::BenignDelivering;
    divideErrorOrigin = false;
    ipWritten = false;

    if (*event==Event::Intr) { acknowledgePhase = AckPhase::AwaitPreparation; }

    executionWidthOverride.reset();

    if (model.trace) {
        log.push_back(std::string("HALT_WAKE ") + (*event==Event::Nmi ? "NMI -> u" : "INTR -> u") + hex(pc,3));
    }

    return true;
}

bool ExecutionUnit::admitPendingInterrupt() {
    if (active || isHalted || memory.pending() || !current.interrupts || previousSsInhibit) {
        return false;
    }

    if (current.asynchronousEventPending != false) {
        unsupported("interrupt admission against unclassified asynchronous inputs unresolved");
    }

    const auto event = pendingPinInterrupt();

    if (!event) {
        return false;
    }

    if (*event == Event::Intr && sequencerFlags.inhibitNewlyEnabledIntr == true) {
        return false;
    }

    std::optional<uint16_t> codeRedirect;
    const auto target = prepareInterrupt(*event, false, false,
        current.multiplyContext.has_value() || current.divideContext.has_value(),
        streaming ? reg(13) : 0, codeRedirect);
    acceptInterrupt(*event);

    if (codeRedirect) {
        frontEnd.clear();
        busInterface.flushPrefetch(*codeRedirect);
    }

    instruction = {};
    instruction.physical.controls.lock = false;
    instruction.synthesized.offset = streaming ? reg(13) : 0;
    instruction.physical.byteCount = IuField<4>::value(0);
    resetInstructionState();
    pc = target;
    eventDelivery = true;
    deliveryStage = DeliveryStage::BenignDelivering;
    divideErrorOrigin = false;
    ipWritten = false;

    if (*event == Event::Intr) {
        acknowledgePhase = AckPhase::AwaitPreparation;
    }

    executionWidthOverride.reset();
    return true;
}

void ExecutionUnit::validateFaultEntry(std::optional<uint16_t> entry, const ProtectionFault* fault) const {
    const bool protectedMode = readSource(0x17).require(1) & 1;
    // The first vector read can fault before gateEntryActive is set.
    // Later protected target and stack checks run with this latch set.
    const bool acknowledgedTarget = eventDelivery && acknowledgePhase == AckPhase::Second &&
        !sequencerFlags.errorCodePresent && fault &&
        (fault->kind == ProtectionFaultKind::InterruptTableLimit ||
         (protectedMode && sequencerFlags.gateEntryActive && (fault->kind == ProtectionFaultKind::GeneralSelector ||
          fault->kind == ProtectionFaultKind::CodeTargetLimit || fault->kind == ProtectionFaultKind::StackSelector)));
    const bool escalatedAllowed = protectedMode && (
        deliveryStage == DeliveryStage::BenignDelivering ||
        deliveryStage == DeliveryStage::ContributoryDelivering ||
        deliveryStage == DeliveryStage::DoubleFaultDelivering);

    if (!escalatedAllowed && (faultDelivery || ((eventDelivery || sequencerFlags.gateEntryActive) && !acknowledgedTarget))) {
        unsupported("nested fault/double-fault arbitration unresolved");
    }

    if (current.asynchronousEventPending != false) {
        unsupported("fault priority against unclassified asynchronous inputs unresolved");
    }

    if (current.multiplyContext || current.divideContext) {
        unsupported("fault during active arithmetic sequence unresolved");
    }

    if (!entry || *entry >= MicrocodeSize) {
        unsupported("fault entry dispatch unknown/outside ROM");
    }
}

void ExecutionUnit::binary(Sample m, Sample r) {
    // AJ00 executes the IU-selected binary ALU operation and updates SIGMA and FLAGS.
    AluControls c;
    c.flagMask = 0x8D5;
    bool useCarry = false;
    switch (instruction.binaryAlu()) {
        case Alu::Add: c.arithmetic = true; break;
        case Alu::Adc: c.arithmetic = true; useCarry = true; break;
        case Alu::Sub: c.arithmetic = true; c.complementR = true; break;
        case Alu::Sbb: c.arithmetic = true; c.complementR = true; useCarry = true; break;
        case Alu::And: c.logic = Logic::And; break;
        case Alu::Or: c.logic = Logic::Or; break;
        case Alu::Xor: c.logic = Logic::Xor; break;
        default: unsupported("BINARY_OP instruction-unit ALU selection unresolved");
    }
    c.invertCarry = c.complementR;
    c.carryIn = (useCarry && (reg(0x0E) & 1)) != c.complementR;
    alu(m, r, c);
}

void ExecutionUnit::compare(Sample m, Sample r) {
    // AJ03 will update FLAGS for CMP (subtract) or TEST (AND). The model
    // will leave SIGMA unchanged. None of the six ROM sites reads the
    // result, so a hardware write to SIGMA would go unobserved.
    AluControls c;
    c.flagMask = 0x8D5;
    c.publishResult = false;

    if (instruction.compareAlu() == Alu::Cmp) {
        c.arithmetic = true;
        c.complementR = true;
        c.carryIn = true;
        c.invertCarry = true;
    } else if (instruction.compareAlu() == Alu::Test) { c.logic = Logic::And; }
    else { unsupported("CMP_TEST instruction-unit ALU selection unresolved"); }

    alu(m, r, c);
}

bool ExecutionUnit::opcodeCondition() const {
    if (!instruction.condition() || *instruction.condition() > 15)
        { unsupported("opcode condition selector is unknown"); }

    // Eight condition predicates (bits 3..1) with an inversion flag (bit 0).
    const unsigned selector = *instruction.condition();
    const uint16_t masks[] = {0x800, 1, 0x40, 0x41, 0x80, 4, 0x880, 0x8C0};
    const uint16_t flags = readSource(0x0E).require(masks[selector >> 1]);
    const bool cf = flags & 1, pf = flags & 4, zf = flags & 0x40;
    const bool sf = flags & 0x80, of = flags & 0x800;
    const bool predicates[] = {of, cf, zf, cf || zf, sf, pf, sf != of, zf || (sf != of)};
    return predicates[selector >> 1] != bool(selector & 1);
}

void ExecutionUnit::unary(Sample m, Sample r, unsigned primaryDestination) {
    // AJ01 executes the IU-selected unary operation (INC, DEC, NOT, NEG).
    AluControls c;
    switch (instruction.unaryAlu()) {
        case Alu::Inc:
            c.arithmetic = true; c.carryIn = true; c.flagMask = 0x8D4; break;
        case Alu::Dec:
            c.arithmetic = true; c.complementR = true; c.invertCarry = true;
            c.flagMask = 0x8D4; break;
        case Alu::Not:
            c.complementM = true; break; // No FLAGS write, even if FLAGS is unknown.
        case Alu::Neg:
            c.arithmetic = true; c.complementM = true; c.carryIn = true;
            c.invertCarry = true; c.flagMask = 0x8D5; break;
        default: unsupported("UNARY_OP instruction-unit ALU selection unresolved");
    }

    if (c.flagMask && (primaryDestination == 0x2E || primaryDestination == 0x0E))
        { unsupported("simultaneous primary and ALU FLAGS write priority unresolved"); }

    alu(m, r, c);
}

void ExecutionUnit::alu(Sample m, Sample r, AluControls c) {
    const unsigned width = c.width ? c.width : operandWidth();
    const uint16_t mask = width == 8 ? 0xFF : 0xFFFF;
    const uint32_t a = (m.require(mask) ^ (c.complementM ? mask : 0)) & mask;
    const uint32_t b = (r.require(mask) ^ (c.complementR ? mask : 0)) & mask;
    const uint32_t wide = c.arithmetic ? a + b + unsigned(c.carryIn) :
        c.logic == Logic::And ? a & b : c.logic == Logic::Or ? a | b : a ^ b;
    const uint16_t result = uint16_t(wide & mask);

    if (c.publishResult) {
        current.sigma = result;
        current.sigmaKnownMask = mask;
    }

    if (!c.flagMask && !c.publishComparison) { return; }

    uint16_t flags = pzsFlags(result, width);

    if (c.arithmetic) {
        const bool carry = wide > mask;
        const bool auxiliary = bool((a ^ b ^ result) & 0x10) != c.invertCarry;
        const bool overflow = c.overflowFromCarry ? carry : bool((a ^ result) & (b ^ result) & (1u << (width - 1)));
        flags |= uint16_t(unsigned(carry != c.invertCarry) | (unsigned(auxiliary) << 4) | (unsigned(overflow) << 11));
    }

    // Logical ops clear CF/OF/AF; shift instructions compute AF separately.
    if (c.flagMask) {
        current.regs[0x0E] = uint16_t((reg(0x0E) & ~c.flagMask) | (flags & c.flagMask));
        current.regKnownMasks[0x0E] = 0xFFFF;
    }

    if (c.publishComparison){ current.comparisonFlags=flags; }
}

void ExecutionUnit::multiply(Sample high, Sample operand, bool signedMode, bool terminal) {
    const unsigned width=operandWidth();
    const uint16_t mask=width==8?0xFF:0xFFFF;
    uint32_t a=high.require(mask)&mask, b=operand.require(mask)&mask;
    const uint16_t low=readSource(0x18).require(mask);
    const bool selected=low&1, subtract=signedMode&&terminal&&selected;
    // One microcode iteration: extend the operands, add/subtract, then shift.
    const uint32_t extended=1u<<width, sign=extended>>1;

    if (signedMode && (a&sign)) { a|=extended; }

    if (signedMode && (b&sign)) { b|=extended; }

    if (!selected) { b=0; }

    const uint32_t sum=(subtract?a-b:a+b)&((extended<<1)-1);
    current.sigma=uint16_t((sum>>1)&mask);current.sigmaKnownMask=mask;
    const uint16_t shiftedLow=uint16_t(((low&mask)>>1)|((sum&1)<<(width-1)));
    // For byte multiplies and AAD, the model will copy the shifted low byte
    // into both halves of X2. STOREALL captures confirm the final value
    // but cannot tell us when each half was written.
    current.regs[0x18]=width==8?uint16_t(shiftedLow|(shiftedLow<<8)):shiftedLow;
    current.regKnownMasks[0x18]=0xFFFF;
    current.multiplyContext=MultiplyContext{width,signedMode};
    current.divideContext.reset();
}

namespace {
struct DivideSum { uint32_t bits; bool carry; };
// Width-limited addition/subtraction within each division microcode iteration.
DivideSum divideAdd(uint32_t a,uint32_t b,unsigned width,bool complementB=false,bool carry=false){
    const uint32_t mask=(1u<<width)-1;
    const uint32_t result=(a&mask)+((b^(complementB?mask:0))&mask)+unsigned(carry);
    return {result&mask,result>mask};
}
}

bool ExecutionUnit::correctQuotient(Sample m) {
    const unsigned width = operandWidth();
    const uint32_t mask = width == 8 ? 0xFF : 0xFFFF;
    const uint32_t sign = 1u << (width - 1);
    const uint32_t source = m.require(uint16_t(mask)) & mask;

    if (!current.divideContext||current.divideContext->width!=width||!current.divideContext->signedMode||
        current.divideContext->phase!=DividePhase::Finished||!current.divideContext->quotientIncrement)
        { unsupported("quotient correction without known finished signed divide context"); }

    const auto& c=*current.divideContext;
    const auto incremented=divideAdd(source,0,width,false,*c.quotientIncrement);
    const bool negative=c.dividendNegative!=c.divisorNegative;

    if (incremented.carry || ((incremented.bits&sign)&&(!negative||(incremented.bits&~sign)))){
        // AJ17 already wrote the finish flags; preserve them for the #DE fault handler.
        current.divideContext->trialFlags=readSource(0x0E).require(0x8D5)&0x8D5;
        current.divideContext->phase=DividePhase::FaultRequested;
        return true;
    }

    current.sigma=uint16_t(negative?divideAdd(0,incremented.bits,width,true,true).bits:incremented.bits);
    current.sigmaKnownMask=uint16_t(mask);current.divideContext.reset();
    return false;
}

template<ExecutionUnit::DivideOp op>
bool ExecutionUnit::divide(Sample m, Sample r) {
    const unsigned width=operandWidth();
    const uint32_t mask=width==8?0xFFu:0xFFFFu,sign=1u<<(width-1),extended=1u<<width;
    const uint32_t source=m.require(uint16_t(mask))&mask;
    const uint32_t operand=r.require(uint16_t(mask))&mask;
    DivideContext c{width,false,false,false,false,DividePhase::Iterating,std::nullopt,std::nullopt,std::nullopt,std::nullopt,std::nullopt};
    uint32_t high=source;

    if constexpr (op == DivideOp::StartSigned) {
        c.signedMode=true;c.dividendNegative=source&sign;c.divisorNegative=operand&sign;

        // One's-complement dividend setup: invert high bits while leaving X2 intact
        // (final sign correction runs later in AJ19/AJ1A).
        if (c.dividendNegative){ high^=mask; }
    }else if (current.divideContext){
        c=*current.divideContext;

        if (c.width!=width){ unsupported("divide context width mismatch"); }
    }else{
        // Unsigned divide starts at count == width - 1 with a nonnegative partial remainder.
        if (op != DivideOp::Iterate||readSource(0x2D).require(0xFFFF)!=width-1)
            { unsupported("divide stage without established preparation/count context"); }
    }

    const uint32_t divisor=c.divisorNegative?divideAdd(0,operand,width,true,true).bits:operand;

    if (!c.signedMode){
        if (op != DivideOp::Iterate&&op != DivideOp::Restore){ unsupported("unsigned divide correction selector unresolved"); }

        if (c.phase!=DividePhase::Iterating){ unsupported("unsigned divide stage after correction"); }

        if (!current.divideContext){ c.shiftCarry=false; }

        if (!c.shiftCarry){ unsupported("unsigned divide shifted carry unknown"); }

        const auto low=readSource(0x18);const uint16_t lowBits=low.require(uint16_t(mask));
        const auto trial=divideAdd(source|(*c.shiftCarry?extended:0),divisor,width+1,true,true);

        if (!current.divideContext){ c.overflow=trial.carry; }

        if (!c.overflow){ unsupported("unsigned divide overflow state unknown"); }

        if (op == DivideOp::Restore&&*c.overflow){
            if (!c.trialFlags){ unsupported("divide fault trial status unknown"); }

            c.phase=DividePhase::FaultRequested;
            current.divideContext=c;
            return true;
        }

        const uint16_t difference = uint16_t((source - divisor) & mask);
        c.trialFlags = uint16_t(pzsFlags(difference, width) | unsigned(source < divisor) |
            ((source ^ divisor ^ difference) & 0x10) |
            (((source ^ divisor) & (source ^ difference) & sign) ? 0x800 : 0));
        const uint32_t selected=trial.carry?trial.bits:(source|(*c.shiftCarry?extended:0));

        if constexpr (op == DivideOp::Iterate) {
            const uint32_t shifted=(selected<<1)|unsigned(bool(lowBits&sign));
            current.sigma=uint16_t(shifted&mask);current.sigmaKnownMask=uint16_t(mask);
            c.shiftCarry=bool(shifted&extended);
            current.regs[0x18]=uint16_t((low.bits<<1)|unsigned(trial.carry));
            current.regKnownMasks[0x18]=uint16_t((low.knownMask<<1)|1);
        }else{
            current.sigma=uint16_t(selected&mask);current.sigmaKnownMask=uint16_t(mask);
            const uint16_t shiftedLow=uint16_t(((lowBits<<1)|unsigned(trial.carry))&mask);
            current.regs[0x18]=width==8?uint16_t(((low.bits<<1)&0xFE00)|shiftedLow):shiftedLow;
            current.regKnownMasks[0x18]=width==8?uint16_t(((low.knownMask<<1)&0xFE00)|0x1FF):0xFFFF;
            c.finishCarry=divideAdd(trial.bits&mask,divisor,width).carry;
            c.phase=DividePhase::Restored;
        }

        current.divideContext=c;current.multiplyContext.reset();
        return false;
    }

    if constexpr (op == DivideOp::StartSigned || op == DivideOp::Iterate) {
        if (c.phase!=DividePhase::Iterating){ unsupported("divide iteration after correction"); }

        const auto low=readSource(0x18);const uint32_t lowBits=low.require(uint16_t(mask));
        const bool incoming=bool(lowBits&sign)!=c.dividendNegative;
        // Signed restoring step: StartSigned runs a (width+1)-bit trial, while
        // subsequent iterations restore and shift within `width` bits.
        const auto restored=divideAdd(high,divisor,width);
        const uint32_t selected=c.partialNegative?restored.bits:high;
        const uint32_t shifted=((selected<<1)|unsigned(incoming))&(op == DivideOp::StartSigned?((extended<<1)-1):mask);
        const auto sum=divideAdd(shifted,divisor,op == DivideOp::StartSigned?width+1:width,true,true);
        c.partialNegative=!sum.carry;
        uint32_t result=sum.bits&mask;

        if constexpr (op == DivideOp::StartSigned) { result=(result&(sign-1))|(c.partialNegative?sign:0); }

        current.sigma=uint16_t(result);current.sigmaKnownMask=uint16_t(mask);
        // Shift X2 left by one bit, tracking per-bit validity as bits move up.
        current.regs[0x18]=uint16_t((low.bits<<1)|unsigned(!c.partialNegative));
        current.regKnownMasks[0x18]=uint16_t((low.knownMask<<1)|1);
    }else if constexpr (op == DivideOp::Restore) {
        if (c.phase!=DividePhase::Iterating){ unsupported("duplicate/out-of-order remainder restoration"); }

        const auto sum=divideAdd(source,divisor,width);
        current.sigma=uint16_t(c.partialNegative?sum.bits:source);current.sigmaKnownMask=uint16_t(mask);
        c.finishCarry=sum.carry;c.phase=DividePhase::Restored;

        if (width==8){
            // Byte restore shifts only the upper byte of X2, keeping the finished low quotient byte.
            const auto low=readSource(0x18);
            current.regs[0x18]=uint16_t((low.bits&0xFF)|((low.bits<<1)&0xFE00));
            current.regKnownMasks[0x18]=uint16_t((low.knownMask&0xFF)|((low.knownMask<<1)&0xFE00)|0x100);
        }
    }else {
        if (!c.signedMode||c.phase!=DividePhase::Restored){ unsupported("signed remainder correction without restoration"); }

        const auto incremented=divideAdd(source,0,width,false,c.dividendNegative);
        const bool correction=incremented.bits==divisor;
        current.sigma=uint16_t(correction?0:c.dividendNegative?divideAdd(0,incremented.bits,width,true,true).bits:source);
        current.sigmaKnownMask=uint16_t(mask);
        c.quotientIncrement=correction;
        // Compute the final carry from the subtraction even when the remainder was corrected to zero.
        // A negative divisor uses the subtraction carry directly. A positive divisor inverts it.
        const auto comparison=divideAdd(source,divisor,width,true,true);
        c.finishCarry=(!comparison.carry)!=c.divisorNegative;c.phase=DividePhase::SignCorrected;
    }

    current.divideContext=c;current.multiplyContext.reset();
    return false;
}

template bool ExecutionUnit::divide<ExecutionUnit::DivideOp::StartSigned>(Sample, Sample);
template bool ExecutionUnit::divide<ExecutionUnit::DivideOp::Iterate>(Sample, Sample);
template bool ExecutionUnit::divide<ExecutionUnit::DivideOp::Restore>(Sample, Sample);
template bool ExecutionUnit::divide<ExecutionUnit::DivideOp::CorrectRemainder>(Sample, Sample);

void ExecutionUnit::divideFinish() {
    const auto& c=*current.divideContext;

    if (current.multiplyContext||c.width!=operandWidth()||!c.finishCarry||
        c.phase!=(c.signedMode?DividePhase::SignCorrected:DividePhase::Restored))
        { unsupported("arithmetic finish without uniquely qualified restored divide context"); }

    const unsigned mask=operandWidth()==8?0xFF:0xFFFF;
    const auto value=readSource(0x2A).require(uint16_t(mask))&mask;
    const uint16_t flags=uint16_t((*c.finishCarry?0x801:0)|0x10|pzsFlags(uint16_t(value),operandWidth()));
    const uint16_t old=current.regs[14].value_or(0),known=current.regs[14]?current.regKnownMasks[14]:0;
    current.regs[14]=uint16_t((old&~0x8D5u)|flags);current.regKnownMasks[14]=uint16_t(known|0x8D5);

    if (c.signedMode){ current.divideContext->phase=DividePhase::Finished; }else { current.divideContext.reset(); }
}

void ExecutionUnit::multiplyFinish() {
    if (!current.multiplyContext || current.multiplyContext->width!=operandWidth())
        { unsupported("arithmetic finish without compatible known multiply context"); }

    const unsigned width=operandWidth();
    const uint16_t mask=width==8?0xFF:0xFFFF;
    const uint16_t high=readSource(0x2A).require(mask)&mask, low=readSource(0x18).require(mask)&mask;
    const bool extension=current.multiplyContext->signedMode&&bool(low&(1u<<(width-1)));
    const bool overflow=high!=(extension?mask:0);
    const uint16_t flags=uint16_t(unsigned(overflow)*0x801u|0x10u|pzsFlags(high,width));
    const uint16_t old=current.regs[14].value_or(0), known=current.regs[14]?current.regKnownMasks[14]:0;
    current.regs[14]=uint16_t((old&~0x8D5u)|flags);current.regKnownMasks[14]=uint16_t(known|0x8D5);
    // Clear multiply state once AJ17 finishes; divide state is managed separately.
    current.multiplyContext.reset();
}

void ExecutionUnit::adjust(Sample m, bool asciiMode) {
    // AJ0A will perform ASCII adjustment (AAA/AAS) and AJ0B decimal adjustment
    // (DAA/DAS). Both will use the IU's add/subtract selection and update SIGMA
    // and FLAGS. Both ROM paths retain M in TMP1C, so the traces cannot tell
    // us which input the hardware uses.
    const uint16_t mask = asciiMode ? 0xFFFF : 0xFF;
    const uint16_t a = m.require(mask) & mask;

    if (!current.regs[0x1C]) { unsupported("adjust retained TMP1C is unknown"); }

    const Sample retained{*current.regs[0x1C], current.regKnownMasks[0x1C]};

    if ((retained.require(mask) & mask) != a)
        { unsupported("adjust M and retained TMP1C differ: correction input selection unresolved"); }

    if (instruction.adjustAlu() != Alu::Add && instruction.adjustAlu() != Alu::Sub)
        { unsupported("adjust instruction-unit add/subtract selection unresolved"); }

    const bool subtract = instruction.adjustAlu() == Alu::Sub;
    const uint16_t oldFlags = reg(0x0E);
    const bool low = (oldFlags & 0x10) || (a & 0xF) > 9;
    const bool high = (oldFlags & 1) || (a & 0xFF) > 0x99;
    const uint16_t correction = uint16_t((low ? 6 : 0) +
        (asciiMode ? (low ? 0x100 : 0) : (high ? 0x60 : 0)));
    const uint16_t result = uint16_t((subtract ? a - correction : a + correction) & mask);
    const bool overflow = ((subtract ? a ^ correction : ~(a ^ correction)) & (a ^ result) & 0x80) != 0;
    const bool lowBorrow = subtract && low && (a & 0xFF) < 6;
    const bool carryFlag = asciiMode ? low : high || lowBorrow;
    const uint16_t flags = uint16_t(unsigned(carryFlag) | (unsigned(low) << 4) |
        pzsFlags(result, 8) | (unsigned(overflow) << 11));
    current.sigma = asciiMode ? uint16_t(result & 0xFF0F) : result;
    current.sigmaKnownMask = mask; // Only the low byte of SIGMA is written to AL.
    current.regs[0x0E] = uint16_t((oldFlags & ~0x8D5) | flags);
    current.regKnownMasks[0x0E] = 0xFFFF;
}

void ExecutionUnit::shift(Sample m) {
    // AJ02 performs a single-bit shift or rotate; BC03 handles multi-bit loops.
    enum class Fill { Zero, Edge, Carry, Sign };
    bool left = false, rotate = false;
    Fill fill = Fill::Zero;
    switch (instruction.shiftAlu()) {
        case Alu::Rol: left = true; rotate = true; fill = Fill::Edge; break;
        case Alu::Ror: rotate = true; fill = Fill::Edge; break;
        case Alu::Rcl: left = true; rotate = true; fill = Fill::Carry; break;
        case Alu::Rcr: rotate = true; fill = Fill::Carry; break;
        case Alu::Shl: left = true; break;
        case Alu::Shr: break;
        case Alu::Sar: fill = Fill::Sign; break;
        default: unsupported("SHIFT_ROTATE instruction-unit route selection unresolved");
    }
    const unsigned width = operandWidth();
    const uint16_t mask = width == 8 ? 0xFF : 0xFFFF;
    const uint16_t signMask = uint16_t(1u << (width - 1));
    const uint16_t input = m.require(mask) & mask, oldFlags = reg(0x0E);
    const bool carry = (input & (left ? signMask : 1)) != 0;
    const bool inserted = fill == Fill::Edge ? carry : fill == Fill::Carry ? bool(oldFlags & 1) :
                          fill == Fill::Sign ? bool(input & signMask) : false;
    const uint16_t result = uint16_t(left ? ((input << 1) | unsigned(inserted)) & mask :
        (input >> 1) | (inserted ? signMask : 0));
    const bool sign = (result & signMask) != 0;
    const bool overflow = left ? sign != carry : rotate ? sign != bool(result & (signMask >> 1)) :
                          fill == Fill::Zero ? bool(input & signMask) : false;
    uint16_t flags = uint16_t(unsigned(carry) | (unsigned(overflow) << 11));
    const uint16_t flagMask = rotate ? 0x801 : 0x8D5;

    if (!rotate) {
        // On the 80286, left shifts copy input bit 3 into AF and right shifts set AF = 1.
        flags |= uint16_t((left ? (input & 8) << 1 : 0x10) | pzsFlags(result, width));
    }

    current.sigma = result;
    current.sigmaKnownMask = mask;
    current.regs[0x0E] = uint16_t((oldFlags & ~flagMask) | flags);
    current.regKnownMasks[0x0E] = 0xFFFF;
}

void ExecutionUnit::explainStop(const std::string& reason) {
    if (!model.trace) { return; }

    auto value = [](const std::optional<uint16_t>& v) { return v ? hex(*v) : "????"; };
    std::string immediate = "????";
    try {
        immediate = value(instruction.immediate(immediateCursor));
    } catch (const Unsupported&) {
        // If the immediate operand is unavailable, log it as unknown and keep the original stop reason.
    }
    log.push_back("STOP BEFORE COMMIT " + reason);
    const auto& diagnostics = instruction.synthesized.diagnostics;
    log.push_back("IU context only: opcode=" + hex(diagnostics.opcode, 2) +
        " entry=" + (instruction.synthesized.lengthFault ? std::string("IU_LENGTH_FAULT") : hex(instruction.entry(), 3)) + " width=" + std::to_string(operandWidth()) +
        " IP_NEXT=" + hex(instruction.nextIp()) + " immediate=" + immediate +
        " EA=" + value(instruction.synthesized.issue.effectiveOffset) + " segment=" + (instruction.physical.seg.known == 3 ? data::source_names[8 + instruction.physical.seg.bits] : "unknown"));

    for (const auto& step : diagnostics.entrySteps) {
        log.push_back("IU PLA01 input=" + hex(step.inputs, 3) + " known=" + hex(step.knownInputs, 3) +
            " output=" + hex(step.outputs, 3) + " known=" + hex(step.knownOutputs, 3));
    }

    for (const auto& step : diagnostics.steps) {
        log.push_back("IU PLA02 state=" + hex(step.state, 2) + " byte=" + hex(step.byte, 2) +
            " cursor=" + std::to_string(step.cursor) + " consume=" + (step.consumed ? "yes" : "no") +
            " input=" + hex(step.inputs, 4) + " output=" + hex(step.outputs, 3));
    }

    for (unsigned port = 0; port < 2; ++port) {
        if (const auto operand = instruction.operand(port)) {
            log.push_back("op" + std::to_string(port) + "=" + data::source_names[operand->index] +
                " shift=" + std::to_string(operand->shift) + " width=" + std::to_string(operand->width));
        }
    }

    std::string registers = "Known registers:";

    for (unsigned n = 0; n < current.regs.size(); ++n)
        { if (current.regs[n]) { registers += " " + std::string(data::source_names[n]) + "=" + hex(*current.regs[n]); } }

    log.push_back(registers);
    log.push_back("Internal state: SIGMA=" + value(current.sigma) +
        " code-offset=" + value(current.codeOffset) +
        " fetch-address=" + (current.fetchAddress ? hex(*current.fetchAddress, 6) : "unknown") +
        " IP-written=" + (ipWritten ? "yes" : "no") +
        " prefix-read-qualified=" + (sequencerFlags.prefixReadQualified ? "yes" : "no") +
        " forwarding-phase=" + std::to_string(unsigned(forwardPhase)) +
        " explicit-lock=" + (current.explicitLock ? (*current.explicitLock ? "active" : "inactive") : "unknown") +
        " final-transfer=" + (current.finalTransfer ? (*current.finalTransfer ? "yes" : "no") : "unknown") +
        " SIGMA-known=" + hex(current.sigmaKnownMask) + " COUNT_TMP-known=" + hex(current.regKnownMasks[0x2D]) +
        " comparison=" + value(current.comparisonFlags) + " address=" + value(current.addressOffset) + " stride=" + value(current.addressStride) +
        " privilege=" + (current.privilegeLevel ? std::to_string(*current.privilegeLevel) : "unknown") +
        " pending-read=" + (memory.pending() ? "yes" : "no") +
        " pending-completion=" + (pendingCompletion ? "yes" : "no") +
        " count-condition=" + value(countSample) + " condition-known=" + hex(countSampleKnownMask) +
        " return-continuation=" + value(returnAddress) +
        " pending-branch=" + (pendingBranch ? hex(pendingBranch->next, 3) : "none"));

}

void ExecutionUnit::testDescriptor(unsigned command, Sample descriptor) {
    if (!current.protectionOperation || !(*current.protectionOperation<=3 || *current.protectionOperation==5 ||
        *current.protectionOperation==7 || *current.protectionOperation==8 || *current.protectionOperation==9 || *current.protectionOperation==0x0A ||
        *current.protectionOperation==0x0C || *current.protectionOperation==0x0D || *current.protectionOperation==0x0E)) {
        unsupported("saved descriptor test input mapping unresolved");
    }

    if (!current.privilegeLevel || *current.privilegeLevel>3) { unsupported("descriptor test needs known CPL"); }

    const uint16_t upper=descriptor.require(0xFFFF);
    const unsigned access=upper>>8, dpl=(access>>5)&3, cpl=*current.privilegeLevel;
    const unsigned rpl=readSource(0x1A).require(3)&3;
    const unsigned context=*current.protectionOperation;
    // Pack descriptor access rights and privilege comparisons (C13: RPL>ref,
    // C14: DPL==ref, C15: DPL>ref) into the protection PLA input word.
    unsigned status=0;

    for (unsigned bit=0;bit<4;++bit) { status|=((~access>>bit)&1)<<(9-bit); }

    const bool query=command==0x30 && context<=3;
    const bool returning=!query && (context==1 || context==0x0A);

    if (returning && !current.returnPrivilege) { unsupported("return descriptor reference privilege unknown"); }

    const bool inwardStack=context==0x0E;

    if (inwardStack && !current.inwardPrivilege) { unsupported("inward stack reference privilege unknown"); }

    const unsigned reference=returning ? *current.returnPrivilege : inwardStack ? *current.inwardPrivilege : cpl;
    const bool privilegeFailure=(context>=0x0C || context==9 || returning) ? dpl>reference : std::max(cpl,rpl)>dpl;
    status|=(!(access&0x10)<<5) | ((!!(access&0x80))<<4) |
        ((rpl>reference)<<2) | ((dpl==reference)<<1) | privilegeFailure;
    const auto output=protectionPla(protectionInputs(command|*current.protectionOperation,status));
    const unsigned target=output&0x7FF;
    const bool descriptorFault=(output&0x10000) && (target==0x5DB || target==0x5F1 || target==0x5F2);

    if (output!=0 && !(query && output==0xBE3) && !descriptorFault && (!(output&0x800) || (target!=0x4B1 && target!=0x4B2 &&
        !(context==0x0D && target==0x4D7) && !(context==0x0C && target==0x4D4) &&
        !(context==7 && target==0x469) && !(context==9 && target==0x4F2)))) {
        unsupported("descriptor rejection/gate/fault route unresolved: PLA="+hex(output,5));
    }

    if (protectionRedirect) { unsupported("overlapping protection redirects unresolved"); }

    // PLA descriptor writeback flags: bit 15 sets Accessed, bit 14 sets TSS Busy.
    if (output&0x8000) { current.regs[0x19]=uint16_t(upper|0x0100); }

    if (context==7 && (output&0x4000)) { current.regs[0x19]=uint16_t(upper|0x0200); }

    if (context==7 && target==0x469) {
        if (!taskCause) { unsupported("validated TSS has no switch cause"); }

        sequencerFlags.taskSwitchActive=true;
    }

    if (descriptorFault) { sequencerFlags.privilegeFaultQualified=true; }

    if (inwardStack && (target==0x4B1 || target==0x4B2)) {
        // Short TSS words and invalid stack selectors still take #TS.
        // After accepting this descriptor a frame write takes #SS(new SS).
        sequencerFlags.tssAccess=false;
    }

    if (output&0x800) { protectionRedirect=ProtectionRedirect{uint16_t(output&0x7FF),3}; }
}

void ExecutionUnit::testSelector(unsigned command, Sample input) {
    const auto selector=input.require(0xFFFF);
    unsigned status=((selector&4)?0u:0x20u) | ((selector&0xFFFC)?0u:0x10u);

    if (command==9) {
        if (!current.selectedCache || !current.privilegeLevel || *current.privilegeLevel>3) {
            unsupported("segment selector test needs selected bank and CPL");
        }

        status|=(*current.selectedCache!=2 ? 0x40u:0u) | ((selector&3)==*current.privilegeLevel ? 2u:0u);
    }

    if (command==2 || command==3) {
        const auto level=command==2 ? current.privilegeLevel :
            current.protectionOperation==0x0E ? current.inwardPrivilege : current.returnPrivilege;

        if (!level || *level>3) { unsupported("return selector reference privilege unknown"); }

        status|=((selector&3)==*level ? 2u:0u) | ((selector&3)<*level ? 1u:0u);
    }

    const auto output=protectionPla(protectionInputs(command,status));
    const bool nullSegment=(command==9 && output==0xB59) || (command==0x0A && output==0xB6A) ||
        (command==0x0B && output==0xB73) || (command==7 && output==0xBA0) ||
        ((command==4 || command==5 || command==6) && output==0xCBD);
    const bool selectorFault=(output&0x10000) && (output&0x7FF)==0x5D1;
    const bool queryFailure=command==8 && output==0xBE7;

    if (output!=0x2000 && !((command==7 || command==5 || command==3) && output==0) && !(command==2 && output==0x2D8D) && !nullSegment && !selectorFault && !queryFailure) {
        unsupported("selector protection fault/null dispatch unresolved: PLA="+hex(output,5));
    }

    if (command==2 && !selectorFault) {
        current.returnPrivilege=uint8_t(selector&3);
    }

    if (selectorFault) { sequencerFlags.privilegeFaultQualified=true; }

    if (queryFailure) { sequencerFlags.protectionQueryFailed=true; }

    if ((command==2 || nullSegment || selectorFault || queryFailure) && (output&0x800)) {
        if (protectionRedirect) { unsupported("overlapping selector redirects"); }

        protectionRedirect=ProtectionRedirect{uint16_t(output&0x7FF),3};
    }
}

void ExecutionUnit::testIdtGate(unsigned command, Sample descriptor) {
    if (!current.privilegeLevel || *current.privilegeLevel>3) { unsupported("IDT gate test requires CPL"); }

    const unsigned ar=descriptor.require(0xFF00)>>8;
    unsigned status=0;

    for (unsigned bit=0;bit<4;++bit) { status|=((~ar>>bit)&1)<<(9-bit); }

    status|=(!(ar&0x10)<<5) | ((!!(ar&0x80))<<4) | (*current.privilegeLevel>((ar>>5)&3));
    const auto output=protectionPla(protectionInputs(command,status));

    if (output!=0 && output!=0xD4C && output!=0xD4D && output!=0xCC7 && output!=0x10DF6) { unsupported("IDT rejection/task gate route unresolved: PLA="+hex(output,5)); }

    if (output==0xCC7) { taskCause=TaskCause::Nested; }

    if (output&0x10000) { sequencerFlags.privilegeFaultQualified=true; }

    if (output&0x800) {
        if (protectionRedirect) { unsupported("overlapping IDT redirects"); }

        protectionRedirect=ProtectionRedirect{uint16_t(output&0x7FF),3};
    }
}

void ExecutionUnit::testGate(unsigned command) {
    if (!current.privilegeLevel || *current.privilegeLevel>3) { unsupported("gate test needs known CPL"); }

    const unsigned access=readSource(0x19).require(0xFF00)>>8;
    unsigned status=0;

    for (unsigned bit=0;bit<4;++bit) { status|=((~access>>bit)&1)<<(9-bit); }

    status|=(!(access&0x10)<<5) | ((!!(access&0x80))<<4) |
        (std::max(unsigned(*current.privilegeLevel),unsigned(readSource(0x1A).require(3)&3))>((access>>5)&3));
    const auto output=protectionPla(protectionInputs(command,status));

    if (output!=0 && output!=0x0CC4 && output!=0x0CC1 && output!=0xCC7 && output!=0x6C65 && output!=0x10DF0 && output!=0x10DF2) { unsupported("gate rejection/task route unresolved: PLA="+hex(output,5)); }

    if (output==0xCC7 || output==0x6C65) { taskCause=command==0x38?TaskCause::Jump:TaskCause::Nested; }

    if (output==0x6C65) {
        sequencerFlags.taskSwitchActive=true; current.regs[0x19]=uint16_t(readSource(0x19).require(0xFFFF)|0x0200);
    }

    if (protectionRedirect) { unsupported("overlapping gate redirects"); }

    if (output&0x10000) { sequencerFlags.privilegeFaultQualified=true; }

    if (output&0x800) { protectionRedirect=ProtectionRedirect{uint16_t(output&0x7FF),2}; }
}

std::optional<ProtectionFault> ExecutionUnit::controlBit(unsigned destination) {
    // Apply the IU-selected single-bit operation (CLC/STC/CMC/CLD/STD/CLI/STI/CLTS).
    if (!instruction.bitControl()) { unsupported("missing IU bit-control selection"); }

    const auto c = *instruction.bitControl();

    if ((c.target != 0x0E && c.target != 0x17) || c.bit >= 16 ||
        (c.action != BitAction::Clear && c.action != BitAction::Set && c.action != BitAction::Toggle))
        { unsupported("invalid IU bit-control selection"); }

    if (destination == c.target || (c.target == 0x0E && destination == 0x2E))
        { unsupported("primary/bit-control publication priority unresolved"); }

    if (c.target == 0x0E && c.bit == 9) {
        if (current.interrupts && c.action == BitAction::Toggle) {
            unsupported("IF toggle with explicit interrupt inputs unresolved");
        }

        // CPL 0 is always allowed; CPL > 0 requires CPL <= IOPL (in real mode IOPL is effectively 0).
        if (!current.privilegeLevel || *current.privilegeLevel > 3)
            { unsupported("IF bit control requires known privilege level0..3"); }

        if (*current.privilegeLevel) {
            const bool protectedMode = (readSource(0x17).require(1) & 1) != 0;
            const unsigned iopl = protectedMode ? (readSource(0x0E).require(0x3000) >> 12) & 3 : 0;

            if (*current.privilegeLevel > iopl) {
                return ProtectionFault{"IF bit-control privilege violation"};
            }
        }
    }

    const uint16_t mask = uint16_t(1u << c.bit);
    const uint16_t old = current.regs[c.target].value_or(0);
    const uint16_t known = current.regs[c.target] ? current.regKnownMasks[c.target] : 0;

    if (c.target == 0x0E && c.bit == 9 && c.action == BitAction::Set) {
        // A held INTR skips the boundary that first raises IF. A second STI
        // can admit that request, and single-step can trap on the first STI.
        sequencerFlags.inhibitNewlyEnabledIntr = (known & mask)
            ? std::optional<bool>((old & mask) == 0) : std::nullopt;
    }

    if (c.target == 0x0E && c.bit == 9 && c.action == BitAction::Clear && current.interrupts) {
        current.interrupts->retainedIntr = false;
    }

    if (c.action == BitAction::Toggle && !(known & mask))
        { unsupported("bit toggle requires known selected input lane"); }

    const bool output = c.action == BitAction::Set || (c.action == BitAction::Toggle && !(old & mask));
    current.regs[c.target] = uint16_t((old & ~mask) | (output ? mask : 0));
    current.regKnownMasks[c.target] = uint16_t(known | mask);
    return std::nullopt;
}

bool ExecutionUnit::retireWhen(bool condition) const {
    if (pendingCompletion) { unsupported("overlapping completion requests unresolved"); }

    return condition;
}

ExecutionUnit::Branch ExecutionUnit::branchTo(int target, bool taken, BranchMode mode) const {
    if (pendingCompletion) { unsupported("branch in completion slot unresolved"); }

    if (pendingBranch && (pendingBranch->returning || mode != BranchMode::Conditional)) {
        unsupported("branch in a pending branch slot unresolved");
    }

    if (taken && (target < 0 || unsigned(target) >= MicrocodeSize)) { unsupported("taken branch outside ROM"); }

    if (taken && pendingBranch && pendingBranch->taken) { unsupported("two taken branches across one delay slot unresolved"); }

    return {uint16_t(target), taken, mode == BranchMode::Return};
}

MicrostepResult ExecutionUnit::step() {
    if (drainingFaultTransfers) {
        if (!memory.transfersComplete()) {
            return MicrostepResult::Waiting;
        }

        memory.abortResponses();
        drainingFaultTransfers = false;
    }

    if (instructionFaultPending) {
        validateFaultEntry(model.faultEntry);
        const auto offset = streaming ? reg(13) : 0;
        const bool protectedMode = readSource(0x17).require(1) & 1;
        if (!memory.transfersComplete()) {
            return MicrostepResult::Waiting;
        }

        memory.abortResponses();

        if (streaming) {
            frontEnd.clear();
            busInterface.flushPrefetch(offset);
        }

        current.faultAcknowledged = false;

        if (protectedMode) { current.faultStatusInputs=0x10; }

        instructionFaultPending = false;
        faultDelivery = true;

        if (model.trace) { log.push_back("IU_LENGTH_FAULT -> u" + hex(pc,3)); }

        return MicrostepResult::Advanced;
    }

    return executeMicrocode();
}

Result ExecutionUnit::run() {
    for (; isHalted || ticks < model.maxSteps;) {
        try {
            const auto result = advanceExecution();

            if (isHalted) { return {Stop::Halted, {}, ticks}; }
            if (result == MicrostepResult::Completed) { return {Stop::Completed, {}, ticks}; }
            if (result == MicrostepResult::Waiting) {
                return {Stop::Waiting, "u" + hex(pc, 3) + ": waiting for the bus", ticks};
            }
        } catch (const Unsupported& e) {
            std::string reason = "u" + hex(pc, 3) + ": " + e.what();
            explainStop(reason);
            return {Stop::Unsupported, reason, ticks};
        }
    }

    return {Stop::StepLimit, "microstep limit reached", ticks};
}

} // namespace marty::mc286

namespace marty::mc286 {

// Handles microcode writes to INDEXED_REG (0x3C) while LOADALL is active.
void ExecutionUnit::loadAllRegister(unsigned index, Sample value) {
    // LOADALL streams 27 words from physical 0800h through the register file
    // in descending order. The last word (AX) has its own direct transfer.

    if (index > 0x1A) { unsupported("LOADALL register index out of range"); }
    if (index == 0x17 || index == 0x0E) {
        // MSW preserves an already-set PE bit (cannot leave protected mode with LOADALL)
        // FLAGS follows the newly loaded mode, at CPL 0.
        writeDestination(index, value, FlagsWrite::RestoreBeforeRni);
        return;
    }
    current.regs[index] = value.require(0xFFFF);
    current.regKnownMasks[index] = 0xFFFF;
    if (index == 0x0D) { ipWritten = true; }
}

// Handles microcode writes to the descriptor caches while LOADALL is active.
void ExecutionUnit::loadAllCacheWord(Sample value) {
    // COUNT descends from 23 to 0. Each cache has a low base word, a
    // packed base-high/access word and a limit, independent of its selector.
    const unsigned count = readSource(0x2D).require(0xFFFF);
    if (!sequencerFlags.loadAll || count >= 24) { unsupported("invalid LOADALL cache index"); }
    const unsigned slot = 23 - count;
    SegmentCache* banks[] = {
        &current.segmentCaches[0], &current.segmentCaches[1],
        &current.segmentCaches[2], &current.segmentCaches[3],
        &current.globalTable, &current.localTable, &current.interruptTable, &current.taskState
    };
    auto& cache = *banks[slot / 3];
    const auto word = value.require(0xFFFF);
    switch (slot % 3) {
        case 0:
            cache.base = word;
            cache.baseKnownMask = 0xFFFF;
            break;
        case 1:
            cache.base = uint32_t(*cache.base) | (uint32_t(word & 0xFF) << 16);
            cache.baseKnownMask = 0xFFFFFF;
            cache.access = uint8_t(word >> 8);
            break;
        case 2:
            cache.limit = word;
            break;
    }
}

ExecutionUnit::AddressResult ExecutionUnit::busAddress(bool write) const {
        if (!current.addressOffset || !current.addressSegment)
            { unsupported("bus request before known address and segment"); }

        if (*current.addressSegment == 0x34 && sequencerFlags.loadAll && !write) {
            return {*current.addressOffset, std::nullopt};
        }
        if (*current.addressSegment==0x3F) {
            if (!sequencerFlags.tssAccess || !current.taskState.baseKnown() || !current.taskState.limit) {
                unsupported("TSS request requires prepared access and known TR cache");
            }

            if (uint32_t(*current.addressOffset)+operandWidth()/8-1>*current.taskState.limit) {
                // The outgoing save starts at DS. Its fault drain copies the
                // visible TR to X0. On the incoming backlink and LDTR words
                // X0 instead holds the destination selector for the #TS code.
                const bool outgoingDs = write && *current.addressOffset==0x28;
                const bool backlink = write && *current.addressOffset==0 && taskCause==TaskCause::Nested;
                const bool incomingLdtr = !write && *current.addressOffset==0x2A;

                if (sequencerFlags.taskSwitchActive && taskCause && operandWidth()==16 && (outgoingDs || backlink || incomingLdtr)) {
                    return {0, ProtectionFault{"task-switch word exceeds TSS limit",ProtectionFaultKind::GeneralSelector}};
                }

                if (!write && operandWidth()==16 && !sequencerFlags.taskSwitchActive && current.inwardPrivilege) {
                    const unsigned stackOffset = 2 + 4u * *current.inwardPrivilege;

                    if (*current.inwardPrivilege < 3 && (*current.addressOffset==stackOffset || *current.addressOffset==stackOffset+2)) {
                        return {0, ProtectionFault{"privilege stack word exceeds TSS limit",ProtectionFaultKind::GeneralSelector}};
                    }
                }

                unsupported("TSS limit fault delivery unresolved");
            }

            return {(*current.taskState.base+*current.addressOffset)&0xFFFFFF, std::nullopt};
        }

        if (*current.addressSegment==0x37 || *current.addressSegment==0x38) {
            const auto& table=*current.addressSegment==0x37 ? current.globalTable : current.localTable;

            if (*current.addressSegment==0x38 && !(table.access.value_or(0) & 0x80)) {
                return {0, ProtectionFault{"LDT not present",ProtectionFaultKind::GeneralSelector}};
            }

            if (!table.baseKnown() || !table.limit) { unsupported("descriptor request needs known table geometry"); }

            if (uint32_t(*current.addressOffset)+operandWidth()/8-1>*table.limit) {
                return {0, ProtectionFault{"descriptor outside table limit",ProtectionFaultKind::GeneralSelector}};
            }

            return {(*table.base+*current.addressOffset)&0xFFFFFF, std::nullopt};
        }

        if (*current.addressSegment==0x36){
            const auto& table=current.interruptTable;

            if (!table.baseKnown()||!table.limit){ unsupported("IDT request requires explicit table base/limit"); }

            if (*table.base>0xFFFFFF) { unsupported("invalid IDT base"); }

            if (uint32_t(*current.addressOffset)+operandWidth()/8-1>*table.limit) {
                return {0, ProtectionFault{"IDT word exceeds table limit",ProtectionFaultKind::InterruptTableLimit}};
            }

            return {(*table.base+*current.addressOffset)&0xFFFFFF, std::nullopt};
        }

        if (*current.addressSegment < 8 || *current.addressSegment > 11)
            { unsupported("non-segment address context"); }

        const bool protectedMode=model.explicitSegmentCaches && (readSource(0x17).require(1)&1);
        const bool innerStack = protectedMode && write && stackTransition && *current.addressSegment==9;
        const auto faultKind=innerStack ? ProtectionFaultKind::StackSelector :
                             protectedMode && *current.addressSegment==10 ? ProtectionFaultKind::StackZero : ProtectionFaultKind::GeneralZero;
        const unsigned last=uint32_t(*current.addressOffset)+operandWidth()/8-1;

        if (last>0xFFFF) { return {0, ProtectionFault{"segment span exceeds 16-bit offset limit",faultKind}}; }

        if (model.explicitSegmentCaches){
            const auto& cache=current.segmentCaches[*current.addressSegment-8];

            if (!cache.baseKnown()||!cache.limit){ unsupported("bus request needs known segment cache base/limit"); }

            if (*cache.base>0xFFFFFF){ unsupported("invalid segment cache base"); }

            // Expand-down segment caches installed via LOADALL are honored even in real mode.
            bool expandDown=cache.access && (*cache.access & 0x9C)==0x94;
            const bool escOperand=instruction.synthesized.coprocessorCommand && !faultDelivery && !eventDelivery &&
                                  (current.protectionOperation==0x28 || current.protectionOperation==0x29);

            if (protectedMode || escOperand) {
                if (!cache.access) { unsupported("data access needs known cached rights"); }

                const unsigned access=*cache.access;
                const bool code=access&8, readable=access&2;

                if (!(access&0x80) || (write ? code || !readable : code && !readable)) {
                    return {0, ProtectionFault{"segment access rights violation",faultKind}};
                }

                expandDown=!code && (access&4);
            }

            if (expandDown ? *current.addressOffset<=*cache.limit : last>*cache.limit) {
                return {0, ProtectionFault{"segment-cache limit crossing",faultKind}};
            }

            return {(*cache.base+*current.addressOffset)&0xFFFFFF, std::nullopt};
        }

        return {((uint32_t(reg(*current.addressSegment)) << 4) + *current.addressOffset) & 0xFFFFFF, std::nullopt};
}

ExecutionUnit::AddressResult ExecutionUnit::portAddress() const {
        if (!current.addressOffset || current.addressSegment!=0x34)
            { unsupported("I/O request requires known absolute offset context"); }

    // The ESC command/status path reaches its internal port at every CPL
    // and IOPL. Direct program I/O to the same address still uses IOPL.
    if (instruction.synthesized.coprocessorCommand && (*current.addressOffset == 0xF8 || *current.addressOffset == 0xFC)) {
        return {*current.addressOffset, std::nullopt};
    }

        if (!current.privilegeLevel || *current.privilegeLevel>3) {
            unsupported("I/O privilege qualification requires known CPL");
        }

        if (*current.privilegeLevel) {
            if (!(readSource(0x17).require(1)&1)) { unsupported("nonzero real-mode I/O privilege unresolved"); }

            const unsigned iopl=(readSource(0x0E).require(0x3000)>>12)&3;

            if (*current.privilegeLevel>iopl) { return {0, ProtectionFault{"I/O privilege violation", ProtectionFaultKind::IoPrivilege}}; }
        }

        return {*current.addressOffset, std::nullopt};
}

}

