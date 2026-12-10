// SPDX-License-Identifier: MIT
// Copyright (C) 2026-2027 Daniel Balsom
#include "Machine.h"
#include <chrono>
#include <fstream>
#include <iostream>
#include <stdexcept>

namespace fs = std::filesystem;

namespace {
void check(bool condition, const char* message) {
    if (!condition) { throw std::runtime_error(message); }
}

void writeFile(const fs::path& path, std::string_view bytes) {
    std::ofstream out(path, std::ios::binary);
    out.exceptions(std::ios::failbit | std::ios::badbit);
    out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
}

struct Workspace {
    fs::path previous = fs::current_path();
    fs::path root = fs::temp_directory_path() /
        ("atce-config-test-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    Workspace() {
        check(fs::create_directory(root), "create unique test directory");
        fs::create_directory(root / "app");
        fs::current_path(root);
    }
    ~Workspace() {
        std::error_code ec;
        fs::current_path(previous, ec);
        fs::remove_all(root, ec);
    }
};

void expectFailure(auto action, std::string_view message) {
    try { action(); }
    catch (const std::exception& error) {
        if (std::string_view(error.what()).find(message) != std::string_view::npos) { return; }
        throw;
    }
    throw std::runtime_error("expected failure: " + std::string(message));
}
} // namespace

