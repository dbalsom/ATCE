// SPDX-License-Identifier: MIT
// Copyright (C) 2026-2027 Daniel Balsom
#pragma once

#include <array>
#include <cstdint>
#include <optional>

namespace marty::mc286 {

struct MultiplyContext {
    unsigned width;
    bool signedMode;
    bool operator==(const MultiplyContext& b) const { return width==b.width && signedMode==b.signedMode; }
    bool operator!=(const MultiplyContext& b) const { return !(*this==b); }
};
enum class DividePhase { Iterating, Restored, SignCorrected, Finished, FaultRequested };

struct DivideContext {
    unsigned width;
    bool signedMode, dividendNegative, divisorNegative, partialNegative;
    DividePhase phase = DividePhase::Iterating;
    std::optional<bool> finishCarry, quotientIncrement;
    // Unsigned restoring-division state: extra shifted remainder bit, first
    // trial overflow, and the trial subtraction flags.
    std::optional<bool> shiftCarry = std::nullopt, overflow = std::nullopt;
    std::optional<uint16_t> trialFlags = std::nullopt;
    bool operator==(const DivideContext& b) const {
        return width==b.width&&signedMode==b.signedMode&&dividendNegative==b.dividendNegative&&
            divisorNegative==b.divisorNegative&&partialNegative==b.partialNegative&&phase==b.phase&&
            finishCarry==b.finishCarry&&quotientIncrement==b.quotientIncrement&&
            shiftCarry==b.shiftCarry&&overflow==b.overflow&&trialFlags==b.trialFlags;
    }
    bool operator!=(const DivideContext& b) const { return !(*this==b); }
};

struct SegmentCache {
    std::optional<uint32_t> base;
    std::optional<uint16_t> limit;
    std::optional<uint8_t> access;
    uint32_t baseKnownMask = 0xFFFFFF;
    bool baseKnown(uint32_t mask = 0xFFFFFF) const { return base && (baseKnownMask & mask) == mask; }
    bool operator==(const SegmentCache& b) const {
        return base==b.base && limit==b.limit && access==b.access && baseKnownMask==b.baseKnownMask;
    }
    bool operator!=(const SegmentCache& b) const { return !(*this==b); }
};

struct State {
    // Bus lock state: BC0E activates explicit lock, and BC0F marks the next
    // transfer as the final transfer of the locked sequence.
    std::optional<bool> explicitLock, finalTransfer;
    std::optional<bool> stackRecoveryEligible; // Set by AJ36 while SP can be rolled back on a fault.
    std::optional<bool> repeatControlActive; // Set by AJ34 during REP/string iteration.
    std::optional<bool> asynchronousEventPending; // Aggregate pending-event flag when detailed pin inputs are omitted.
    // Detailed external pin and interrupt latch state. When unset, the EU falls
    // back to asynchronousEventPending above.
    struct InterruptInputs {
        bool intr, nmi, retainedIntr, pendingNmi;
    };
    std::optional<InterruptInputs> interrupts;
    std::optional<bool> nmiBlocked; // Set on NMI entry; cleared by CTRL07 (IRET).
    // Handshake input tested by AJ46; false during normal non-ICE execution.
    std::optional<bool> faultHold;
    // Internal fault acknowledgement written by MD39/CTRL04/RS37.
    std::optional<bool> faultAcknowledged;
    std::optional<uint16_t> faultStatusInputs; // Status bits fed to protection test RS2B (TST_FAULT_CLASS).
    // Logical 80287 pin states (true means the active-low BUSY#/ERROR# pin is asserted).
    std::optional<bool> coprocessorBusy, coprocessorError;
    std::optional<bool> maskableEventOpportunity; // Tracks retained INTR cancellation across AJ2C/AJ2D.
    std::optional<MultiplyContext> multiplyContext; // Active multiply mode retained until AJ17 finishes.
    std::optional<DivideContext> divideContext; // Active divide state populated by divide microcode.
    std::array<SegmentCache,4> segmentCaches{}; // Hidden descriptor caches for ES, CS, SS, DS.
    SegmentCache interruptTable{}; // IDTR descriptor cache.
    SegmentCache globalTable{}; // GDTR descriptor cache.
    SegmentCache localTable{}, taskState{}; // LDTR and TR hidden descriptor caches.
    std::optional<uint16_t> interruptTableOffset; // IDT entry offset written via MD36.
    std::optional<unsigned> selectedCache; // Descriptor cache bank selected by CTRL08.
    std::optional<unsigned> protectionOperation; // Active protection test selector.
    // 80287 memory operand direction and upper bound prepared before command issue.
    std::optional<bool> coprocessorOperandRead;
    std::optional<uint16_t> coprocessorUpperLimit;
    std::optional<uint8_t> returnPrivilege; // Target privilege level for RETF/IRET or gate JMP.
    std::optional<uint8_t> inwardPrivilege; // Target code DPL latched by AJ69/RS25 during ring transitions.
    std::optional<uint8_t> selectorRpl; // Source selector RPL latched by AJ6E/RS2E for task loads and ARPL.
    std::optional<uint16_t> codeTransferMetadata; // RS=2B PREFETCH_LIMIT: 16-bit sequential prefetch limit, separate from CS.LIMIT.
    std::optional<uint16_t> codeOffset;
    std::optional<uint32_t> fetchAddress; // Last physical fetch target set by a redirect.
    // Internal and architectural register file; unset entries are treated as unknown.
    std::array<std::optional<uint16_t>, 64> regs{};
    // In protected mode, LOADALL will set the current privilege level (CPL)
    // from the DPL in the SS cache. Privilege-changing microcode will update
    // CPL independently of later selector reads.
    std::optional<uint8_t> privilegeLevel;
    std::optional<uint16_t> sigma, comparisonFlags, addressOffset;
    std::optional<uint16_t> addressStride; // Step size set by CTRL0A or stack CTRL06 and reused by CTRL02.
    std::optional<unsigned> addressSegment; // 8..11 = ES..DS caches; 0x34 = I/O or absolute; 0x36 = IDT cache.
    // Per-bit validity masks for sigma and regs (1 = known bit, 0 = unknown).
    // A byte read leaves the upper lanes unknown regardless of the host value.
    uint16_t sigmaKnownMask = 0xFFFF;
    std::array<uint16_t, 64> regKnownMasks = [] {
        std::array<uint16_t, 64> masks{};
        masks.fill(0xFFFF);
        return masks;
    }();
};

} // namespace marty::mc286
