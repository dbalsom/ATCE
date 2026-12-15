// SPDX-License-Identifier: MIT
// Copyright (C) 2026-2027 Daniel Balsom
#include "TestHost.h"
#include <chrono>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <iterator>

int main(int argc, char** argv) {
    if (argc < 2 || argc > 3) { std::cerr << "usage: host_rom_runner ROM [WAIT_TICKS]\n"; return 2; }

    try {
        std::ifstream input(argv[1], std::ios::binary);
        const std::vector<uint8_t> rom{std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};

        if (rom.size() != 65536) { throw std::runtime_error("expected a 64 KiB ROM"); }

        TestHost host; host.tracing = false;
        host.waits = argc == 3 ? unsigned(std::stoul(argv[2])) : 0;
        std::copy(rom.begin(), rom.end(), host.memory.begin() + 0xF0000);
        std::copy(rom.begin(), rom.end(), host.memory.begin() + 0xFF0000);

        marty::mc286::GeneratedCpu cpu;
        const auto start = std::chrono::steady_clock::now();

        for (uint64_t n = 0; n < 1000000000 && !cpu.halted(); ++n) { cpu.clockFast(host); }

        const double elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
        const bool passed = cpu.halted() && !host.posts.empty() && host.posts.back() == 0xFF;

        std::cout << std::setprecision(17) << "{\"passed\":" << (passed ? "true" : "false")
            << ",\"instructions\":" << cpu.instructionCount() << ",\"microsteps\":" << cpu.microstepCount()
            << ",\"scheduler_ticks\":" << cpu.cycle() << ",\"text_bytes\":" << host.textBytes
            << ",\"elapsed_seconds\":" << elapsed << ",\"effective_mhz\":" << cpu.microstepCount() / elapsed / 1e6
            << ",\"mhz_basis\":\"one_nominal_cycle_per_microstep\",\"cs\":" << cpu.instructionSegment()
            << ",\"ip\":" << cpu.instructionPointer() << ",\"microaddress\":" << cpu.microaddress() << "}\n";
        return passed ? 0 : 1;
    } catch (const std::exception& e) { std::cerr << e.what() << '\n'; return 1; }
}
