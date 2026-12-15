// SPDX-License-Identifier: MIT
// Copyright (C) 2026-2027 Daniel Balsom
#pragma once
#include "InstructionQueueEntry.h"
#include "IuDecoder.h"
#include <array>
#include <cstdint>
#include <optional>
#include <stdexcept>
#include <vector>

namespace marty::mc286 {

class PrefetchQueue;

enum class IuProgress { NeedBytes, Full, Disabled, Advanced, Published };
struct IuCycle {
    uint64_t index;
    IuState before, after;
    IuAction action;
    IuProgress progress;
    bool consumed;
    bool barrierPublished = false;
};
struct IuTiming {
    uint64_t cycles = 0, transitions = 0, bytes = 0, internalCycles = 0;
    uint64_t emptyStalls = 0, fullStalls = 0, disabledCycles = 0;
};
class InstructionUnit {
public:
    static constexpr unsigned capacity = 3;
    void clear(); // Flush queued entries while keeping timing counters.
    void reset(); // Reset queued entries and timing counters.
    unsigned size() const { return count; } // Completed entries available to EU.
    unsigned occupied() const { return count + unsigned(partial.has_value()); }
    bool assembling() const { return partial.has_value(); }
    const IuDecoder* decoder() const { return partial ? &*partial : nullptr; }
    IuState state() const { return partial ? partial->state() : IuState::Opcode; }
    const IuTiming& timing() const { return elapsed; }
    // Diagnostic snapshot from the last clock when tracing is enabled.
    const std::optional<IuCycle>& lastCycle() const { return last; }
    IuProgress clock(PrefetchQueue& queue, std::optional<bool> protectedMode,
        const IuPlas& plas = iuPlas(), bool enabled = true, bool trace = true);
    const InstructionQueueEntry& front() const;
    InstructionQueueEntry& front();
    const InstructionQueueEntry& back() const;
    void pop();
private:
    std::array<std::optional<InstructionQueueEntry>, capacity> entries;
    unsigned head = 0, count = 0;
    std::optional<IuDecoder> partial;
    uint16_t partialOffset = 0;
    IuTiming elapsed;
    std::optional<IuCycle> last;
    IuProgress recordCycle(bool trace, IuState before, IuProgress progress, bool consumed, bool barrierPublished = false);
};

// Decode a single instruction through the bounded prefetch and IU queues.
InstructionQueueEntry queueInstruction(const std::vector<uint8_t>& code,
    std::optional<bool> protectedMode, const IuPlas& plas = iuPlas());
FormattedInstruction formatInstruction(const std::vector<uint8_t>& code,
    std::optional<bool> protectedMode, const IuPlas& plas = iuPlas());

} // namespace marty::mc286
