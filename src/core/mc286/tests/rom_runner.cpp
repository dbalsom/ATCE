// SPDX-License-Identifier: MIT
// Copyright (C) 2026-2027 Daniel Balsom
// Execute an unmodified 64 KiB BIOS ROM through the standalone ExecutionUnit.
#include "ExecutionUnit.h"
#include "constants.h"
#include <algorithm>
#include <chrono>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <iterator>
#include <sstream>

using namespace marty::mc286;

static uint64_t number(const char* argument) {
    const std::string value(argument);

    if (value.empty() || value.front() < '0' || value.front() > '9') {
        throw std::runtime_error("expected an unsigned integer: " + value);
    }

    size_t consumed = 0;
    const auto parsed = std::stoull(value, &consumed, 0);

    if (consumed != value.size()) {
        throw std::runtime_error("invalid integer: " + value);
    }

    return parsed;
}

static std::string jsonQuoted(const std::string& input) {
    std::ostringstream out;
    out << '"';

    for (unsigned char c : input) {
        if (c == '"' || c == '\\') {
            out << '\\' << c;
        } else if (c < 32) {
            out << "\\u" << std::hex << std::setw(4) << std::setfill('0') << unsigned(c);
        } else {
            out << c;
        }
    }

    out << '"';
    return out.str();
}

