// SPDX-License-Identifier: MIT
// Copyright (C) 2026-2027 Daniel Balsom
#include "Machine.h"
#include "Disassembler.h"
#include "TemporaryFilePath.h"
#include <algorithm>
#include <format>
#include <fstream>

namespace {
std::string pathLabel(const std::filesystem::path& path) {
    const auto name = path.u8string();
    return {name.begin(), name.end()};
}

std::vector<uint8_t> readImage(const std::filesystem::path& path, size_t max_bytes) {
    std::ifstream image(path, std::ios::binary | std::ios::ate);
    if (!image) { throw std::runtime_error("cannot open image: " + pathLabel(path)); }
    const std::streamoff length = image.tellg();
    if (length <= 0 || static_cast<uintmax_t>(length) > max_bytes) {
        throw std::runtime_error(std::format("{}: invalid image length ({} bytes)", pathLabel(path), length));
    }
    std::vector<uint8_t> bytes(static_cast<size_t>(length));
    image.seekg(0);
    if (!image.read(reinterpret_cast<char*>(bytes.data()), length)) {
        throw std::runtime_error("cannot read image: " + pathLabel(path));
    }
    return bytes;
}
} // namespace

Machine::Machine(CpuSelection, MachineConfig config)
    : config_(std::move(config)), bus_(config_.conventional_kib, config_.extended_kib, config_.video, config_.serial,
                                      config_.floppy_types, config_.at_crystal) {
    if (!config_.bios.empty()) {
        bus_.loadBios(readImage(config_.bios, 65536), config_.bios_address);
    } else if (!config_.bios_even.empty()) {
        bus_.memory().loadBiosChips({readImage(config_.bios_even, 32768), readImage(config_.bios_odd, 32768)},
                                    config_.bios_address);
    }
    if (!config_.video_rom.empty()) {
        auto image = readImage(config_.video_rom, 0x10000);
        bus_.mountRom(Vga::RomBase, bus_.vga().optionRom(image));
    }
    for (const auto& rom : config_.roms) {
        try {
            if (!rom.path.empty()) {
                bus_.mountRom(rom.address, readImage(rom.path, Memory::kAddressSpace));
            } else {
                Memory::Chips chips;
                if (!rom.even.empty()) { chips[0] = readImage(rom.even, Memory::kAddressSpace / 2); }
                if (!rom.odd.empty()) { chips[1] = readImage(rom.odd, Memory::kAddressSpace / 2); }
                bus_.memory().mountRomChips(rom.address, std::move(chips));
            }
        } catch (const std::invalid_argument& error) {
            throw std::runtime_error(std::format("[[rom]] at {:#08x}: {}", rom.address, error.what()));
        }
    }
    // An explicit video.rom or [[rom]] on either byte lane at C0000h takes precedence.
    if (!bus_.isRom(Vga::RomBase) && !bus_.isRom(Vga::RomBase + 1)) {
        const auto rom = bus_.vga().optionRom();
        if (!rom.empty()) { bus_.mountRom(Vga::RomBase, rom); }
    }
    for (unsigned device = 0; device < config_.device_vhd.size(); ++device) {
        if (!config_.device_vhd[device].empty()) {
            bus_.ide().mount(device, config_.device_vhd[device]);
        }
    }
    resetMachine();
    for (uint8_t i = 0; i < config_.floppy.size(); ++i) {
        if (!config_.floppy[i].empty()) { mountFloppy(i, config_.floppy[i]); }
    }
    bus_.rtc().attachBackingFile(config_.nvram);
    bus_.rtc().configureFloppyDrives(config_.floppy_types);
}

void Machine::mountFloppy(uint8_t drive, const std::filesystem::path& path) {
    auto& fdc = *bus_.fdc();
    const auto type = fdc.driveType(drive);
    if (type == FloppyDriveType::None) {
        throw std::runtime_error(std::format("Floppy drive {}: is disabled", char('A' + drive)));
    }

    // Remember the file to replace, even if the working directory changes or a symlink was used.
    namespace fs = std::filesystem;
    auto source = fs::is_symlink(path) ? fs::canonical(path) : fs::absolute(path);
    auto image = readImage(source, 1440 * 1024);
    const auto size = image.size();
    if (!fdc.loadDisk(drive, std::move(image), true, std::move(source))) {
        throw std::runtime_error(std::format("{} ({} bytes) is not a supported raw image for drive {}: ({})",
                                             pathLabel(path), size, char('A' + drive), floppyDriveLabel(type)));
    }
}

