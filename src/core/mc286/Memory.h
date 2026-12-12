// SPDX-License-Identifier: MIT
// Copyright (C) 2026-2027 Daniel Balsom
#pragma once
#include "RingQueue.h"

#include <cstdint>
#include <deque>
#include <memory>
#include <optional>
#include <unordered_map>
#include <vector>

namespace marty::mc286 {

struct Access {
    uint32_t address;
    uint8_t data;
    bool write;
    bool io = false;
    bool operator==(const Access& b) const {
        return address == b.address && data == b.data && write == b.write && io == b.io;
    }
};

struct BusRequest {
    uint32_t address;
    unsigned width;
    bool write;
    std::optional<bool> explicitLock, finalTransfer;
    bool prefixLock = false; // Read request qualified by a LOCK prefix.
    bool io = false;
    bool interruptAcknowledge = false;
    bool operator==(const BusRequest& b) const {
        return address==b.address && width==b.width && write==b.write &&
            explicitLock==b.explicitLock && finalTransfer==b.finalTransfer && prefixLock==b.prefixLock && io==b.io &&
            interruptAcknowledge==b.interruptAcknowledge;
    }
};

// Queued bus/memory interface between the EU and the external bus scheduler.
// Standalone tests read from local storage with a configurable read latency.
// In clocked mode the bus scheduler starts and completes each physical transfer.
// The EU checks readiness before committing a microinstruction that uses the bus.
class Memory {
public:
    // Pending bus transfer owned by the clocked scheduler until completed.
    struct Transfer {
        uint64_t serial;
        uint32_t address;
        unsigned width;
        bool write, io, interruptAcknowledge;
        uint16_t value;
        bool accepted = false, started = false;
    };
    void useClockedBus(bool barrierAtStart = false, unsigned pendingSlot = 0);
    const RingQueue<Transfer, 2>& busTransfers() const { return transfers; }
    // Mark a queued transfer as internally accepted (visible to BC02 barriers).
    void acceptBusTransfer(uint64_t serial);
    void startBusTransfer(uint64_t serial);
    // Complete a host bus transfer and publish its data lanes directly.
    void supplyBusTransfer(uint64_t serial, uint16_t value, uint16_t knownMask = 0xFFFF);
    std::unordered_map<uint32_t, uint8_t> bytes;
    // Read-only backing regions for standalone tests; sparse writes in `bytes`
    // take precedence over these regions.
    struct Region {
        uint32_t base;
        std::shared_ptr<const std::vector<uint8_t>> data;
    };
    std::vector<Region> initialRegions;
    std::optional<uint8_t> byteAt(uint32_t address) const;
    // Optional full 16-bit bus words for byte reads in standalone tests.
    std::unordered_map<uint32_t, uint16_t> byteReadBusWords;
    // Static port values for standalone I/O tests.
    std::unordered_map<uint32_t, uint8_t> ioBytes;
    // Per-port byte streams for standalone I/O tests; exhausting a stream stops execution.
    std::unordered_map<uint32_t, std::deque<uint8_t>> ioReadSequences;
    std::optional<uint8_t> defaultIoRead;
    // Queued INTA response words for standalone interrupt tests.
    std::deque<uint16_t> interruptResponses;
    std::vector<uint16_t> acknowledgements;
    std::vector<Access> accesses;
    // Bus requests recorded before odd-address word splitting.
    std::vector<BusRequest> requests;
    // HALT/SHUTDOWN status cycle addresses (0002h = HALT, 0000h = SHUTDOWN).
    std::vector<uint32_t> haltRequests;
    void tick();
    void read(uint32_t address, unsigned width, unsigned latency, bool io = false);
    void acknowledgeInterrupt();
    // An instruction that consumes a read must have queued one. A queued read
    // becomes ready when the bus delivers its data.
    bool responseReady() const;
    uint16_t peek() const;
    uint16_t responseKnownMask() const;
    void pop();
    void write(uint32_t address, unsigned width, uint16_t value, unsigned latency = 0, bool io = false);
    bool barrierReady() const;
    void abortResponses(); // Discard pending read responses on fault without erasing completed bus accesses.
    bool transfersComplete() const;
    bool tryDiscardReadyResponses();
    size_t pendingReads() const { return reads.size(); }
    bool usesClockedBus() const { return clockedBus; }
    bool requestSlotAvailable(bool write) const;
    bool pending() const { return !reads.empty(); }
private:
    struct Read {
        uint16_t value;
        unsigned remaining;
        uint16_t knownMask = 0xFFFF;
        std::optional<uint64_t> busSerial = std::nullopt;
    };
    Read sampleRead(uint32_t address, unsigned width, bool io);
    bool clockedBus = false;
    bool barrierAtAcceptance = false; // When enabled, an accepted transfer no longer blocks the bus barrier.
    unsigned pendingRequestSlot = 0; // Allow one queued request behind an active transfer. Mode 0 disables this slot, 2 forbids two writes, and 3 requires an active read.
    uint64_t nextTransfer = 0;
    RingQueue<Transfer, 2> transfers;
    RingQueue<Read, 4> reads;
    // Countdown until the current standalone transfer finishes (unset when idle).
    std::optional<unsigned> transferRemaining;
};

} // namespace marty::mc286
