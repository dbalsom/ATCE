// SPDX-License-Identifier: MIT
// Copyright (C) 2026-2027 Daniel Balsom
#pragma once
#include <deque>
#include "Bus.h"
#include "CpuSelection.h"
#include "MachineConfig.h"
#include "mc286/XtceAdapter.h"

enum class MachineState { Running, Stopped, BreakpointHit, OffRails, CpuError };

class Machine {
public:
    struct InstructionHistoryEntry { uint16_t cs, ip; std::string disassembly; };
    explicit Machine(CpuSelection = {}, MachineConfig config = {});
    void mountFloppy(uint8_t drive, const std::filesystem::path& path);
    void saveFloppy(uint8_t drive);
    const MachineConfig& configuration() const { return config_; }
    unsigned cpuHz() const { return bus_.clock().busHz(); }
    void run_for(uint64_t at_crystal_ticks);
    void runCycles(uint64_t cycles);
    uint64_t stepInstruction();
    void resetCpu();
    void resetMachine();
    MachineState getState() const { return state_; }
    bool isRunning() const { return state_ == MachineState::Running; }
    void stop() { state_ = MachineState::Stopped; }
    void run();
    std::string getStateString() const;
    std::string getCpuName() const { return cpuSelectionName({}); }
    uint64_t cycleCount() const { return cycles_before_reset_ + cpu_.cycle(); }
    uint64_t instructionCount() const { return instructions_before_reset_ + cpu_.instructionCount(); }
    Bus* getBus() { return &bus_; }
    uint8_t peekPhysical(uint32_t address) const { return bus_.peek(address); }
    void keyEvent(Keyboard::Key key, bool pressed) { bus_.keyEvent(key, pressed); }
    void sendScanCode(uint8_t code) { bus_.enqueueScanCode(code); }
    uint64_t getElapsedPitTicks(bool new_frame);

    const uint16_t* registers();
    const marty::mc286::State& cpuState() const { return cpu_.state(); }
    uint16_t getRealIP() const { return cpu_.instructionPointer(); }
    uint16_t getInstructionPointer() const { return cpu_.instructionPointer(); }
    uint16_t microaddress() const { return cpu_.microaddress(); }
    std::string getQueueDebugString() const;
    const char* getExecutionState() const;
    uint32_t segmentBase(unsigned segment) const { return cpuState().segmentCaches.at(segment).base.value_or(0); }

    void setBreakpoint(uint16_t cs, uint16_t ip);
    void clearBreakpoint();
    bool hasBreakpoint() const { return breakpoint_.has_value(); }
    bool breakpointHit() const { return state_ == MachineState::BreakpointHit; }
    uint16_t breakpointCS() const { return breakpoint_.value().first; }
    uint16_t breakpointIP() const { return breakpoint_.value().second; }
    void setSoftwareInterruptBreakpoint(uint8_t vector) { software_interrupt_ = vector; }
    void clearSoftwareInterruptBreakpoint() { software_interrupt_.reset(); }
    void setOffRailsDetection(bool active) { off_rails_ = active; suspicious_count_ = 0; }

    void setLogInstructions(bool enabled) { history_enabled_ = enabled; }
    bool isLogInstructions() const { return history_enabled_; }
    std::vector<InstructionHistoryEntry> getHistory(size_t count) const;
    void setCycleLogging(bool enabled) { logging_ = enabled; }
    bool isCycleLogging() const { return logging_; }
    void clearCycleLog() { cycle_log_.clear(); }
    void setCycleLogCapacity(size_t capacity);
    size_t getCycleLogCapacity() const { return log_capacity_; }
    const std::deque<std::string>& getCycleLogBuffer() const { return cycle_log_; }

private:
    MachineConfig config_;
    Bus bus_;
    marty::mc286::CalibratedCpu cpu_;
    marty::mc286::XtceBusHost<Bus> host_{bus_};
    MachineState state_ = MachineState::Stopped;
    std::array<uint16_t, 32> display_registers_{};
    uint64_t last_pit_ticks_ = 0;
    uint64_t cycles_before_reset_ = 0, instructions_before_reset_ = 0;
    unsigned at_crystal_remainder_ = 0;
    std::optional<std::pair<uint16_t,uint16_t>> breakpoint_;
    bool rearm_breakpoint_ = false;
    std::optional<uint8_t> software_interrupt_;
    bool off_rails_ = false, history_enabled_ = false, logging_ = false;
    unsigned suspicious_count_ = 0;
    size_t log_capacity_ = 10000;
    std::deque<InstructionHistoryEntry> history_;
    std::deque<std::string> cycle_log_;
    std::string error_;
    bool tick();
    void observeInstruction(uint16_t cs, uint16_t ip, uint32_t base);
};