void Machine::saveFloppy(uint8_t drive) {
    namespace fs = std::filesystem;
    auto& fdc = *bus_.fdc();
    if (!fdc.hasDisk(drive) || !fdc.diskImage(drive).dirty) {
        return;
    }

    const auto& image = fdc.diskImage(drive);
    const auto& path = image.source;
    if (path.empty()) {
        throw std::runtime_error("This floppy has no source file.");
    }

    // A writable directory can allow renaming over a read-only file.
    const auto status = fs::status(path);
    if (!fs::is_regular_file(status)) {
        throw std::runtime_error("Cannot find floppy image: " + pathLabel(path));
    }
    const auto mode = status.permissions();
    using P = fs::perms;
    if ((mode & (P::owner_write | P::group_write | P::others_write)) == P::none) {
        throw std::runtime_error("Read-only floppy image: " + pathLabel(path));
    }

    const xtce::TemporaryFilePath temp(path);
    std::ofstream out(temp.path(), std::ios::binary);
    out.write(reinterpret_cast<const char*>(image.bytes.data()), static_cast<std::streamsize>(image.bytes.size()));
    out.close();
    if (!out) {
        throw std::runtime_error("Cannot save floppy image: " + pathLabel(path));
    }

    fs::permissions(temp.path(), mode);
    fs::rename(temp.path(), path);
    fdc.markSaved(drive);
}

void Machine::resetCpu() {
    cpu_.reset();
    cycles_before_reset_ = instructions_before_reset_ = 0;
    state_ = MachineState::Stopped;
    suspicious_count_ = at_crystal_remainder_ = 0;
    history_.clear();
    clearCycleLog();
    error_.clear();
    rearm_breakpoint_ = false;
    if (breakpoint_) { cpu_.setBreakpoint(breakpoint_->first, breakpoint_->second); }
}

void Machine::resetMachine() {
    bus_.reset();
    last_pit_ticks_ = 0;
    resetCpu();
}

void Machine::run() {
    if (state_ == MachineState::CpuError) {
        return;
    }

    if (cpu_.breakpointHit()) {
        cpu_.clearBreakpoint();
        rearm_breakpoint_ = breakpoint_.has_value();
    }
    state_ = MachineState::Running;
}

void Machine::setBreakpoint(uint16_t cs, uint16_t ip) {
    breakpoint_ = std::make_pair(cs, ip);
    cpu_.setBreakpoint(cs, ip);
    rearm_breakpoint_ = false;
}

void Machine::clearBreakpoint() {
    breakpoint_.reset();
    cpu_.clearBreakpoint();
    rearm_breakpoint_ = false;
}

std::string Machine::getStateString() const {
    switch (state_) {
        case MachineState::Running:
            return "Running";
        case MachineState::Stopped:
            return "Stopped";
        case MachineState::BreakpointHit:
            return "Breakpoint hit";
        case MachineState::OffRails:
            return "Off rails";
        case MachineState::CpuError:
            return error_;
    }
    return {};
}

uint64_t Machine::getElapsedPitTicks(bool new_frame) {
    const auto ticks = bus_.pit()->getTicks();
    const auto delta = ticks - last_pit_ticks_;
    if (new_frame) { last_pit_ticks_ = ticks; }
    return delta;
}

const uint16_t* Machine::registers() {
    const auto& regs = cpuState().regs;
    for (unsigned i = 0; i < 8; ++i) { display_registers_[reg_to_idx(Register::AX)+i] = regs[i].value_or(0); }
    for (unsigned i = 0; i < 4; ++i) { display_registers_[i] = regs[i+8].value_or(0); }
    display_registers_[reg_to_idx(Register::PC)] = cpu_.instructionPointer();
    display_registers_[reg_to_idx(Register::FLAGS)] = regs[14].value_or(0);
    return display_registers_.data();
}

std::string Machine::getQueueDebugString() const {
    const auto& eu = cpu_.executionUnit();
    return std::format("{} / 6 prefetch bytes, {} / 3 decoded instructions",
                       eu.biu().prefetchQueue().size(), eu.iu().size());
}

const char* Machine::getExecutionState() const {
    if (cpu_.shutdown()) { return "Shutdown"; }
    if (cpu_.halted()) { return "Halted"; }
    return cpu_.executionUnit().executing() ? "Executing" : "Waiting for instruction";
}

void Machine::observeInstruction(uint16_t cs, uint16_t ip, uint32_t base) {
    const auto byte = [&](unsigned i) { return bus_.peek((base + uint16_t(ip + i)) & 0xffffff); };
    const auto opcode = byte(0);
    if (history_enabled_) {
        Disassembler decoder;
        std::string text;
        for (unsigned i = 0; i < Disassembler::MAX_INSTRUCTION_BYTES; ++i) {
            if (decoder.disassemble(byte(i), i == 0, text)) { break; }
        }
        history_.push_front({cs,ip,std::move(text)});
        if (history_.size() > 1000) { history_.pop_back(); }
    }
    if (software_interrupt_ && opcode == 0xcd && byte(1) == *software_interrupt_) {
        state_ = MachineState::BreakpointHit;
    }
    if (off_rails_) {
        suspicious_count_ = opcode == 0 || opcode == 0xff ? suspicious_count_ + 1 : 0;
        if (suspicious_count_ >= 20) { state_ = MachineState::OffRails; }
    }
}

