// SPDX-License-Identifier: MIT
// Copyright (C) 2026-2027 Daniel Balsom
#pragma once
#include "GeneratedCpu.h"
#include "cpu_types.h"

namespace marty::mc286 {

// The host forwards 286 transfers to the motherboard, which owns its address
// map, A20 policy, wait states and interrupt controller.
template<class BusType> struct XtceBusHost {
    BusType& bus;
    void tick() { bus.tick(); }
    bool ready() { return bus.ready(); }
    bool interruptPending() { return bus.interruptPending(); }
    void setLock(bool value) { bus.setLock(value); }
    void setPassiveOrHalt(bool value) { bus.setPassiveOrHalt(value); }
    void driveWriteData(uint16_t value) { bus.driveWriteData(value); }
    void startAccess(uint32_t address, unsigned bytes, bool fetch, bool io, bool write, bool acknowledge) {
        const auto status = acknowledge ? BusStatus::InterruptAcknowledge : fetch ? BusStatus::InstructionFetch :
            io ? (write ? BusStatus::IoWrite : BusStatus::IoRead) : (write ? BusStatus::MemoryWrite : BusStatus::MemoryRead);
        bus.startAccess(address, status, bytes);
    }
    uint16_t read(uint32_t address, unsigned bytes, bool fetch, bool io, uint64_t) {
        return bus.readTransfer(address, bytes, fetch ? BusStatus::InstructionFetch : io ? BusStatus::IoRead : BusStatus::MemoryRead);
    }
    void write(uint32_t address, uint16_t value, unsigned bytes, bool io, uint64_t) {
        bus.writeTransfer(address, value, bytes, io ? BusStatus::IoWrite : BusStatus::MemoryWrite);
    }
    uint16_t acknowledge() { return bus.read(); }
    void startHalt(uint32_t address) { bus.startAccess(address, BusStatus::Halt, 1); }
    void completeHalt() { bus.setPassiveOrHalt(true); }
};

template<class BusType> class XtceCpu {
public:
    using Core = GeneratedCpu;
    explicit XtceCpu(BusType& bus) : bus_(bus) {}
    BusType& getBus() { return bus_; }
    Core& core() { return core_; }
    const Core& core() const { return core_; }
    void reset() { core_.reset(); }
    void warmReset() { core_.warmReset(); }
    Core::RunResult run_for(int cycles) {
        XtceBusHost<BusType> host{bus_};
        return core_.runFor(host, cycles > 0 ? uint64_t(cycles) : 0);
    }
    uint64_t cycle() const { return core_.cycle(); }
    uint64_t instructionCount() const { return core_.instructionCount(); }
    bool isHalted() const { return core_.halted(); }
    bool isShutdown() const { return core_.shutdown(); }
    bool haltedOnBus() const { return core_.haltedOnBus(); }
    uint16_t getRealIP() const { return core_.instructionPointer(); }
    uint16_t getInstructionPointer() const { return core_.instructionPointer(); }
    void setNmiLine(bool value) { core_.setNmiLine(value); }
    void setCoprocessorInputs(bool busy, bool error) { core_.setCoprocessorInputs(busy, error); }
    void setCoprocessorDataRequest(bool active) { core_.setCoprocessorDataRequest(active); }
    bool coprocessorDataAcknowledge() const { return core_.coprocessorDataAcknowledge(); }
    void setBreakpoint(uint16_t cs, uint16_t ip) { core_.setBreakpoint(cs, ip); }
    void clearBreakpoint() { core_.clearBreakpoint(); }
    uint16_t getRegister(Register reg) const {
        const auto value = [this](unsigned index) { return core_.state().regs[index].value_or(0); };
        const auto index = reg_to_idx(reg);

        if (index >= reg_to_idx(Register::AX) && index <= reg_to_idx(Register::DI)) {
            return value(unsigned(index - reg_to_idx(Register::AX)));
        }

        switch (reg) {
            case Register::ES: return value(8);
            case Register::CS: return value(9);
            case Register::SS: return value(10);
            case Register::DS: return value(11);
            case Register::PC: return value(13);
            case Register::FLAGS: return value(14);
            case Register::SIGMA: return core_.state().sigma.value_or(0);
            default: throw std::invalid_argument("808x internal register has no 286 mapping");
        }
    }
    std::array<uint16_t, 8> getMainRegisters() const {
        std::array<uint16_t, 8> result{};

        for (unsigned n = 0; n < result.size(); ++n) { result[n] = core_.state().regs[n].value_or(0); }

        return result;
    }
private:
    BusType& bus_;
    Core core_;
};
} // namespace marty::mc286
