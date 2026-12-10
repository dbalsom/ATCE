// SPDX-License-Identifier: MIT
// Copyright (C) 2026-2027 Daniel Balsom
#include "Memory.h"
#include "Errors.h"
#include "Control.h"
#include <algorithm>

namespace marty::mc286 {

void Memory::useClockedBus(bool startBarrier, unsigned pendingSlot) {
    if (pendingSlot>3) { unsupported("invalid pending request slot mode"); }

    if (pending() || !transfers.empty() || !requests.empty() || transferRemaining) {
        unsupported("clocked bus must be selected before transfers");
    }

    clockedBus = true;
    barrierAtAcceptance = startBarrier;
    pendingRequestSlot = pendingSlot;
}

bool Memory::requestSlotAvailable(bool write) const {
    if (transfers.empty()) { return true; }

    if (!pendingRequestSlot || transfers.size()!=1 || !transfers.front().started) { return false; }

    if (pendingRequestSlot==2 && write && transfers.front().write) { return false; }

    if (pendingRequestSlot==3 && transfers.front().write) { return false; }

    return true;
}

void Memory::acceptBusTransfer(uint64_t serial) {
    const auto transfer=std::find_if(transfers.begin(),transfers.end(),[serial](const Transfer& t) { return t.serial==serial; });

    if (!clockedBus || transfer==transfers.end() || transfer->accepted) {
        unsupported("stale or duplicate data acceptance");
    }

    transfer->accepted=true;
}

void Memory::startBusTransfer(uint64_t serial) {
    if (!clockedBus || transfers.empty() || transfers.front().serial!=serial || transfers.front().started) {
        unsupported("stale or duplicate data start");
    }

    transfers.front().accepted=true;
    transfers.front().started=true;
}

void Memory::acknowledgeInterrupt() {
    if (clockedBus) {
        if (!requestSlotAvailable(false)) { throw Stall("data request slot occupied"); }

        const auto serial = ++nextTransfer;
        transfers.push_back({serial, 0, 16, false, false, true, 0});
        reads.push_back({0, 0, 0, serial});
        transferRemaining = 0;
        return;
    }

    if (interruptResponses.empty()) {
        unsupported("missing explicit interrupt acknowledge response");
    }

    const auto value = interruptResponses.front();
    interruptResponses.pop_front();
    reads.push_back({value, 0, 0xFFFF});
    transferRemaining = 0;
    acknowledgements.push_back(value);
}

void Memory::supplyBusTransfer(uint64_t serial, uint16_t value, uint16_t knownMask) {
    if (!clockedBus || transfers.empty() || transfers.front().serial != serial || !transfers.front().started) {
        unsupported("unowned host bus completion");
    }

    if (!transfers.front().write) {
        const auto response = std::find_if(reads.begin(), reads.end(), [serial](const Read& r) {
            return r.busSerial == serial;
        });

        if (response == reads.end()) { unsupported("host completion without a response slot"); }

        *response = Read{value, 0, knownMask, std::nullopt};
    }

    transfers.pop_front();
}

void Memory::tick() {
    for (auto& r : reads) {
        if (r.remaining) {
            --r.remaining;
        }
    }

    if (transferRemaining && *transferRemaining) {
        --*transferRemaining;
    }
}

void Memory::checkAbortResponses() const {
    if (!transfers.empty()) { throw Stall("fault awaiting clocked bus completion"); }

    if (transferRemaining && *transferRemaining) {
        throw Stall("fault awaiting outstanding transfer completion");
    }
}

void Memory::abortResponses() {
    checkAbortResponses();
    reads.clear();
}

void Memory::discardReadyResponses() {
    for (const auto& read : reads) {
        if (read.remaining || read.busSerial) {
            throw Stall("OPR_R awaiting functional bus response");
        }
    }

    reads.clear();
}

void Memory::read(uint32_t address, unsigned width, unsigned latency, bool io) {
    if (width != 8 && width != 16) {
        unsupported("unsupported memory read width");
    }

    if (clockedBus) {
        if (!requestSlotAvailable(false)) { throw Stall("data request slot occupied"); }

        const auto serial = ++nextTransfer;
        transfers.push_back({serial, address, width, false, io, false, 0});
        reads.push_back({0, latency, 0, serial});
    } else {
        auto result = sampleRead(address, width, io);
        result.remaining = latency;
        reads.push_back(result);
    }

    transferRemaining = std::max(transferRemaining.value_or(0), latency);
}

std::optional<uint8_t> Memory::byteAt(uint32_t address) const {
    address &= 0xFFFFFF;
    const auto written = bytes.find(address);

    if (written != bytes.end()) {
        return written->second;
    }

    for (const auto& region : initialRegions) {
        if (region.data && address >= region.base && address - region.base < region.data->size()) {
            return (*region.data)[address - region.base];
        }
    }

    return std::nullopt;
}

Memory::Read Memory::sampleRead(uint32_t address, unsigned width, bool io) {
    uint16_t value = 0;

    // Check every byte before consuming an I/O response or recording the read.
    for (unsigned n = 0; n < width / 8; ++n) {
        const auto sequence = ioReadSequences.find((address + n) & 0xFFFFFF);

        if (io && sequence != ioReadSequences.end()) {
            if (sequence->second.empty()) {
                unsupported("exhausted explicit I/O response stream");
            }

            value |= uint16_t(sequence->second.front()) << (8 * n);
            continue;
        }

        std::optional<uint8_t> sample;

        if (io) {
            const auto it = ioBytes.find((address + n) & 0xFFFFFF);
            sample = it == ioBytes.end() ? defaultIoRead : std::optional<uint8_t>(it->second);
        } else {
            sample = byteAt(address + n);
        }

        if (!sample) {
            unsupported(std::string("read of unknown ") + (io ? "I/O" : "RAM") + " at " + hex(address + n, 6));
        }

        value |= uint16_t(*sample) << (8 * n);
    }

    uint16_t knownMask = uint16_t(width == 8 ? 0xFF : 0xFFFF);

    if (width == 8 && !io) {
        const auto sample = byteReadBusWords.find(address & 0xFFFFFF);

        if (sample != byteReadBusWords.end()) {
            const uint16_t routed = (address & 1) ? uint16_t((sample->second << 8) | (sample->second >> 8)) : sample->second;

            if ((routed & 0xFF) != value) {
                unsupported("explicit byte bus word disagrees with selected memory input");
            }

            value = routed;
            knownMask = 0xFFFF;
        }
    }

    if (io) {
        for (unsigned n = 0; n < width / 8; ++n) {
            auto sequence = ioReadSequences.find((address + n) & 0xFFFFFF);

            if (sequence != ioReadSequences.end()) {
                sequence->second.pop_front();
            }
        }
    }

    for (unsigned n = 0; n < width / 8; ++n) {
        accesses.push_back({(address + n) & 0xFFFFFF, uint8_t(value >> (8 * n)), false, io});
    }

    return {value, 0, knownMask};
}

uint16_t Memory::peek() const {
    if (reads.empty()) {
        unsupported("OPR_R without a pending read");
    }

    if (reads.front().remaining || reads.front().busSerial) {
        throw Stall("OPR_R awaiting functional bus response");
    }

    return reads.front().value;
}

uint16_t Memory::responseKnownMask() const {
    (void)peek();
    return reads.front().knownMask;
}

void Memory::pop() {
    (void)peek();
    reads.pop_front();
}

void Memory::barrier() const {
    if (!transfers.empty() && !(barrierAtAcceptance && transfers.back().accepted)) {
        throw Stall("bus barrier awaiting clocked handshake");
    }

    if (!transferRemaining) {
        // The clocked bus owns the complete transfer queue. It starts idle,
        // including when the first instruction faults before any data request.
        if (clockedBus && transfers.empty()) { return; }

        unsupported("bus barrier before known transfer completion state");
    }

    if (*transferRemaining) {
        throw Stall("bus barrier awaiting functional transfer completion");
    }
}

void Memory::write(uint32_t address, unsigned width, uint16_t value, unsigned latency, bool io) {
    if (width != 8 && width != 16) {
        unsupported("unsupported memory write width");
    }

    if (clockedBus) {
        if (!requestSlotAvailable(true)) { throw Stall("data request slot occupied"); }

        transfers.push_back({++nextTransfer, address, width, true, io, false, value});
        transferRemaining = std::max(transferRemaining.value_or(0), latency);
        return;
    }

    for (unsigned n = 0; n < width / 8; ++n) {
        uint32_t a = (address + n) & 0xFFFFFF;
        uint8_t b = uint8_t(value >> (8 * n));

        if (!io) {
            bytes[a] = b;
        }

        accesses.push_back({a, b, true, io});
    }

    transferRemaining = std::max(transferRemaining.value_or(0), latency);
}


} // namespace marty::mc286