bool Machine::tick() {
    const bool watch = history_enabled_ || software_interrupt_ || off_rails_ || rearm_breakpoint_;
    const bool before_issue = watch && !cpu_.executionUnit().executing() && !cpu_.halted() && cpu_.executionUnit().iu().size();
    const auto cs = cpu_.instructionSegment(), ip = cpu_.instructionPointer();
    const auto base = segmentBase(1);
    const auto retired = instructionCount();
    try {
        if (logging_ && log_capacity_) {
            const auto address = cpu_.microaddress();
            const auto cycle = cpu_.clock(host_);
            static constexpr const char* phase[] = {"idle", "address", "wait", "complete"};
            const auto& pins = bus_.dataBus();
            const bool transfer = cycle.bytes && !cycle.acknowledge && !cycle.halt;
            std::string data = "----";
            if (transfer && (cycle.write || cycle.phase == decltype(cycle.phase)::Complete)) {
                data = (pins.highEnabled() ? std::format("{:02X}", pins.data >> 8) : "--") +
                       (pins.lowEnabled() ? std::format("{:02X}", pins.data & 0xff) : "--");
            }
            cycle_log_.push_back(std::format("{:10}   {:03X}   {:8} {:6} {:06X}   {}   {}    {}",
                cycles_before_reset_ + cycle.timestamp, address, phase[unsigned(cycle.phase)],
                cycle.phase == decltype(cycle.phase)::Idle ? "-" : cycle.halt ? "HALT" : cycle.acknowledge ? "INTA" : cycle.fetch ? "FETCH" :
                cycle.io ? (cycle.write ? "IOW" : "IOR") : (cycle.write ? "MEMW" : "MEMR"),
                cycle.address, transfer ? char('0' + (pins.address & 1)) : '-',
                transfer ? char('0' + pins.bhe_n) : '-', data));
            if (cycle_log_.size() > log_capacity_) { cycle_log_.pop_front(); }
        } else { cpu_.clockFast(host_); }
    } catch (const std::exception& e) {
        error_ = std::format("286 at {:04X}:{:04X}, microaddress {:03X}: {}", cs, ip, cpu_.microaddress(), e.what());
        xtce::log::error() << error_ << '\n';
        state_ = MachineState::CpuError;
        return false;
    }
    if (bus_.takeCpuResetRequest()) {
        cycles_before_reset_ = cycleCount();
        instructions_before_reset_ = instructionCount();
        cpu_.warmReset();
        suspicious_count_ = 0;
        return true;
    }

    if (cpu_.breakpointHit()) {
        state_ = MachineState::BreakpointHit;
        return false;
    }

    if (before_issue && (cpu_.executionUnit().executing() || instructionCount() != retired)) {
        if (rearm_breakpoint_) {
            cpu_.setBreakpoint(breakpoint_->first, breakpoint_->second);
            rearm_breakpoint_ = false;
        }
        observeInstruction(cs, ip, base);
        if (state_ == MachineState::BreakpointHit || state_ == MachineState::OffRails) { return false; }
    }
    return true;
}

void Machine::run_for(uint64_t at_crystal_ticks) {
    const unsigned partial = unsigned(at_crystal_ticks % AtClock::kDivider) + at_crystal_remainder_;
    at_crystal_remainder_ = partial % AtClock::kDivider;
    runCycles(at_crystal_ticks / AtClock::kDivider + partial / AtClock::kDivider);
}

void Machine::runCycles(uint64_t cycles) {
    if (state_ == MachineState::CpuError) {
        return;
    }

    for (uint64_t i = 0; i < cycles; ++i) {
        if (!tick()) {
            break;
        }
    }
}

uint64_t Machine::stepInstruction() {
    run();
    if (!isRunning()) { return 0; }
    const auto start = cycleCount(), retired = instructionCount();
    do { if (!tick()) { break; } } while (instructionCount() == retired && !cpu_.halted());
    if (isRunning()) { stop(); }
    return cycleCount() - start;
}

std::vector<Machine::InstructionHistoryEntry> Machine::getHistory(size_t count) const {
    return {history_.begin(), history_.begin() + std::min(count, history_.size())};
}

void Machine::setCycleLogCapacity(size_t capacity) {
    log_capacity_ = capacity;
    while (cycle_log_.size() > capacity) { cycle_log_.pop_front(); }
}
