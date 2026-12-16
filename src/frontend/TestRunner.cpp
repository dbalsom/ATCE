// SPDX-License-Identifier: MIT
// Copyright (C) 2026-2027 Daniel Balsom
#include "TestRunner.h"
#include <array>
#include <format>
#include <map>
#include "GeneratedCpu.h"
#include "mooreader.h"

namespace {
using Cpu = marty::mc286::CalibratedCpu;
using Case = Moo::Reader::Test;
constexpr std::array<unsigned, 14> registers{0, 3, 1, 2, 9, 10, 11, 8, 4, 5, 6, 7, 13, 14};

// Replay each case on a private bus. RAM has no PC motherboard ROM or I/O devices.
struct Access {
    uint32_t address;
    uint8_t value;
    bool write, io;
    bool operator==(const Access&) const = default;
};

struct CaptureBus {
    std::map<uint32_t, uint8_t> ram;
    std::map<uint32_t, uint8_t> written;
    uint16_t last_data = 0;
    std::vector<Access> accesses;

    void startAccess(uint32_t, unsigned, bool, bool, bool, bool) {}
    bool ready() const { return true; }
    void tick() {}
    void driveWriteData(uint16_t) {}
    void setLock(bool) {}
    void setPassiveOrHalt(bool) {}
    bool interruptPending() const { return false; }
    uint16_t acknowledge() { return 0xffff; }
    uint8_t peek(uint32_t address) const {
        auto it = ram.find(address);
        return it == ram.end() ? 0 : it->second;
    }
    void record(uint32_t address, unsigned width, uint16_t value, bool write, bool io) {
        for (unsigned i = 0; i < width; ++i) {
            accesses.push_back({(address + i) & (io ? 0xffffu : 0xffffffu), uint8_t(value >> (8*i)), write, io});
        }
    }
    uint16_t read(uint32_t address, unsigned width, bool fetch, bool io, uint64_t) {
        last_data = io ? 0xffff : peek(address);
        if (!io && width == 2) { last_data |= uint16_t(peek((address + 1) & 0xffffff)) << 8; }
        if (!fetch) { record(address, width, last_data, false, io); }
        return last_data;
    }
    void write(uint32_t address, uint16_t data, unsigned width, bool io, uint64_t) {
        last_data = data;
        record(address, width, data, true, io);
        if (io) { return; }
        for (unsigned i = 0; i < width; ++i) {
            auto a = (address + i) & 0xffffff;
            ram[a] = written[a] = uint8_t(data >> (8 * i));
        }
    }
};

unsigned busStatus(const Cpu::Cycle& c) {
    if (c.halt) { return 4; }
    if (c.acknowledge) { return 0; }
    if (c.fetch) { return 13; }
    if (c.io) { return c.write ? 10 : 9; }
    return c.write ? 6 : 5;
}

std::string compareCycle(const Cpu::Cycle& c, const Moo::Reader::Cycle& expected, uint16_t data) {
    using Phase = Cpu::BusPhase;
    const unsigned t = c.phase == Phase::Idle ? 0 : c.phase == Phase::Address ? 1 : 2;
    if (t != expected.t_state) {
        return std::format("clock {} T-state {}, expected {}", c.timestamp, t, expected.t_state);
    }
    if (c.phase == Phase::Address) {
        if (busStatus(c) != expected.bus_status || c.address != expected.address_latch) {
            return std::format("clock {} status {} at {:06X}, expected {} at {:06X}", c.timestamp,
                busStatus(c), c.address, expected.bus_status, expected.address_latch);
        }
        if (!c.halt && !c.acknowledge) {
            const bool upper_lane = c.bytes == 2 || (c.address & 1);
            if (upper_lane == bool(expected.pin_bitfield0.bhe)) {
                return std::format("clock {} byte enable differs", c.timestamp);
            }
        }
    }
    if (c.phase == Phase::Complete && c.bytes && !c.halt) {
        const uint16_t other = (c.address & 1) ? expected.data_bus >> 8 : expected.data_bus;
        const uint16_t mask = c.bytes == 2 ? 0xffff : 0xff;
        if ((data & mask) != (other & mask)) {
            return std::format("clock {} data {:04X}, expected {:04X}", c.timestamp, data & mask, other & mask);
        }
    }
    return {};
}

// A capture latches address and byte lanes at Ts. Its data is valid at Tc.
std::vector<Access> dataAccesses(const Case& test) {
    std::vector<Access> out;
    const Moo::Reader::Cycle* start = nullptr;
    for (const auto& c : test.cycles) {
        if (c.t_state == 1) { start = &c; }
        if (c.t_state != 2 || !start) { continue; }
        const auto status = start->bus_status;
        if (status == 5 || status == 6 || status == 9 || status == 10) {
            const bool io = status == 9 || status == 10;
            const auto a = start->address_latch;
            const unsigned width = ((a & 1) || start->pin_bitfield0.bhe) ? 1 : 2;
            for (unsigned i = 0; i < width; ++i) {
                out.push_back({(a+i) & (io ? 0xffffu : 0xffffffu), uint8_t(c.data_bus >> (8*((a & 1) + i))),
                               status == 6 || status == 10, io});
            }
        }
        start = nullptr;
    }
    return out;
}

std::string runCase(Cpu& cpu, const Case& test, bool cycles) {
    CaptureBus bus;
    auto initial = Cpu::resetState();
    for (auto r : Moo::REG16Range()) {
        if (!test.init_state.regs.HasRegister(r)) { return "missing initial register"; }
        initial.regs[registers.at(unsigned(r))] = test.GetInitialRegister(r);
    }
    for (unsigned i = 0; i < 4; ++i) { initial.segmentCaches[i].base = uint32_t(*initial.regs[8+i]) << 4; }
    for (const auto& byte : test.init_state.ram) { bus.ram[byte.address] = byte.value; }
    auto expected_ram = bus.ram;
    for (const auto& byte : test.final_state.ram) { expected_ram[byte.address] = byte.value; }
    cpu.reset(std::move(initial));

    constexpr unsigned clock_limit = 1000000;
    unsigned clocks = 0;
    while (!cpu.haltedOnBus() && !cpu.shutdown() && clocks < clock_limit) {
        if (cycles) {
            if (clocks >= test.cycles.size()) { return "capture ended before HALT"; }
            const auto snapshot = cpu.clock(bus);
            auto difference = compareCycle(snapshot, test.cycles[clocks], bus.last_data);
            if (!difference.empty()) { return difference; }
        } else { cpu.clockFast(bus); }
        ++clocks;
    }
    if (cpu.shutdown()) { return "CPU entered shutdown"; }
    if (!cpu.haltedOnBus()) { return "timeout waiting for HALT"; }
    if (cycles && clocks != test.cycles.size()) { return "HALT preceded end of capture"; }
    // Hardware ends the trace at HALT Ts, then samples architectural state via NMI.
    // The EU can retire HLT after that bus edge. Let it publish its final IP.
    while (!cpu.halted() && !cpu.shutdown() && clocks < clock_limit) { cpu.clockFast(bus); ++clocks; }
    if (!cpu.halted()) { return "HALT bus cycle without instruction retirement"; }

    for (auto r : Moo::REG16Range()) {
        const auto value = cpu.state().regs[registers.at(unsigned(r))];
        const auto expected = test.GetFinalRegister(r, false);
        const auto mask = test.final_state.masks.HasRegister(r) ? test.final_state.masks.GetRegister(r) : 0xffff;
        if (!value || (cpu.state().regKnownMasks[registers.at(unsigned(r))] & mask) != mask || ((*value ^ expected) & mask)) {
            return std::format("{} {:04X}, expected {:04X} (mask {:04X})",
                Moo::GetRegister16Name(r), value.value_or(0), expected, mask);
        }
    }
    for (const auto& [address, expected] : expected_ram) {
        if (bus.peek(address) != expected) {
            return std::format("RAM[{:06X}] {:02X}, expected {:02X}", address, bus.peek(address), expected);
        }
    }
    if (bus.accesses != dataAccesses(test)) { return "ordered data bus accesses differ"; }
    for (const auto& [address, data] : bus.written) {
        if (!expected_ram.contains(address)) { return std::format("unexpected write at {:06X}", address); }
    }
    return {};
}
} // namespace

