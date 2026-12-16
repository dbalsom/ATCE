// SPDX-License-Identifier: MIT
// Copyright (C) 2026-2027 Daniel Balsom
#pragma once
#include "ExecutionUnit.h"
#include <algorithm>
#include <array>
#include <optional>
#include <type_traits>
#include <utility>

namespace marty::mc286 {

// Calibrated Harris 80C286 Ts/Tc/Ti bus, IU, and EU pipeline timing parameters.
struct ClockedSchedule {
    unsigned issueDelay = 0;
    unsigned haltDelay = 4;
    bool replyBeforeIu = false;
    bool retainActiveSlot = false;
    bool holdAfterO5 = true;
    unsigned dataDelay = 3;           // extra clocks before a data request can use the bus after a code fetch
    unsigned dataGap = 0;             // idle clocks after a physical data transfer
    bool dataReplyBeforeEu = false;
    bool prefetchBeforeData = false;
    bool sharedPreparation = true;
    bool prepareData = false;
    unsigned preparationClocks = 2;
    bool preemptPreparation = false;
    bool barrierAtStart = true;
    bool preparedRedirect = true;
    bool haltStopsPreparation = true;
    unsigned eaDependency = 2;        // Delay effective-address use for 1 = base + index, 2 = base + index with displacement, 0 = neither.
    unsigned retainedHandoff = 3;     // Allow the next data transfer (bit 0) or HALT cycle (bit 1) to reuse data bus ownership.
    bool handshakeOwnership = false;
    bool completedOwnership = false;
    unsigned pendingDataPriority = 2; // 0 none; 1 immediate; 2 prevent CODE overlap with eligible data
    unsigned issueAfterData = 1;
    unsigned accessCheckDelay = 3;    // internal service clocks after BC05
    bool checkReleasesHandoff = false;
    unsigned haltAdmission = 2;       // 0 launch; 1 idle/completed; 2 data reply since CODE
    unsigned redirectDelay = 3;       // extra clocks before a code fetch can start at the BC13 redirect target
    bool retainedRedirect = true;
    bool drainPreparedCode = true;
    unsigned acceptanceDelay = 2;
    unsigned pendingSlot = 1;
    unsigned repeatWaitForData = 3;
    unsigned protectionDelay = 0;
    unsigned npxSyncDelay = 1;
    bool npxServiceBefore = true;
    bool pinEdgeDelay = true;
    unsigned pinSyncClocks = 2;       // 2-clock synchronizer for external INTR/NMI pins
    unsigned writeToReadGap = 0;      // idle clocks after MEMW Tc before MEMR Ts
    bool selectWaitsLaunch = true;
    bool descAddrWaitsWrite = true;
};

namespace detail {
template<class Host, class = void>
struct HasHaltCallbacks : std::false_type {};

template<class Host>
struct HasHaltCallbacks<
    Host,
    std::void_t<
        decltype(std::declval<Host&>().startHalt(uint32_t{})),
        decltype(std::declval<Host&>().completeHalt())>> : std::true_type {};
// ATCE always uses the calibrated timings. Keep a separate runtime policy
// for timing experiments without loading each tuning knob on every PCLK.
struct CalibratedTiming {
    inline static constexpr ClockedSchedule sched_{};
};
struct RuntimeTiming {
    ClockedSchedule sched_;
    RuntimeTiming(ClockedSchedule timing = {}) : sched_(timing) {}
};
} // namespace detail

// Host bus interface expected by GeneratedCpu:
//   startAccess(address, bytes, fetch, io, write, acknowledge)
//   ready(), read(address, bytes, fetch, io, timestamp)
//   write(address, value, bytes, io, timestamp), acknowledge()
//   driveWriteData(value), setLock(bool), setPassiveOrHalt(bool)
//   interruptPending(), tick()
// Optional callbacks for explicit HALT/SHUTDOWN bus cycles:
//   startHalt(address), completeHalt()
// Addresses are 24-bit; the motherboard owns A20 gating and device mapping.
// Each clock() / clockFast() call advances one calibrated 80286 PCLK.
template<class Timing> class ClockedCpu : private Timing {
    using Timing::sched_;
public:
    enum class RunResult { Ok, Halt, BreakpointHit };
    enum class BusPhase { Idle, Address, Wait, Complete };
    struct Cycle {
        uint64_t timestamp = 0;
        BusPhase phase = BusPhase::Idle;
        uint32_t address = 0;
        unsigned bytes = 0;
        bool fetch = false, io = false, write = false, acknowledge = false, lock = false;
        uint16_t data = 0;
        bool halt = false;
    };

    explicit ClockedCpu(bool collectCoverage = false, Timing timing = {})
        : Timing(timing), unit_(memory_, executionModel(collectCoverage)) {
        reset();
    }
    ClockedCpu(const ClockedCpu&) = delete;
    ClockedCpu& operator=(const ClockedCpu&) = delete;
    ClockedCpu(ClockedCpu&&) = delete;
    ClockedCpu& operator=(ClockedCpu&&) = delete;

    static State resetState() {
        State s;

        // Zero general registers for deterministic startup state.
        for (unsigned n = 0; n < 12; ++n) { s.regs[n] = 0; }

        s.regs[9] = 0xF000; s.regs[13] = 0xFFF0;
        s.regs[14] = 2; s.regs[23] = 0xFFF0; s.privilegeLevel = 0;

        for (auto& cache : s.segmentCaches) { cache = {0, 0xFFFF, 0x82}; }

        s.segmentCaches[1] = {0xFF0000, 0xFFFF, 0x82};
        s.codeTransferMetadata = 0xFFFF;
        s.interruptTable = {0, 0xFFFF, 0}; s.globalTable = {0, 0xFFFF, 0};
        s.asynchronousEventPending = false; s.nmiBlocked = false;
        s.stackRecoveryEligible = false; // No in-flight stack update at the reset instruction boundary.
        s.faultHold = false; s.coprocessorBusy = false; s.coprocessorError = false;
        return s;
    }

    void reset() { reset(resetState()); }

    // Only called by `host_bus` test.
    // Real CPU execution resets via RESET microcode (mc000)
    void warmReset() {
        State s = unit_.state();
        s.regs[8] = 0; s.regKnownMasks[8] = 0xFFFF;
        s.regs[9] = 0xF000; s.regKnownMasks[9] = 0xFFFF;
        s.regs[10] = 0; s.regKnownMasks[10] = 0xFFFF;
        s.regs[11] = 0; s.regKnownMasks[11] = 0xFFFF;
        s.regs[12] = 0; s.regKnownMasks[12] = 0xFFFF;
        s.regs[13] = 0xFFF0; s.regKnownMasks[13] = 0xFFFF;
        s.regs[14] = 2; s.regKnownMasks[14] = 0xFFFF;
        s.regs[15] = 0; s.regKnownMasks[15] = 0xFFFF;
        s.regs[23] = 0xFFF0; s.regKnownMasks[23] = 0xFFFF;
        s.privilegeLevel = 0;

        for (auto& cache : s.segmentCaches) { cache = {0, 0xFFFF, 0x82}; }

        s.segmentCaches[1] = {0xFF0000, 0xFFFF, 0x82};
        s.codeTransferMetadata = 0xFFFF;
        s.interruptTable = {0, 0xFFFF, 0};
        s.asynchronousEventPending = false;
        s.nmiBlocked = false;
        s.stackRecoveryEligible = false;
        s.faultHold = false;
        s.repeatControlActive = false;
        s.explicitLock = false;
        s.finalTransfer = false;
        s.interrupts.reset();
        s.multiplyContext.reset();
        s.divideContext.reset();
        reset(std::move(s));
    }

    void reset(State initial) {
        memory_ = Memory{};
        memory_.useClockedBus(sched_.barrierAtStart, sched_.pendingSlot);
        unit_.startStream(std::move(initial));
        fetch_.reset();
        dataPhysicalTransfer_.reset();
        servicePhysicalTransfer_.reset();
        haltPhysicalTransfer_ = false;
        preparation_.reset();
        preparedRedirectGen_.reset();
        reqPhaseCount_ = 0;
        transferOffset_ = 0;
        lastSplitSerial_ = 0;
        lastSplitAccum_ = 0;
        dataReadyAt_ = 0;
        busReadyAt_ = 0;
        readReadyAt_ = 0;
        eaReadyAt_ = 0;
        internalReadyAt_ = 0;
        wordServiceReadyAt_.reset();
        redirectReadyAt_ = 0;
        haltAt_.reset();
        haltAddress_ = 0;
        haltedOnBus_ = false;
        owner_.reset();
        dataGrant_ = false;
        dataCompleted_ = false;
        dataResponseSeen_ = false;
        dataConsumed_ = false;
        firstLaunchSerial_.reset();
        finalLaunchSerial_.reset();
        firstLaunchAt_ = 0;
        finalLaunchAt_ = 0;
        entryBubbles_ = 0;
        operand_.reset();
        service_.reset();
        dataRequest_ = false;
        overrun_ = false;
        snapshot_ = {};
        cycles_ = 0;
        instructions_ = 0;
        microsteps_ = 0;
        nmi_ = false;
        intrPipe_ = 0;
        nmiPipe_ = 0;
        pins_initialized_ = unit_.state().interrupts.has_value();
        lock_ = false;
        breakpoint_hit_ = false;
        decoderHeld_ = false;
        activeBarrier_ = false;
        eventIssueWait_ = false;
        redirectedOwnerPending_ = false;

        if (sched_.sharedPreparation) {
            uint32_t addr;
            if (codeLanes(unit_.biu().fetchOffsetLinear(), addr)) {
                preparation_ = Preparation{
                    true, 0, unit_.biu().fetchGeneration(),
                    unit_.biu().fetchOffset(), 0, addr
                };
            }
        }
    }

    const State& state() const { return unit_.state(); }
    const ExecutionUnit& executionUnit() const { return unit_; }
    const ClockedSchedule& schedule() const { return sched_; }
    uint16_t microaddress() const { return unit_.microaddress(); }
    uint64_t cycle() const { return cycles_; }
    uint64_t instructionCount() const { return instructions_; }
    uint64_t microstepCount() const { return microsteps_; }
    bool halted() const { return unit_.halted(); }
    bool shutdown() const { return unit_.shutdown(); }
    bool haltedOnBus() const { return haltedOnBus_; }
    bool instructionBoundary() const {
        return !unit_.executing() && !unit_.halted() &&
            memory_.busTransfers().empty() && !dataPhysicalTransfer_ && !servicePhysicalTransfer_ && !haltPhysicalTransfer_;
    }
    uint16_t instructionPointer() const { return state().regs[13].value_or(0); }
    uint16_t instructionSegment() const { return state().regs[9].value_or(0); }
    void setNmiLine(bool value) { nmi_ = value; }
    void setCoprocessorInputs(bool busy, bool error) { unit_.setCoprocessorInputs(busy, error); }
    void setCoprocessorDataRequest(bool active) { dataRequest_ = active; }
    bool coprocessorDataAcknowledge() const { return service_ && !service_->second; }
    void setBreakpoint(uint16_t cs, uint16_t ip) { breakpoint_ = std::make_pair(cs, ip); breakpoint_hit_ = false; }
    void clearBreakpoint() { breakpoint_.reset(); breakpoint_hit_ = false; }
    bool breakpointHit() const { return breakpoint_hit_; }
    void clearBreakpointHit() { breakpoint_hit_ = false; }

    template<class Host> RunResult runFor(Host& host, uint64_t ticks) {
        breakpoint_hit_ = false;

        for (uint64_t n = 0; n < ticks; ++n) {
            clockFast(host);

            if (breakpoint_hit_) { return RunResult::BreakpointHit; }
        }

        return halted() ? RunResult::Halt : RunResult::Ok;
    }
    template<class Host> Cycle clock(Host& host) {
        clockImpl<true>(host);
        return snapshot_;
    }
    template<class Host> void clockFast(Host& host) {
        clockImpl<false>(host);
    }

private:
    static Model executionModel(bool collectCoverage) {
        Model m;
        m.trace = false;
        m.explicitSegmentCaches = true;
        m.collectCoverage = collectCoverage;
        return m;
    }

    enum class Owner { Code, Data };

    struct Fetch {
        std::optional<PrefetchRequest> token;
        uint32_t address = 0;
        unsigned count = 0;
        uint16_t value = 0;
    };

    struct DataPhysicalTransfer {
        uint64_t serial = 0;
        uint32_t address = 0;
        unsigned bytes = 0, completed = 0, lanes = 0;
        uint16_t value = 0, accum = 0;
        bool io = false, write = false, acknowledge = false, releaseLock = false;
    };

    struct OperandService {
        uint32_t address = 0;
        unsigned bytes = 0;
        bool readMemory = false, second = false;
        uint16_t value = 0;
        unsigned offset = 0;
        uint16_t accum = 0;
    };

    struct ServicePhysicalTransfer {
        uint32_t address = 0;
        unsigned bytes = 0, completed = 0, lanes = 0;
        uint16_t value = 0, accum = 0;
        bool io = false, write = false;
    };

    struct Preparation {
        bool code = true;
        uint64_t readyAt = 0, identity = 0;
        unsigned offset = 0;
        uint64_t startedAt = 0;
        std::optional<uint32_t> address;
    };

    struct ReqPhase {
        uint64_t serial = 0, eligibleAt = 0, acceptedAt = 0;
        bool replySeen = false;
        bool lock = false;
        bool releaseLock = false;
    };

    template<bool Capture, class Host> void clockImpl(Host& host) {
        if constexpr (Capture) {
            snapshot_ = {};
            snapshot_.timestamp = cycles_;
            snapshot_.lock = lock_;
        }

        host.setLock(lock_);

        const bool curIntr = host.interruptPending();
        const bool curNmi = nmi_;

        if (!sched_.pinEdgeDelay) {
            if (pins_initialized_ || curIntr || curNmi) {
                unit_.setInterruptInputs(curIntr, curNmi);
                pins_initialized_ = true;
            }
        } else {
            // 2-clock synchronizer before first instruction / while halted;
            // 4-clock pipeline latency to RNI while executing.
            const bool preFirst = (instructions_ == 0 && !unit_.executing()) || unit_.halted();
            const unsigned shift = preFirst ? 1u : 3u;
            const bool visIntr = ((intrPipe_ >> shift) & 1u) != 0;
            const bool visNmi = ((nmiPipe_ >> shift) & 1u) != 0;

            if (pins_initialized_ || visIntr || visNmi) {
                unit_.setInterruptInputs(visIntr, visNmi);
                pins_initialized_ = true;
            }
        }

        if (!unit_.halted() && haltedOnBus_) {
            haltedOnBus_ = false;
            haltAt_.reset();
        }

        // Transfer slots remain live through reply publication. A new Ts can
        // only start in the branch where no previous transfer is in flight.
        const auto& reply = fetch_;
        const auto& dataReply = dataPhysicalTransfer_;
        const auto& serviceReply = servicePhysicalTransfer_;
        const bool wasHaltPhysicalTransfer = haltPhysicalTransfer_;
        const bool busIdle = !reply && !dataReply && !serviceReply && !wasHaltPhysicalTransfer;
        const bool finalData = dataReply && (dataReply->completed + dataReply->lanes == dataReply->bytes);

        bool completedFetch = false;
        bool completedData = false;
        bool completedService = false;

        if (sched_.sharedPreparation && !haltedOnBus_ &&
            (!preparation_ || sched_.prepareData || !sched_.drainPreparedCode || unit_.halted())) {
            prepareBus();
        }

        // 1. Bus cycle phase (Tc/Tw completion or Ts arbitration)
        if (wasHaltPhysicalTransfer) {
            if constexpr (Capture) {
                snapshot_ = {cycles_, BusPhase::Wait, haltAddress_, 0, false, false, false, false, lock_, 0, true};
            }

            if constexpr (detail::HasHaltCallbacks<Host>::value) {
                if (host.ready()) {
                    host.completeHalt();
                    haltPhysicalTransfer_ = false;

                    if constexpr (Capture) { snapshot_.phase = BusPhase::Complete; }
                }
            } else {
                haltPhysicalTransfer_ = false;

                if constexpr (Capture) { snapshot_.phase = BusPhase::Complete; }
            }
        } else if (reply) {
            if constexpr (Capture) {
                snapshot_ = {cycles_, BusPhase::Wait, reply->address, reply->count, true, false, false, false, lock_, 0, false};
            }

            if (host.ready()) {
                const uint16_t val = host.read(reply->address, reply->count, true, false, cycles_);
                fetch_->value = val;
                completedFetch = true;

                if constexpr (Capture) {
                    snapshot_.phase = BusPhase::Complete;
                    snapshot_.data = val;
                }

                if (sched_.replyBeforeIu && reply->token) {
                    (void)unit_.supplyCode(*reply->token, val);
                }
            }
        } else if (dataReply) {
            const uint32_t mask = dataReply->io ? 0xFFFFu : 0xFFFFFFu;
            const uint32_t addr = (dataReply->address + dataReply->completed) & mask;

            if constexpr (Capture) {
                snapshot_ = {
                    cycles_, BusPhase::Wait, addr, dataReply->lanes, false,
                    dataReply->io, dataReply->write, dataReply->acknowledge, lock_,
                    dataReply->write ? uint16_t(dataReply->value >> (8 * dataReply->completed)) : dataReply->accum,
                    false
                };
            }

            if (host.ready()) {
                if (dataReply->write) {
                    host.write(addr, uint16_t(dataReply->value >> (8 * dataReply->completed)), dataReply->lanes, dataReply->io, cycles_);
                } else {
                    const uint16_t val = dataReply->acknowledge
                        ? host.acknowledge()
                        : host.read(addr, dataReply->lanes, false, dataReply->io, cycles_);
                    dataPhysicalTransfer_->accum |= uint16_t((val & (dataReply->lanes == 1 ? 0xFFu : 0xFFFFu)) << (8 * dataReply->completed));
                }

                completedData = true;

                if constexpr (Capture) {
                    snapshot_.phase = BusPhase::Complete;
                    snapshot_.data = dataReply->write ? dataReply->value : dataPhysicalTransfer_->accum;
                }

                if (sched_.dataReplyBeforeEu) {
                    dataResponseSeen_ = true;

                    for (unsigned i = 0; i < reqPhaseCount_; ++i) {
                        if (reqPhases_[i].serial == dataReply->serial) {
                            reqPhases_[i].replySeen = true;
                        }
                    }
                }

                if (finalData && sched_.dataReplyBeforeEu) {
                    memory_.supplyBusTransfer(dataReply->serial, dataPhysicalTransfer_->accum, dataReply->bytes == 1 ? 0xFFu : 0xFFFFu);
                    dataCompleted_ = true;
                }
            }
        } else if (serviceReply) {
            const uint32_t mask = serviceReply->io ? 0xFFFFu : 0xFFFFFFu;
            const uint32_t addr = (serviceReply->address + serviceReply->completed) & mask;

            if constexpr (Capture) {
                snapshot_ = {
                    cycles_, BusPhase::Wait, addr, serviceReply->lanes, false,
                    serviceReply->io, serviceReply->write, false, lock_,
                    serviceReply->write ? uint16_t(serviceReply->value >> (8 * serviceReply->completed)) : serviceReply->accum,
                    false
                };
            }

            if (host.ready()) {
                if (serviceReply->write) {
                    host.write(addr, uint16_t(serviceReply->value >> (8 * serviceReply->completed)), serviceReply->lanes, serviceReply->io, cycles_);
                } else {
                    const uint16_t val = host.read(addr, serviceReply->lanes, false, serviceReply->io, cycles_);
                    servicePhysicalTransfer_->accum |= uint16_t((val & (serviceReply->lanes == 1 ? 0xFFu : 0xFFFFu)) << (8 * serviceReply->completed));
                }

                completedService = true;

                if constexpr (Capture) {
                    snapshot_.phase = BusPhase::Complete;
                    snapshot_.data = serviceReply->write ? serviceReply->value : servicePhysicalTransfer_->accum;
                }
            }
        } else if (service_ && cycles_ >= busReadyAt_) {
            startServicePhysicalTransfer<Capture>(host);
        } else if ((!sched_.sharedPreparation || !sched_.prepareData) && !memory_.busTransfers().empty() &&
                   cycles_ >= dataReadyAt_ && cycles_ >= busReadyAt_ &&
                   (memory_.busTransfers().front().write || cycles_ >= readReadyAt_)) {
            if (!sched_.sharedPreparation) {
                if (!sched_.prefetchBeforeData || sched_.pendingDataPriority || transferOffset_ || !startCode<Capture>(host)) {
                    startData<Capture>(host, transferOffset_);
                }
            } else if (sched_.prefetchBeforeData && !sched_.pendingDataPriority && !transferOffset_ &&
                       preparation_ && cycles_ >= preparation_->readyAt) {
                if (startCode<Capture>(host, &*preparation_)) {
                    preparation_.reset();
                }
            } else {
                startData<Capture>(host, transferOffset_);
            }
        } else if (dataRequest_ && operand_ && !lock_ && cycles_ >= busReadyAt_) {
            if (prepareService()) {
                startServicePhysicalTransfer<Capture>(host);
            }
        } else if (haltAt_ && cycles_ >= *haltAt_ && memory_.busTransfers().empty() && !haltedOnBus_ && !service_) {
            haltedOnBus_ = true;

            if constexpr (detail::HasHaltCallbacks<Host>::value) {
                host.startHalt(haltAddress_);
                haltPhysicalTransfer_ = true;
            }

            if constexpr (Capture) {
                snapshot_ = {cycles_, BusPhase::Address, haltAddress_, 0, false, false, false, false, lock_, 0, true};
            }
        } else if (cycles_ >= busReadyAt_ && !haltedOnBus_ && !breakpoint_hit_) {
            if (!sched_.sharedPreparation) {
                (void)startCode<Capture>(host);
            } else if (preparation_ && cycles_ >= preparation_->readyAt) {
                if (preparation_->code) {
                    if (codeMayStart()) {
                        if (startCode<Capture>(host, &*preparation_)) {
                            preparation_.reset();
                        }
                    }
                } else if (!memory_.busTransfers().empty() && memory_.busTransfers().front().serial == preparation_->identity) {
                    startData<Capture>(host, preparation_->offset);
                    preparation_.reset();
                }
            }
        }

        // With late replies, the BIU can only change during arbitration
        // when a new transfer starts and services the prepared request.
        if (sched_.sharedPreparation && !haltedOnBus_ &&
            (sched_.prepareData || sched_.replyBeforeIu || sched_.dataReplyBeforeEu ||
             (busIdle && !preparation_ && (fetch_ || dataPhysicalTransfer_ || servicePhysicalTransfer_)))) {
            prepareBus();
        }

        // 2. Internal bus transfer acceptance
        if (sched_.acceptanceDelay && !memory_.busTransfers().empty()) {
            for (const auto& transfer : memory_.busTransfers()) {
                if (!transfer.accepted) {
                    for (unsigned i = 0; i < reqPhaseCount_; ++i) {
                        if (reqPhases_[i].serial == transfer.serial && cycles_ >= reqPhases_[i].acceptedAt) {
                            memory_.acceptBusTransfer(transfer.serial);
                            break;
                        }
                    }
                }
            }
        }

        // 3. EU issue / interrupt admission / execution
        if (overrun_ && !unit_.executing() && memory_.busTransfers().empty() && !dataPhysicalTransfer_ && !servicePhysicalTransfer_) {
            unit_.admitCoprocessorOverrun();
            overrun_ = false;
            haltedOnBus_ = false;
            haltAt_.reset();
        }

        if (!unit_.executing() && !unit_.halted()) {
            const bool bpMatch = breakpoint_.has_value() &&
                *breakpoint_ == std::make_pair(instructionSegment(), instructionPointer());

            if ((instructions_ == 0 || unit_.iu().size() == 0) && !bpMatch && issueMayStart() && unit_.admitPendingInterrupt()) {
                // Entered NMI/INTR at an idle instruction boundary.
            } else if (unit_.iu().size()) {
                if (bpMatch) {
                    if (memory_.busTransfers().empty() && !dataPhysicalTransfer_ && !servicePhysicalTransfer_) {
                        breakpoint_hit_ = true;
                    }
                } else {
                    activeBarrier_ = unit_.iu().front().synthesized.decoderBarrier;

                    if (issueMayStart() && unit_.issueNext()) {
                        entryBubbles_ = sched_.issueDelay;
                        const auto& q = unit_.activeInstruction().synthesized;
                        const bool pair = q.address == InstructionQueueEntry::AddressRoute::Modrm && q.modrmAddress &&
                            (*q.modrmAddress >> 6) != 3 && (*q.modrmAddress & 7) < 4;
                        const bool extra = sched_.eaDependency && pair && (sched_.eaDependency == 1 || q.hasDisp);
                        eaReadyAt_ = cycles_ + unsigned(extra);
                    }
                }
            } else if (!fetch_ && !dataPhysicalTransfer_ && !servicePhysicalTransfer_ &&
                       unit_.biu().prefetchQueue().empty() && !unit_.biu().pendingPrefetch()) {
                const auto& cache = state().segmentCaches[1];
                const auto limit = state().codeTransferMetadata ? state().codeTransferMetadata : cache.limit;

                if (cache.baseKnown() && limit && unit_.biu().fetchOffsetLinear() > *limit && memory_.transfersComplete()) {
                    unit_.admitCodeLimitFault();
                }
            }
        }

        if (unit_.executing() || unit_.halted()) {
            const bool wasHalted = unit_.halted();

            if (!wasHalted && entryBubbles_) {
                --entryBubbles_;
            } else {
                const uint16_t curPc = unit_.microaddress();
                const uint16_t tflags = wordTimingFlags(curPc);
                const auto priorGen = unit_.biu().fetchGeneration();
                const bool wasEvent = unit_.deliveringInterrupt();
                bool complete = false;
                bool committed = false;

                if (!wasHalted) {
                    if (cycles_ >= internalReadyAt_ && sched_.npxServiceBefore && sched_.npxSyncDelay &&
                        (tflags & TimingFlag::NpxSync) && !wordServiceReadyAt_) {
                        wordServiceReadyAt_ = cycles_ + sched_.npxSyncDelay;
                    }

                    if (eventIssueWait_ && !issueMayStart()) {
                        // Wait for the preceding data transfer to launch before starting interrupt-entry microcode.
                    } else if (cycles_ < internalReadyAt_) {
                        // Resume execution when the internal service delay expires.
                    } else if (wordServiceReadyAt_ && cycles_ < *wordServiceReadyAt_) {
                        // Wait for this microinstruction's coprocessor synchronization delay to expire.
                    } else if (cycles_ < eaReadyAt_ && (tflags & TimingFlag::EaInput)) {
                        // Wait until the effective address is ready for this microinstruction.
                    } else if (sched_.repeatWaitForData && (tflags & TimingFlag::RepeatBranch) && !repeatMayCommit()) {
                        // Repeat branch waits for in-flight write response.
                    } else if (sched_.selectWaitsLaunch && (tflags & TimingFlag::SelectAfterRead) &&
                               !memory_.busTransfers().empty() &&
                               firstLaunchSerial_ != memory_.busTransfers().front().serial) {
                        // Wait for the bus to start the preceding read before loading the selector.
                    } else if (sched_.descAddrWaitsWrite && (tflags & TimingFlag::DescAddrSetup) && hasPendingWrite()) {
                        // Descriptor address setup waits for pending writes to drain.
                    } else {
                        eventIssueWait_ = false;
                        const auto result = unit_.advanceExecution();
                        complete = result == MicrostepResult::Completed;
                        committed = result != MicrostepResult::Waiting;
                        if (committed) {
                            ++microsteps_;
                        }
                    }
                } else {
                    const auto result = unit_.advanceExecution();
                    complete = result == MicrostepResult::Completed;
                    if (!unit_.halted()) {
                        if (result != MicrostepResult::Waiting) {
                            ++microsteps_;
                        }
                        haltedOnBus_ = false;
                        haltAt_.reset();
                    }
                }

                if (committed) {
                    wordServiceReadyAt_.reset();

                    if (tflags & TimingFlag::WaitCheck) {
                        internalReadyAt_ = cycles_ + 1 + sched_.protectionDelay;
                    }

                    if (!sched_.npxServiceBefore && (tflags & TimingFlag::NpxSync)) {
                        internalReadyAt_ = cycles_ + 1 + sched_.npxSyncDelay;
                    }

                    if (tflags & TimingFlag::Barrier) {
                        dataGrant_ = true;
                    }

                    if (tflags & TimingFlag::ConsumeRead) {
                        dataConsumed_ = true;
                    }

                    if ((tflags & TimingFlag::FaultAbort) && !dataConsumed_) {
                        owner_ = Owner::Code;
                        dataGrant_ = false;
                        dataCompleted_ = false;
                        dataResponseSeen_ = false;
                    }

                    if (tflags & TimingFlag::WriteCheck) {
                        internalReadyAt_ = cycles_ + 1 + sched_.accessCheckDelay;

                        if (sched_.checkReleasesHandoff) {
                            owner_.reset();
                            dataGrant_ = false;
                            dataCompleted_ = false;
                            dataResponseSeen_ = false;
                        }
                    }
                }

                if (unit_.biu().fetchGeneration() != priorGen) {
                    decoderHeld_ = false;
                    activeBarrier_ = false;
                    preparedRedirectGen_.reset();
                    redirectReadyAt_ = cycles_;

                    if (preparation_ && preparation_->code && preparation_->startedAt == cycles_ && sched_.drainPreparedCode) {
                        preparation_.reset();
                    }

                    if (tflags & TimingFlag::FetchRedirect) {
                        const bool retained = sched_.retainedRedirect && owner_ == Owner::Data && dataResponseSeen_;
                        redirectReadyAt_ = cycles_ + 1 + (retained ? 0u : sched_.redirectDelay);

                        if (sched_.preparedRedirect) {
                            preparedRedirectGen_ = unit_.biu().fetchGeneration();
                            redirectedOwnerPending_ = true;
                        }
                    }
                }

                if (!wasEvent && unit_.deliveringInterrupt() && !memory_.busTransfers().empty()) {
                    eventIssueWait_ = true;
                }

                if (committed && curPc != 0x5B9 && unit_.microaddress() == 0x5B9) {
                    internalReadyAt_ = std::max(internalReadyAt_, cycles_ + 4);
                }

                if (complete || (!wasHalted && unit_.halted())) {
                    ++instructions_;

                    if (activeBarrier_) {
                        decoderHeld_ = false;
                        activeBarrier_ = false;
                    }
                }

                if (!memory_.haltRequests.empty()) {
                    const bool retained = (sched_.retainedHandoff & 2u) && retainedData(true);
                    haltAt_ = cycles_ + (retained ? 1u : sched_.haltDelay);
                    haltAddress_ = memory_.haltRequests.back();
                    memory_.haltRequests.clear();

                    if (sched_.haltStopsPreparation && preparation_ && preparation_->code && preparation_->startedAt == cycles_) {
                        preparation_.reset();
                    }
                }
            }
        }

        // 4. IU decode (concurrent with EU execution)
        if (!unit_.halted() && !breakpoint_hit_) {
            const bool full = sched_.retainActiveSlot && unit_.executing() &&
                !unit_.iu().assembling() && unit_.iu().size() + 1 >= InstructionUnit::capacity;

            if (!full && !decoderHeld_) {
                const IuProgress prog = unit_.clockIu(iuPlas(), true);

                if (sched_.holdAfterO5 && prog == IuProgress::Published) {
                    if (unit_.iu().back().synthesized.decoderBarrier) {
                        decoderHeld_ = true;
                    }
                }
            }
        }

        // 5. Post-EU bus reply publication (only when host.ready() completed the physical transfer)
        if (completedFetch) {
            if (!sched_.replyBeforeIu && reply->token) {
                (void)unit_.supplyCode(*reply->token, fetch_->value);
            }

            fetch_.reset();
        }

        if (completedData) {
            const uint16_t accum = dataPhysicalTransfer_->accum;

            if (finalData && !sched_.dataReplyBeforeEu) {
                memory_.supplyBusTransfer(dataReply->serial, accum, dataReply->bytes == 1 ? 0xFFu : 0xFFFFu);
            }

            if (finalData) {
                dataCompleted_ = true;

                if (dataReply->io && dataReply->write && dataReply->address == 0xF8) {
                    if (auto prepared = unit_.takeCoprocessorOperand()) {
                        operand_ = prepared;
                    }
                }

                if (dataReply->releaseLock) {
                    lock_ = false;
                    host.setLock(false);
                }
            }

            if (!sched_.dataReplyBeforeEu) {
                dataResponseSeen_ = true;

                for (unsigned i = 0; i < reqPhaseCount_; ++i) {
                    if (reqPhases_[i].serial == dataReply->serial) {
                        reqPhases_[i].replySeen = true;
                    }
                }
            }

            if (!finalData) {
                lastSplitSerial_ = dataReply->serial;
                lastSplitAccum_ = accum;
            }

            transferOffset_ = finalData ? 0u : (dataReply->completed + dataReply->lanes);

            if (finalData && dataReply->write && sched_.writeToReadGap) {
                readReadyAt_ = cycles_ + 1 + sched_.writeToReadGap;
            }

            dataPhysicalTransfer_.reset();
            busReadyAt_ = cycles_ + 1 + sched_.dataGap;
        }

        if (completedService) {
            const unsigned nextOff = servicePhysicalTransfer_->completed + servicePhysicalTransfer_->lanes;

            if (nextOff < servicePhysicalTransfer_->bytes) {
                service_->offset = nextOff;
                service_->accum = servicePhysicalTransfer_->accum;
            } else {
                finishServiceHalf(servicePhysicalTransfer_->accum);
            }

            servicePhysicalTransfer_.reset();
            busReadyAt_ = cycles_ + 1 + sched_.dataGap;
        }

        if (lock_ && !unit_.executing() && memory_.busTransfers().empty() && !dataPhysicalTransfer_) {
            lock_ = false;
            host.setLock(false);
        }

        // 6. Register newly queued EU bus requests in fixed-size inline phase buffer
        if (reqPhaseCount_ || !memory_.busTransfers().empty() || !memory_.requests.empty()) {
            updateRequests();
        }

        intrPipe_ = uint8_t((intrPipe_ << 1) | (curIntr ? 1u : 0u));
        nmiPipe_ = uint8_t((nmiPipe_ << 1) | (curNmi ? 1u : 0u));
        host.setPassiveOrHalt(!fetch_ && !dataPhysicalTransfer_ && !servicePhysicalTransfer_ && !haltPhysicalTransfer_);
        host.tick();
        ++cycles_;
    }

    void updateRequests() {
        const auto& transfers = memory_.busTransfers();
        while (reqPhaseCount_ > 0 && (transfers.empty() || reqPhases_[0].serial < transfers.front().serial)) {
            for (unsigned i = 1; i < reqPhaseCount_; ++i) {
                reqPhases_[i - 1] = reqPhases_[i];
            }

            --reqPhaseCount_;
        }
        size_t reqMetaIdx = 0;

        for (const auto& req : transfers) {
            bool found = false;

            for (unsigned i = 0; i < reqPhaseCount_; ++i) {
                if (reqPhases_[i].serial == req.serial) {
                    found = true;
                    break;
                }
            }

            if (!found) {
                bool reqLock = false;
                bool reqReleaseLock = false;

                if (reqMetaIdx < memory_.requests.size()) {
                    const auto& control = memory_.requests[reqMetaIdx++];
                    reqLock = control.explicitLock.value_or(false) || control.prefixLock;
                    reqReleaseLock = control.finalTransfer.value_or(false);
                }

                const bool retained = (sched_.retainedHandoff & 1u) && retainedData(false);

                if (reqPhaseCount_ < reqPhases_.size()) {
                    reqPhases_[reqPhaseCount_++] = ReqPhase{
                        req.serial,
                        cycles_ + 1 + (retained ? 0u : sched_.dataDelay),
                        cycles_ + sched_.acceptanceDelay,
                        false,
                        reqLock,
                        reqReleaseLock
                    };
                }
            }
        }

        memory_.requests.clear();

        if (reqPhaseCount_ > 0) {
            dataReadyAt_ = reqPhases_[0].eligibleAt;
        }
    }

    // Revalidate the live CS cache at launch. A prepared fetch can outlive
    // a change to the hidden segment state or the sequential fetch limit.
    unsigned codeLanes(uint32_t offset, uint32_t& address) const {
        const auto& cache = state().segmentCaches[1];
        const auto& limit = state().codeTransferMetadata ? state().codeTransferMetadata : cache.limit;
        if (!cache.baseKnown() || !limit || offset > *limit) { return 0; }
        address = (*cache.base + offset) & 0xFFFFFFu;
        return (address & 1u) || offset == *limit ? 1u : 2u;
    }

    unsigned codeAvailable() const {
        const auto& biu = unit_.biu();
        const unsigned free = biu.prefetchQueue().freeSpace();
        const unsigned res = biu.pendingPrefetch() ? biu.pendingPrefetch()->count : 0u;
        return free > res ? (free - res) : 0u;
    }

    bool codeMayStart() const {
        if (memory_.busTransfers().empty() || !sched_.pendingDataPriority) { return true; }

        const uint64_t effReady = memory_.busTransfers().front().write
            ? dataReadyAt_ : std::max(dataReadyAt_, readReadyAt_);
        return sched_.pendingDataPriority == 2 && cycles_ + 2 <= effReady;
    }

    bool retainedData(bool halt) const {
        if (halt && sched_.haltAdmission == 1) {
            return owner_ == Owner::Data && dataCompleted_ && memory_.busTransfers().empty();
        }

        if (halt && sched_.haltAdmission == 2) {
            return owner_ == Owner::Data && dataResponseSeen_;
        }

        if (sched_.completedOwnership) {
            return owner_ == Owner::Data && dataCompleted_;
        }

        return sched_.handshakeOwnership ? dataGrant_ : (owner_ == Owner::Data);
    }

    bool issueMayStart() const {
        if (!sched_.issueAfterData || memory_.busTransfers().empty()) { return true; }

        const auto serial = memory_.busTransfers().front().serial;

        if (sched_.issueAfterData == 1) { return firstLaunchSerial_ == serial && cycles_ > firstLaunchAt_; }

        if (sched_.issueAfterData == 2) { return finalLaunchSerial_ == serial && cycles_ > finalLaunchAt_; }

        return false;
    }

    bool hasPendingWrite() const {
        for (const auto& t : memory_.busTransfers()) {
            if (t.write) { return true; }
        }

        return false;
    }

    bool repeatMayCommit() const {
        for (const auto& transfer : memory_.busTransfers()) {
            if (sched_.repeatWaitForData == 1) { return false; }

            if (transfer.write && sched_.repeatWaitForData >= 2) {
                if (sched_.repeatWaitForData == 2) { return false; }

                for (unsigned i = 0; i < reqPhaseCount_; ++i) {
                    if (reqPhases_[i].serial == transfer.serial) {
                        if (!reqPhases_[i].replySeen) { return false; }

                        break;
                    }
                }
            }
        }

        return true;
    }

    bool prepareService() {
        const uint32_t address = (operand_->base + operand_->offset) & 0xFFFFFFu;

        // The limit is checked before each physical memory transfer. An aligned
        // word needs two bytes; an odd word can complete its first byte.
        if (operand_->offset > operand_->limit || (operand_->offset == operand_->limit && !(address & 1u))) {
            operand_.reset();
            overrun_ = true;
            return false;
        }

        const unsigned bytes = std::min(2u, unsigned(operand_->limit - operand_->offset + 1));
        service_ = OperandService{address, bytes, operand_->readMemory, false, 0, 0, 0};
        operand_->offset += bytes;
        return true;
    }

    void finishServiceHalf(uint16_t value) {
        if (!service_->second && !(service_->readMemory && service_->bytes == 1)) {
            service_->second = true;
            service_->value = value;
            service_->offset = 0;
            service_->accum = 0;
            return;
        }

        if (service_->bytes == 1) {
            operand_.reset();
            overrun_ = true;
        }

        service_.reset();
    }

    template<bool Capture, class Host> void startServicePhysicalTransfer(Host& host) {
        const bool io = (service_->readMemory == service_->second);
        const uint32_t baseAddr = io ? 0xFAu : service_->address;
        const unsigned totalBytes = io ? 2u : service_->bytes;
        const bool write = service_->second;
        const uint32_t mask = io ? 0xFFFFu : 0xFFFFFFu;
        const uint32_t addr = (baseAddr + service_->offset) & mask;
        const unsigned lanes = std::min(totalBytes - service_->offset, (addr & 1u) ? 1u : 2u);
        const uint16_t writeVal = write ? service_->value : uint16_t(0);

        servicePhysicalTransfer_ = ServicePhysicalTransfer{
            baseAddr, totalBytes, service_->offset, lanes,
            writeVal, service_->accum, io, write
        };
        owner_ = Owner::Data;
        dataCompleted_ = false;
        host.startAccess(addr, lanes, false, io, write, false);

        if (write) {
            host.driveWriteData(uint16_t(writeVal >> (8 * service_->offset)));
        }

        if constexpr (Capture) {
            snapshot_ = {cycles_, BusPhase::Address, addr, lanes, false, io, write, false, lock_, writeVal, false};
        }
    }

    template<bool Capture, class Host> bool startCode(Host& host, const Preparation* prepared = nullptr) {
        if (!codeMayStart() || unit_.halted()) { return false; }

        const uint64_t curGen = unit_.biu().fetchGeneration();
        const bool stale = prepared && prepared->identity != curGen;

        if (!stale && cycles_ < redirectReadyAt_) { return false; }

        if (stale && (!sched_.drainPreparedCode || !prepared->address)) { return false; }

        uint32_t address = 0;
        unsigned width = 0;

        if (stale) {
            address = *prepared->address;
            width = (address & 1u) ? 1u : 2u;
        } else {
            width = codeLanes(unit_.biu().fetchOffsetLinear(), address);
            if (!width || codeAvailable() < width) { return false; }
        }

        const auto request = stale ? std::optional<PrefetchRequest>{} : unit_.requestCode(width);

        if (stale || request) {
            const bool isRedirectTarget = (!stale && preparedRedirectGen_ == curGen);

            if (!stale) { preparedRedirectGen_.reset(); }

            fetch_ = Fetch{request, address, width, 0};

            if (!owner_ || (redirectedOwnerPending_ && !isRedirectTarget)) {
                owner_ = Owner::Code;
                dataGrant_ = false;
                dataCompleted_ = false;
                dataResponseSeen_ = false;
                dataConsumed_ = false;
                redirectedOwnerPending_ = false;
            }

            host.startAccess(address, width, true, false, false, false);

            if constexpr (Capture) {
                snapshot_ = {cycles_, BusPhase::Address, address, width, true, false, false, false, lock_, 0, false};
            }

            return true;
        }

        return false;
    }

    template<bool Capture, class Host> void startData(Host& host, unsigned offset) {
        const auto& req = memory_.busTransfers().front();
        bool reqLock = false;
        bool reqReleaseLock = false;

        for (unsigned i = 0; i < reqPhaseCount_; ++i) {
            if (reqPhases_[i].serial == req.serial) {
                reqLock = reqPhases_[i].lock;
                reqReleaseLock = reqPhases_[i].releaseLock;
                break;
            }
        }

        if (!offset) {
            lock_ = lock_ || reqLock;
            host.setLock(lock_);
            memory_.startBusTransfer(req.serial);
        }

        const uint32_t mask = req.io ? 0xFFFFu : 0xFFFFFFu;
        const uint32_t addr = (req.address + offset) & mask;
        const unsigned bytes = req.width / 8;
        const unsigned lanes = req.interruptAcknowledge ? 2u : std::min(bytes - offset, (addr & 1u) ? 1u : 2u);

        if (!offset) {
            firstLaunchSerial_ = req.serial;
            firstLaunchAt_ = cycles_;
        }

        if (offset + lanes == bytes) {
            finalLaunchSerial_ = req.serial;
            finalLaunchAt_ = cycles_;
        }

        const uint16_t prevAccum = (offset > 0 && lastSplitSerial_ == req.serial) ? lastSplitAccum_ : 0u;
        DataPhysicalTransfer b{};
        b.serial = req.serial;
        b.address = req.address;
        b.bytes = bytes;
        b.completed = offset;
        b.lanes = lanes;
        b.value = req.value;
        b.accum = prevAccum;
        b.io = req.io;
        b.write = req.write;
        b.acknowledge = req.interruptAcknowledge;
        b.releaseLock = reqReleaseLock || !unit_.executing();
        dataPhysicalTransfer_ = b;

        if (preparation_ && preparation_->code && preparedRedirectGen_ != preparation_->identity &&
            !redirectedOwnerPending_ && (req.write || decoderHeld_)) {
            preparation_.reset();
        }

        owner_ = Owner::Data;

        if (req.write) { dataConsumed_ = true; }

        dataCompleted_ = false;
        host.startAccess(addr, lanes, false, req.io, req.write, req.interruptAcknowledge);

        if (req.write) {
            host.driveWriteData(uint16_t(req.value >> (8 * offset)));
        }

        if constexpr (Capture) {
            snapshot_ = {cycles_, BusPhase::Address, addr, lanes, false, req.io, req.write, req.interruptAcknowledge, lock_, req.value, false};
        }
    }

    void prepareBus() {
        const auto& biu = unit_.biu();
        const uint64_t curGen = biu.fetchGeneration();

        if (preparation_ && preparation_->code &&
            (unit_.halted() || (preparation_->identity != curGen && !sched_.drainPreparedCode))) {
            preparation_.reset();
        }

        const auto& transfers = memory_.busTransfers();
        const unsigned offset = dataPhysicalTransfer_ ? (dataPhysicalTransfer_->completed + dataPhysicalTransfer_->lanes) : transferOffset_;
        const bool dataEligible = sched_.prepareData && !transfers.empty() && cycles_ >= dataReadyAt_ &&
            offset < transfers.front().width / 8;

        if (preparation_ && preparation_->code && dataEligible &&
            ((sched_.preemptPreparation && !sched_.prefetchBeforeData) || sched_.pendingDataPriority)) {
            preparation_.reset();
        }

        if (preparation_) { return; }

        const bool explicitAddr = preparedRedirectGen_ == curGen;
        const bool dataPriority = dataEligible && (offset || sched_.pendingDataPriority || !sched_.prefetchBeforeData);
        const bool blocked = !explicitAddr && !redirectedOwnerPending_ &&
            ((decoderHeld_ && owner_ == Owner::Data) || (dataPhysicalTransfer_ && dataPhysicalTransfer_->write));

        if (!dataPriority && !blocked && !unit_.halted() && !(sched_.haltStopsPreparation && haltAt_)) {
            const unsigned available = codeAvailable();
            if (available) {
                const auto& pending = biu.pendingPrefetch();
                const uint32_t next = pending ? uint32_t(pending->offset) + pending->count : biu.fetchOffsetLinear();
                uint32_t address;
                const unsigned width = codeLanes(next, address);
                if (width && available >= width) {
                    preparation_ = Preparation{true,
                        std::max(redirectReadyAt_, cycles_ + (explicitAddr ? 0u : sched_.preparationClocks)),
                        curGen, next, cycles_, address};
                    return;
                }
            }
        }

        if (dataEligible) {
            preparation_ = Preparation{false, cycles_ + sched_.preparationClocks, transfers.front().serial,
                                       offset, cycles_, std::nullopt};
        }
    }

    Memory memory_;
    ExecutionUnit unit_;
    std::optional<Fetch> fetch_;
    std::optional<DataPhysicalTransfer> dataPhysicalTransfer_;
    std::optional<ServicePhysicalTransfer> servicePhysicalTransfer_;
    bool haltPhysicalTransfer_ = false;
    std::optional<Preparation> preparation_;
    std::optional<uint64_t> preparedRedirectGen_;
    std::array<ReqPhase, 4> reqPhases_{};
    unsigned reqPhaseCount_ = 0;
    unsigned transferOffset_ = 0;
    uint64_t lastSplitSerial_ = 0;
    uint16_t lastSplitAccum_ = 0;
    uint64_t dataReadyAt_ = 0, busReadyAt_ = 0, readReadyAt_ = 0;
    uint64_t eaReadyAt_ = 0, internalReadyAt_ = 0;
    std::optional<uint64_t> wordServiceReadyAt_;
    uint64_t redirectReadyAt_ = 0;
    std::optional<uint64_t> haltAt_;
    uint32_t haltAddress_ = 0;
    bool haltedOnBus_ = false;
    std::optional<Owner> owner_;
    bool dataGrant_ = false, dataCompleted_ = false, dataResponseSeen_ = false, dataConsumed_ = false;
    std::optional<uint64_t> firstLaunchSerial_, finalLaunchSerial_;
    uint64_t firstLaunchAt_ = 0, finalLaunchAt_ = 0;
    unsigned entryBubbles_ = 0;
    std::optional<ExecutionUnit::CoprocessorOperand> operand_;
    std::optional<OperandService> service_;
    bool dataRequest_ = false, overrun_ = false;
    Cycle snapshot_;
    uint64_t cycles_ = 0, instructions_ = 0, microsteps_ = 0;
    bool nmi_ = false, pins_initialized_ = false, lock_ = false, breakpoint_hit_ = false;
    uint8_t intrPipe_ = 0, nmiPipe_ = 0;
    bool decoderHeld_ = false, activeBarrier_ = false;
    bool eventIssueWait_ = false, redirectedOwnerPending_ = false;
    std::optional<std::pair<uint16_t, uint16_t>> breakpoint_;
};

using GeneratedCpu = ClockedCpu<detail::RuntimeTiming>;
using CalibratedCpu = ClockedCpu<detail::CalibratedTiming>;

} // namespace marty::mc286