int main(int argc, char** argv) {
    try {
        const std::string usage = "usage: rom_runner ROM OUTPUT_PREFIX [MAX_INSTRUCTIONS [POST_PORT [TEXT_PORT]]] [--benchmark]";

        if (argc == 2 && std::string(argv[1]) == "--help") {
            std::cout << usage << '\n'
                << "--benchmark disables diagnostic traces and live POST/text output.\n"
                << "Effective MHz = microsteps / elapsed seconds / 1e6 (one nominal cycle per microstep, not hardware timing).\n";
            return 0;
        }

        const bool benchmark = argc > 1 && std::string(argv[argc - 1]) == "--benchmark";

        if (benchmark) { --argc; }

        if (argc < 3 || argc > 6) {
            throw std::runtime_error(usage);
        }

        const uint64_t maxInstructions = argc > 3 ? number(argv[3]) : 100000000;
        const uint64_t postPort = argc > 4 ? number(argv[4]) : 0x190;
        const uint64_t textPort = argc > 5 ? number(argv[5]) : 0x191;

        if (postPort > 0xFFFF || textPort > 0xFFFF || !maxInstructions) {
            throw std::runtime_error("invalid limit or I/O port");
        }

        std::ifstream input(argv[1], std::ios::binary);

        if (!input) { throw std::runtime_error("cannot open ROM"); }

        auto rom = std::make_shared<std::vector<uint8_t>>(
            std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());

        if (rom->size() != 65536) { throw std::runtime_error("BIOS must be exactly 65536 bytes"); }

        auto ram = std::make_shared<std::vector<uint8_t>>(0xA0000, 0);

        Memory memory;
        memory.initialRegions = {{0, ram}, {0xF0000, rom}, {0xFF0000, rom}};

        // Post-RESET starting state with zeroed general registers.
        State initial;

        for (unsigned n = 0; n < 12; ++n) { initial.regs[n] = 0; }

        initial.regs[9] = 0xF000;
        initial.regs[13] = 0xFFF0;
        initial.regs[14] = 2;
        initial.regs[23] = 0xFFF0;
        initial.privilegeLevel = 0;

        for (auto& cache : initial.segmentCaches) { cache = {0, 0xFFFF, 0x82}; }

        initial.segmentCaches[1] = {0xFF0000, 0xFFFF, 0x82};
        initial.codeTransferMetadata = 0xFFFF;
        initial.interruptTable = {0, 0xFFFF, 0};
        initial.globalTable = {0, 0xFFFF, 0};

        // Keep external interrupt and coprocessor inputs inactive during the ROM run.
        initial.asynchronousEventPending = false;
        initial.nmiBlocked = false;
        initial.faultHold = false;
        initial.coprocessorBusy = false;
        initial.coprocessorError = false;

        Model model;
        model.explicitSegmentCaches = true;
        model.trace = !benchmark;

        ExecutionUnit cpu(memory, model);
        cpu.startStream(initial);
        std::ofstream textFile, traceFile;

        if (!benchmark) {
            textFile.open(std::string(argv[2]) + ".txt", std::ios::binary);
            traceFile.open(std::string(argv[2]) + ".trace.txt");

            if (!textFile || !traceFile) { throw std::runtime_error("cannot open diagnostic output files"); }
        }

        std::ofstream report(std::string(argv[2]) + ".json");

        if (!report) { throw std::runtime_error("cannot open report file"); }

        std::deque<std::string> recent;
        std::vector<unsigned> posts;
        uint64_t instructions = 0, microsteps = 0, textBytes = 0;
        std::string reason = "instruction limit reached";
        uint32_t instructionAddress = 0xFFFFF0;
        bool issued = false;

        // Excludes ROM loading, CPU setup, report serialization and process startup.
        // Includes formatting, EU execution, memory/I/O servicing and RAM compaction.
        const auto started = std::chrono::steady_clock::now();

        try {
            for (; instructions < maxInstructions; ++instructions) {
                issued = false;
                cpu.clearTrace();
                const auto& state = cpu.state();

                if (!state.segmentCaches[1].baseKnown() || !state.regs[13]) {
                    throw Unsupported("code address is unknown");
                }

                instructionAddress = (*state.segmentCaches[1].base + *state.regs[13]) & 0xFFFFFF;

                if (!benchmark) {
                    std::string line = hex(*state.regs[9], 4) + ":" + hex(*state.regs[13], 4) +
                        " physical=" + hex(instructionAddress, 6) + " bytes=";

                    for (unsigned n = 0; n < 10; ++n) {
                        const auto byte = memory.byteAt((*state.segmentCaches[1].base + uint16_t(*state.regs[13] + n)) & 0xFFFFFF);

                        if (!byte) { break; }

                        line += hex(*byte, 2);
                    }

                    recent.push_back(line);

                    if (recent.size() > 32) { recent.pop_front(); }
                }

                // Fetch and decode one instruction at a time through the BIU/IU queues.
                unsigned clocks = 0;

                while (!cpu.iu().size()) {
                    if (++clocks > 64) { throw Unsupported("instruction formatter made no progress"); }

                    if (auto request = cpu.requestCode(2)) {
                        uint16_t data = 0;

                        for (unsigned n = 0; n < request->count; ++n) {
                            const auto address = (*cpu.state().segmentCaches[1].base + uint16_t(request->offset + n)) & 0xFFFFFF;
                            const auto byte = memory.byteAt(address);

                            if (!byte) { throw Unsupported("unmapped CODE address " + hex(address, 6)); }

                            data |= uint16_t(*byte) << (8 * n);
                        }

                        if (!cpu.supplyCode(*request, data)) { throw Unsupported("CODE response rejected"); }
                    }

                    (void)cpu.clockIu();
                }

                cpu.issueNext();
                issued = true;

                const auto result = cpu.run();
                microsteps += result.steps;

                for (const auto& access : memory.accesses) {
                    if (access.io && access.write && access.address == postPort) {
                        posts.push_back(access.data);

                        if (!benchmark) {
                            std::cout << "POST " << hex(access.data, 2) << " at " << instructions << " instructions\n" << std::flush;
                        }
                    }

                    if (access.io && access.write && textPort && access.address == textPort) {
                        ++textBytes;

                        if (!benchmark) { textFile.put(char(access.data)); }
                    }
                }

                if (result.stop != Stop::Completed) {
                    reason = result.stop == Stop::Halted ? "halted" : result.reason;
                    ++instructions;
                    break;
                }

                // Compact only committed writes into the external RAM backing.
                for (const auto& byte : memory.bytes) {
                    if (byte.first >= ram->size()) {
                        throw Unsupported("write outside configured RAM at " + hex(byte.first, 6));
                    }

                    (*ram)[byte.first] = byte.second;
                }

                memory.bytes.clear();
                memory.accesses.clear();
                memory.requests.clear();
            }
        } catch (const std::exception& error) {
            reason = error.what();
        }

        const double elapsedSeconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();
        const double microstepsPerSecond = elapsedSeconds > 0 ? double(microsteps) / elapsedSeconds : 0;
        const bool passed = cpu.halted() && !posts.empty() && posts.back() == 0xFF;

        for (const auto& line : recent) { traceFile << line << '\n'; }

        for (const auto& line : cpu.trace()) { traceFile << line << '\n'; }

        report << std::setprecision(17) << "{\n  \"passed\": " << (passed ? "true" : "false")
            << ",\n  \"reason\": " << jsonQuoted(reason)
            << ",\n  \"instructions\": " << instructions << ",\n  \"microsteps\": " << microsteps
            << ",\n  \"iu_cycles\": " << cpu.iu().timing().cycles
            << ",\n  \"text_bytes\": " << textBytes
            << ",\n  \"benchmark\": " << (benchmark ? "true" : "false")
            << ",\n  \"elapsed_seconds\": " << elapsedSeconds
            << ",\n  \"microsteps_per_second\": " << microstepsPerSecond
            << ",\n  \"mhz_basis\": \"one_nominal_cycle_per_microstep\""
            << ",\n  \"effective_mhz\": ";

        if (passed && elapsedSeconds > 0) { report << microstepsPerSecond / 1e6; } else { report << "null"; }

        report
            << ",\n  \"instruction_address\": " << instructionAddress
            << ",\n  \"microaddress\": " << (issued ? std::to_string(cpu.microaddress()) : "null")
            << ",\n  \"posts\": [";

        for (size_t n = 0; n < posts.size(); ++n) { report << (n ? ", " : "") << posts[n]; }

        report << "],\n  \"registers\": [";

        for (unsigned n = 0; n < cpu.state().regs.size(); ++n) {
            if (n) { report << ", "; }

            if (cpu.state().regs[n]) { report << *cpu.state().regs[n]; } else { report << "null"; }
        }

        report << "]\n}\n";
        report.close();

        if (!report) { throw std::runtime_error("cannot write report file"); }

        std::cout << (passed ? "PASS: " : "STOP: ") << reason << " at " << hex(instructionAddress, 6)
            << (issued ? " u" + hex(cpu.microaddress(), 3) : " before issue") << '\n';

        if (benchmark && passed && elapsedSeconds > 0) {
            std::cout << std::fixed << std::setprecision(3) << "Effective MHz: " << microstepsPerSecond / 1e6
                << " (1 nominal cycle/microstep; not hardware timing)\n"
                << microsteps << " microsteps, " << instructions << " instructions in " << elapsedSeconds << " s\n";
        }

        return passed ? 0 : 1;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 2;
    }
}
