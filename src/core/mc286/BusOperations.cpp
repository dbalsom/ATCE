// SPDX-License-Identifier: MIT
// Copyright (C) 2026-2027 Daniel Balsom
#include "ExecutionUnit.h"

namespace marty::mc286 {

ExecutionUnit::Sample ExecutionUnit::operandFromBusQueue() const {
    return {memory.peek(), memory.responseKnownMask()};
}

void ExecutionUnit::acceptOperand(Sample reply) {
    if (forwardPhase != ForwardPhase::None) {
        unsupported("ordinary response acceptance overlaps forwarding ownership");
    }

    memory.pop();
    current.regs[0x30] = reply.bits;
    current.regKnownMasks[0x30] = reply.knownMask;
}

void ExecutionUnit::acknowledgeForward() {
    (void)memory.peek();

    if (forwardPhase == ForwardPhase::Acknowledged) { unsupported("duplicate forwarding acknowledgement"); }

    if (forwardPhase == ForwardPhase::Written) {
        memory.pop();
        forwardPhase = ForwardPhase::None;
    } else { forwardPhase = ForwardPhase::Acknowledged; }
}

bool ExecutionUnit::canIssueTransfer(const AddressResult& pins, bool write) const {
    return pins.fault || !memory.usesClockedBus() || (!pendingFault && memory.requestSlotAvailable(write));
}

void ExecutionUnit::recordTransfer(uint32_t address, bool write, bool prefix, bool io) {
    memory.requests.push_back({address, operandWidth(), write, current.explicitLock, current.finalTransfer, prefix, io});

    if (current.finalTransfer == true) {
        current.explicitLock = false;
        current.finalTransfer = false;
        sequencerFlags.prefixReadQualified = false;
    }
}

std::optional<ProtectionFault> ExecutionUnit::readBus(const AddressResult& pins, bool io, bool allowPrefix) {
    if (pins.fault) { return pins.fault; }

    const bool prefix = instruction.lockPrefix() && allowPrefix;
    memory.read(pins.address, operandWidth(), 0, io);
    sequencerFlags.prefixReadQualified = prefix;
    recordTransfer(pins.address, false, prefix, io);
    return std::nullopt;
}

std::optional<ProtectionFault> ExecutionUnit::writeBus(const AddressResult& pins, Sample data, bool io, bool forward, bool endPrefix) {
    if (pins.fault) { return pins.fault; }

    if (forward && forwardPhase == ForwardPhase::Written) { unsupported("duplicate forwarded write before acknowledgement"); }

    const auto value = data.require(operandWidth() == 8 ? 0xFF : 0xFFFF);
    memory.write(pins.address, operandWidth(), value, 0, io);
    recordTransfer(pins.address, true, sequencerFlags.prefixReadQualified, io);

    if (endPrefix) { sequencerFlags.prefixReadQualified = false; }

    if (forward) {
        if (forwardPhase == ForwardPhase::Acknowledged) {
            memory.pop();
            forwardPhase = ForwardPhase::None;
        } else { forwardPhase = ForwardPhase::Written; }
    }

    return std::nullopt;
}

unsigned ExecutionUnit::rejectDescriptorQuery() {
    const auto output = protectionPla(protectionInputs(8, 0x10));

    if (output != 0xBE7) { unsupported("query table rejection PLA route unknown"); }

    protectionRedirect.reset();
    sequencerFlags.protectionQueryFailed = true;
    return output & 0x7FF;
}

bool ExecutionUnit::applyCoprocessorProtection(unsigned test, Sample msw, bool statusPoll, unsigned& nextPc) {
    // WAIT raises #NM only if both MP and TS are set. Either bit being clear rules out #NM even if the other is unknown.
    // ESC raises #NM if either EM or TS is set, even if the other bit is unknown.
    const bool wait = test == 0x2A;
    const uint16_t mask = wait ? 0x0A : 0x0C;

    if (!(msw.knownMask & mask & (wait ? ~msw.bits : msw.bits))) { (void)msw.require(mask); }

    const unsigned status = (msw.bits & 2 ? 0 : 0x200) | (msw.bits & 4 ? 0 : 0x100)
                          | (msw.bits & 8 ? 0 : 0x080);
    auto output = protectionPla(protectionInputs(test, status));

    if (output == 0) { return true; }

    if (test == 0x28 && output != 0xAD5) {
        // Memory ESC with an available coprocessor. Expand-down segments keep FFFFh
        // in X8 and skip loading the segment's normal upper limit.
        bool expandDown = false;

        if (model.explicitSegmentCaches) {
            const auto& access = current.segmentCaches.at(instruction.segment()-8).access;

            if (!access) { unsupported("ESC dispatch needs operand segment type"); }

            expandDown = (*access & 0x1C) == 0x14;
        }

        output = protectionPla(protectionInputs(test, status | unsigned(expandDown)));

        if (protectionRedirect || !(output & 0x800)) { unsupported("invalid memory ESC protection redirect"); }

        protectionRedirect = ProtectionRedirect{uint16_t(output & 0x7FF), 3};
        return true;
    }

    if (output != 0xAD5) { unsupported("unknown coprocessor availability output"); }

    const auto target = uint16_t(output & 0x7FF);
    if (!memory.transfersComplete()) {
        return false;
    }

    beginCoprocessorFault(target);

    // For FNSTSW/FNSTCW, delay the fault redirect by three microinstructions. The third can
    // send the command to the coprocessor, but the fault occurs before the port read.
    if (statusPoll) {
        protectionRedirect = ProtectionRedirect{target, 3};
        return true;
    }

    nextPc = target;
    return true;
}

void ExecutionUnit::beginCoprocessorFault(uint16_t target) {
    validateFaultEntry(target);
    beginFaultDelivery(streaming ? reg(13) : 0);
}

void ExecutionUnit::prepareCoprocessorOperand() {
    const auto segment=instruction.segment();
    const auto& cache=current.segmentCaches.at(segment-8);

    if (!current.coprocessorOperandRead || !current.coprocessorUpperLimit ||
        (model.explicitSegmentCaches && !cache.baseKnown())) {
        unsupported("incomplete 287 operand channel setup");
    }

    const auto base=model.explicitSegmentCaches ? *cache.base : uint32_t(reg(segment)) << 4;

    preparedCoprocessorOperand=CoprocessorOperand{base, readSource(0x12).require(0xFFFF),
                                                  *current.coprocessorUpperLimit, *current.coprocessorOperandRead};
}

std::optional<ExecutionUnit::CoprocessorOperand> ExecutionUnit::takeCoprocessorOperand() {
    const auto operand=preparedCoprocessorOperand;

    preparedCoprocessorOperand.reset();

    return operand;
}

void ExecutionUnit::admitCoprocessorOverrun() {
    if (active && !isHalted) { unsupported("287 overrun needs an instruction boundary"); }

    validateFaultEntry(model.coprocessorOverrunEntry);

    resetInstructionState();
    pc=*model.coprocessorOverrunEntry;
    executionWidthOverride=16;
    beginCoprocessorFault(pc);
}

void ExecutionUnit::admitCodeLimitFault() {
    if (active && !isHalted) { unsupported("code limit fault needs an instruction boundary"); }

    validateFaultEntry(model.faultEntry);

    instruction = {};
    instruction.physical.controls.lock = false;
    instruction.synthesized.offset = streaming ? reg(13) : 0;
    instruction.physical.byteCount = IuField<4>::value(0);

    resetInstructionState();
    pc = *model.faultEntry;
    executionWidthOverride = 16;

    if (readSource(0x17).require(1) & 1) {
        current.faultStatusInputs = 0x10;
        deliveryStage = DeliveryStage::ContributoryEntering;
        divideErrorOrigin = false;
    }

    beginFaultDelivery(streaming ? reg(13) : 0);
}

void ExecutionUnit::redirectCode(uint16_t offset) {
    if (streaming) {
        frontEnd.clear();
        busInterface.flushPrefetch(offset);
    }
}

void ExecutionUnit::redirectFetch(std::optional<ProtectionFault>& fault) {
    if (!current.codeOffset) { unsupported("fetch redirect before known code address"); }

    uint32_t base = uint32_t(reg(9)) << 4;

    if (model.explicitSegmentCaches) {
        const auto& cache = current.segmentCaches[1];

        if (!cache.baseKnown() || !cache.limit) { unsupported("code redirect requires known CS base/limit"); }

        if (*current.codeOffset > *cache.limit) {
            fault = ProtectionFault{"code target exceeds CS limit",ProtectionFaultKind::CodeTargetLimit};
            return;
        }

        base = *cache.base;
    }

    current.fetchAddress = (base + *current.codeOffset) & 0xFFFFFF;

    redirectCode(*current.codeOffset);
}

void ExecutionUnit::requestHalt() {
    if (!current.addressOffset || current.addressSegment != 0x34) { unsupported("HALT requires known absolute address"); }

    const bool isShutdownReq = (*current.addressOffset & 2) == 0;

    if (sequencerFlags.haltRequested || memory.pending() || forwardPhase != ForwardPhase::None ||
        current.asynchronousEventPending != false || eventDelivery ||
        (!isShutdownReq && faultDelivery) || pendingFault) {
        unsupported("HALT request with pending bus/event work unresolved");
    }

    memory.haltRequests.push_back(*current.addressOffset);
    sequencerFlags.haltRequested = true;
    sequencerFlags.shutdownRequested = isShutdownReq;
}

void ExecutionUnit::abortFaultTransfer() {
    if (!(readSource(0x17).require(1) & 1) || current.asynchronousEventPending != false) {
        unsupported("protected fault-abort context unknown");
    }

    memory.abortResponses();

    forwardPhase = ForwardPhase::None;
    returnAddress.reset();
    current.explicitLock = false;
    current.finalTransfer = false;
    faultDelivery = true;
    executionWidthOverride = 16;
    sequencerFlags.misc2 = false;
}

void ExecutionUnit::acknowledgeBusInterrupt() {
    if (!eventDelivery || (acknowledgePhase != AckPhase::Prepared && acknowledgePhase != AckPhase::First) ||
        memory.pending() || forwardPhase != ForwardPhase::None) { unsupported("INTA without prepared interrupt ownership"); }

    memory.acknowledgeInterrupt();
    memory.requests.push_back({0, 16, false, current.explicitLock, current.finalTransfer, false, false, true});
    acknowledgePhase = acknowledgePhase == AckPhase::Prepared ? AckPhase::First : AckPhase::Second;
}

void ExecutionUnit::dispatchProtectionFault(ProtectionFault fault, uint16_t restartIp) {
    if (readSource(0x17).require(1) & 1) {
        switch (fault.kind) {
            case ProtectionFaultKind::CodeTargetLimit:
            case ProtectionFaultKind::GeneralZero: current.faultStatusInputs = 0x80; break;
            case ProtectionFaultKind::IoPrivilege: current.faultStatusInputs = 0x10; break;
            case ProtectionFaultKind::GeneralSelector: current.faultStatusInputs = 0x100; break;
            case ProtectionFaultKind::StackZero: current.faultStatusInputs = 0x280; break;
            case ProtectionFaultKind::StackSelector: current.faultStatusInputs = 0x1C0; break;
            case ProtectionFaultKind::InterruptTableLimit: current.faultStatusInputs = 0x200; break;
        }
    }

    beginFaultDelivery(restartIp);
}

void ExecutionUnit::beginFaultDelivery(uint16_t restartIp) {
    (void)restartIp;
    memory.abortResponses();
    current.faultAcknowledged = false;
    forwardPhase = ForwardPhase::None;
    returnAddress.reset();
    repeatExitEvent.reset();
    repeatRestartEligible.reset();
    sequencerFlags.repeatRestart = false;
    eventDelivery = false;
    acknowledgePhase.reset();
    faultDelivery = true;
    ipWritten = false;
}

bool ExecutionUnit::isContributoryFaultEntry(unsigned addr) {
    return addr == 0x5C6 || addr == 0x5CB || addr == 0x5CC || addr == 0x5D1 ||
        addr == 0x5D7 || addr == 0x5D8 || addr == 0x5DB || addr == 0x5ED ||
        addr == 0x5F1 || addr == 0x5F2 || addr == 0x5F6;
}

void ExecutionUnit::beginEscalatedFault(uint16_t restartIp, DeliveryStage nextStage) {
    (void)restartIp;
    // Let an issued transfer finish before the double-fault or shutdown handler
    // starts. Replaying the word that requested the transfer could issue it twice.
    drainingFaultTransfers = !memory.transfersComplete();
    if (!drainingFaultTransfers) {
        memory.abortResponses();
    }

    if (stackTransition) {
        current.segmentCaches[1] = stackTransition->code;
        current.segmentCaches[2] = stackTransition->stack;
        current.privilegeLevel = stackTransition->privilege;
        stackTransition.reset();
    }

    current.inwardPrivilege.reset();
    current.faultAcknowledged = false;
    current.explicitLock = false;
    current.finalTransfer = false;
    forwardPhase = ForwardPhase::None;
    returnAddress.reset();
    protectionRedirect.reset();
    pendingBranch.reset();
    pendingCompletion = false;
    pendingFault.reset();
    repeatExitEvent.reset();
    repeatRestartEligible.reset();
    sequencerFlags.repeatRestart = false;
    sequencerFlags.gateEntryActive = false;
    sequencerFlags.tssAccess = false;
    sequencerFlags.taskSwitchActive = false;
    sequencerFlags.misc2 = false;
    sequencerFlags.privilegeFaultQualified = false;
    sequencerFlags.protectionQueryFailed = false;
    taskCause.reset();
    eventDelivery = false;
    acknowledgePhase.reset();
    faultDelivery = true;
    executionWidthOverride = 16;

    if (nextStage != DeliveryStage::ShutdownEntering) {
        ipWritten = false;
    }

    deliveryStage = nextStage;
}

} // namespace marty::mc286