int main() {
    try {
        Workspace workspace;
        const fs::path app = workspace.root / "app";
        check(loadMachineConfig({}, app).floppy0.empty(), "defaults without any TOML");
        writeFile(app / "atce.default.toml", "[storage]\nnvram='shipped.nvr'\n");
        check(loadMachineConfig({}, app).nvram == app / "shipped.nvr", "discover shipped default");
        writeFile("atce.default.toml", "[storage]\nnvram='source.nvr'\n");
        check(loadMachineConfig({}, app).nvram == workspace.root / "source.nvr", "discover source default");
        writeFile(app / "atce.toml", "[storage]\nnvram='app.nvr'\n");
        check(loadMachineConfig({}, app).nvram == app / "app.nvr", "discover application configuration");
        writeFile("atce.toml", "[storage]\nnvram='cwd.nvr'\n");
        check(loadMachineConfig({}, app).nvram == workspace.root / "cwd.nvr", "working directory takes precedence");

        // Execute a far jump from FFFFF0h into an option ROM at C8000h.
        std::string bios(16, '\x90');
        bios.replace(0, 5, "\xea\x00\x00\x00\xc8", 5);
        writeFile(app / "bios.bin", bios);
        writeFile(app / "option.bin", std::string_view("\xb8\x34\x12\xf4", 4));
        writeFile(app / "floppy.img", std::string(360 * 1024, '\0'));
        writeFile(app / "machine.toml", R"(
[bios]
path = 'bios.bin'
address = 0x0E0000
[[rom]]
path = 'option.bin'
address = 0x0C8000
[[rom]]
path = 'option.bin'
address = 0x123456
[storage]
floppy0 = 'floppy.img'
nvram = 'future.nvr'
primary_vhd = 'disk0.vhd'
secondary_vhd = 'disk1.vhd'
)");
        const auto config = loadMachineConfig(app / "machine.toml", {});
        Machine machine({}, config);
        auto& bus = *machine.getBus();
        check(bus.peek(0xe0000) == 0xea && bus.peek(0xfffff0) == 0xea && !bus.isRom(0xffff0),
              "configured BIOS base and reset alias");
        check(bus.fdc()->hasDisk(0) && bus.fdc()->isWriteProtected(0), "configured floppy mounted read-only");
        const auto& stored = machine.configuration();
        check(stored.nvram == app / "future.nvr" && stored.primary_vhd == app / "disk0.vhd" &&
              stored.secondary_vhd == app / "disk1.vhd", "retain future device paths");
        check(!fs::exists(stored.nvram) && !fs::exists(stored.primary_vhd) && !fs::exists(stored.secondary_vhd),
              "reserved file paths have no side effects");
        bus.writeMemoryByte(0x123456, 0);
        bus.writeMemoryByte(0x123455, 0x55);
        check(bus.peek(0x123456) == 0xb8 && bus.peek(0x123455) == 0x55, "read-only ROM at byte-granular base");
        machine.resetMachine();
        machine.run();
        machine.run_for(3000);
        check(machine.cpuState().regs[0] == 0x1234 && bus.fdc()->hasDisk(0), "reset retains ROMs and floppy");

        std::string even, odd;
        for (size_t i = 0; i < bios.size(); i += 2) {
            even += bios[i];
            odd += bios[i + 1];
        }
        writeFile(app / "even.bin", even);
        writeFile(app / "odd.bin", odd);
        writeFile(app / "split.toml", "[bios]\neven='even.bin'\nodd='odd.bin'\n");
        const auto split = loadMachineConfig(app / "split.toml", {});
        {
            Machine paired({}, split);
            for (uint32_t i = 0; i < bios.size(); ++i) {
                check(paired.peekPhysical(0xfffff0 + i) == static_cast<uint8_t>(bios[i]) &&
                      paired.peekPhysical(0x0ffff0 + i) == static_cast<uint8_t>(bios[i]), "interleaved BIOS bytes");
            }
        }
        writeFile(app / "odd.bin", "short");
        expectFailure([&]{ Machine rejected({}, split); }, "same number of bytes");

        writeFile(app / "low.bin", std::string_view("\x1a\x2b\x3c", 3));
        writeFile(app / "high.bin", std::string_view("\xa1\xb2", 2));
        writeFile(app / "sockets.toml", R"(
[[rom]]
address = 0xC8000
even = 'low.bin'
[[rom]]
address = 0xC8001
odd = 'high.bin'
[[rom]]
address = 0x123457
even = 'low.bin'
)");
        {
            Machine sockets({}, loadMachineConfig(app / "sockets.toml", {}));
            auto& board = *sockets.getBus();
            board.startAccess(0xc8002, BusStatus::InstructionFetch, 2);
            check(board.ready() && !board.dataBus().bhe_n &&
                  board.readTransfer(0xc8002, 2, BusStatus::InstructionFetch) == 0xb22b,
                  "opposite ROM sockets serve one native word fetch");
            check(board.peek(0xc8004) == 0x3c && board.peek(0xc8005) == 0xff,
                  "shorter odd ROM ends independently on open bus");
            board.startAccess(0xc8004, BusStatus::MemoryRead, 2);
            check(board.ready() && board.readTransfer(0xc8004, 2, BusStatus::MemoryRead) == 0xff3c,
                  "one populated AT socket still responds in one native word cycle");
            board.startAccess(0x123458, BusStatus::MemoryWrite, 2);
            board.writeTransfer(0x123458, 0x6789, 2, BusStatus::MemoryWrite);
            check(board.peek(0x123457) == 0 && board.peek(0x123458) == 0x1a && board.peek(0x123459) == 0x67,
                  "word writes protect only the populated ROM lane");
            expectFailure([&] { board.memory().mountRomChips(0xc8004, {{{0x42}, {0x99}}}); }, "overlaps");
            check(board.peek(0xc8005) == 0xff, "rejected mapping leaves both sockets intact");
            board.memory().mountRomChips(0xc9000, {{{}, {0x42}}});
            expectFailure([&] { board.memory().mountRomChips(0xc9000, {{{0xa5}, {0x55}}}); }, "overlaps");
            check(!board.isRom(0xc9000) && board.peek(0xc9001) == 0x42, "second socket collision rolls back first");
            expectFailure([&] { board.memory().mountRomChips(0xffffff, {{{1}, {}}}); }, "24-bit ROM range");
            board.writeMemoryByte(0x204, 0x38);
            board.writeMemoryByte(0x205, 0xc2);
            const auto dump = board.memory().conventionalRamImage();
            check(dump[0x204] == 0x38 && dump[0x205] == 0xc2, "RAM dump preserves physical byte order");
            std::vector<uint8_t> odd_length(17);
            for (unsigned i = 0; i < odd_length.size(); ++i) { odd_length[i] = uint8_t(i + 1); }
            board.loadBios(odd_length, 0xe0000);
            for (unsigned i = 0; i < odd_length.size(); ++i) {
                check(board.peek(0xe0000 + i) == i + 1 && board.peek(0xffffef + i) == i + 1,
                      "linear BIOS keeps byte order across opposite-parity aliases");
            }
        }

        auto bad = config;
        bad.roms[1].address = 0xc8002;
        expectFailure([&]{ Machine rejected({}, bad); }, "overlaps ROM");
        bad.roms[1].address = 0xfffffe;
        expectFailure([&]{ Machine rejected({}, bad); }, "24-bit ROM range");
        bad.roms[1].address = 0xe0000;
        expectFailure([&]{ Machine rejected({}, bad); }, "overlaps the BIOS");
        writeFile("bad.toml", "[[rom]]\npath = 'missing-address'\n");
        expectFailure([&]{ loadMachineConfig("bad.toml", {}); }, "requires an address");
        writeFile("bad.toml", "[bios]\naddress = -1\n");
        expectFailure([&]{ loadMachineConfig("bad.toml", {}); }, "0xFFFFFF");
        writeFile("bad.toml", "[bios]\neven='one.bin'\n");
        expectFailure([&]{ loadMachineConfig("bad.toml", {}); }, "both bios.even and bios.odd");
        writeFile("bad.toml", "[storage]\nfloppy0 = false\n");
        expectFailure([&]{ loadMachineConfig("bad.toml", {}); }, "floppy0");
        writeFile("bad.toml", "[storage]\nsecond_vhd = 'typo'\n");
        expectFailure([&]{ loadMachineConfig("bad.toml", {}); }, "unknown key");
        writeFile("bad.toml", "[storage\n");
        expectFailure([&]{ loadMachineConfig("bad.toml", {}); }, "bad.toml:1:");
        expectFailure([&]{ loadMachineConfig("absent.toml", app); }, "cannot open configuration file");
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