bool TestRunner::runAllTests(size_t max_tests) {
    std::ranges::sort(files_);
    if (files_.empty()) { std::cerr << "No matching 286 MOO files found\n"; return false; }
    size_t passed = 0, failed = 0, revoked = 0;
    bool file_error = false;
    Cpu cpu;
    for (const auto& file : files_) {
        try {
            Moo::Reader reader;
            auto revocations = file.parent_path().parent_path() / "revocation_list.txt";
            if (std::filesystem::exists(revocations)) { reader.AddRevocationList(revocations.string()); }
            reader.AddFromFile(file.string());
            if (reader.GetHeader().cpu_type != Moo::Reader::CPU286) { throw std::runtime_error("expected a 286 capture"); }
            size_t count = 0, bad = 0;
            for (const auto& test : reader) {
                if (max_tests && count >= max_tests) { break; }
                if (reader.IsRevoked(test)) { ++revoked; continue; }
                ++count;
                std::string difference;
                try { difference = runCase(cpu, test, compare_cycles_); }
                catch (const std::exception& e) { difference = e.what(); }
                if (!difference.empty()) {
                    if (++bad <= 3) {
                        std::cerr << file.filename().string() << " #" << test.index << " " << test.name
                                  << " - " << difference << '\n';
                    }
                }
            }
            passed += count - bad;
            failed += bad;
            std::cout << file.filename().string() << "  " << count - bad << "/" << count << " passed\n";
        } catch (const std::exception& e) {
            std::cerr << file.string() << " - " << e.what() << '\n';
            file_error = true;
        }
    }
    std::cout << "Passed " << passed << ", failed " << failed << ", revoked " << revoked << '\n';
    return passed && !failed && !file_error;
}
