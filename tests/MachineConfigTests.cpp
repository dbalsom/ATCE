// SPDX-License-Identifier: MIT
// Copyright (C) 2026-2027 Daniel Balsom
#include "Machine.h"
#include "TemporaryFilePath.h"
#include <chrono>
#include <fstream>
#include <iostream>
#include <memory>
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

void checkTemporaryFilePaths(const fs::path& root) {
    const auto destination = root / "snapshot";
    writeFile(destination, "original");
    fs::path firstDirectory;
    fs::path secondDirectory;

    {
        const xtce::TemporaryFilePath first(destination);
        const xtce::TemporaryFilePath second(destination);
        firstDirectory = first.path().parent_path();
        secondDirectory = second.path().parent_path();
        check(firstDirectory != secondDirectory, "overlapping reservations use separate directories");
        writeFile(first.path(), "first");
        writeFile(second.path(), "second");
    }

    check(!fs::exists(firstDirectory) && !fs::exists(secondDirectory), "discard abandoned temporary files");
    check(fs::file_size(destination) == 8, "abandoning a save preserves the destination");

    writeFile(firstDirectory, "occupied");
    {
        const xtce::TemporaryFilePath retry(destination);
        writeFile(retry.path(), "new");
        fs::rename(retry.path(), destination);
    }
    check(fs::file_size(firstDirectory) == 8, "preserve the file occupying the first candidate");
    check(fs::file_size(destination) == 3, "replace the destination after a collision");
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

void checkFloppySave(Machine& machine) {
    auto& fdc = *machine.getBus()->fdc();
    const fs::path path = "replacement.img";
    std::string bytes(1440 * 1024, '\0');

    writeFile(path, bytes);
    machine.mountFloppy(1, path);

    fdc.setWriteProtected(1, false);
    fdc.writeIO(PORT_DOR, 0x2d); // Drive B, motor on, DMA enabled.

    for (uint8_t byte : {0x45, 1, 0, 0, 1, 2, 1, 0x1b, 0xff}) {
        fdc.writeIO(PORT_DATA, byte);
    }

    check(!fdc.diskImage(1).dirty, "a write command alone leaves the disk clean");

    fdc.dmaDeviceWrite(0);
    check(fdc.diskImage(1).dirty && !fdc.diskImage(0).dirty, "even an identical write marks only B dirty");

    fdc.dmaDeviceWrite(0x42);
    fdc.dmaDeviceEOP();
    machine.resetMachine();
    check(std::ifstream(path, std::ios::binary).seekg(1).get() == 0, "guest writes stay in memory until saved");

    fs::rename(path, "moved.img");
    expectFailure([&] { machine.saveFloppy(1); }, "Cannot find floppy image");
    check(fdc.diskImage(1).dirty, "a failed save keeps the disk dirty");

    fs::rename("moved.img", path);
    machine.saveFloppy(1);
    bytes[1] = 0x42;
    std::string saved(bytes.size(), '\0');
    std::ifstream file(path, std::ios::binary);
    file.read(saved.data(), static_cast<std::streamsize>(saved.size()));
    check(file && saved == bytes && file.peek() == std::ifstream::traits_type::eof(),
          "save the full image back to the replacement file");

    check(!fdc.diskImage(1).dirty, "a successful save clears the dirty flag");
}
} // namespace

int main() {
    try {
        Workspace workspace;
        checkTemporaryFilePaths(workspace.root);
        const fs::path app = workspace.root / "app";
        check(loadMachineConfig({}, app).floppy[0].empty(), "defaults without any TOML");
        check(loadMachineConfig({}, app).at_crystal == AtCrystal::MHz16, "8 MHz AT by default");
        for (const auto mhz : {12, 16}) {
            writeFile("clock.toml", "[clock]\nat_crystal_mhz = " + std::to_string(mhz));
            auto machine = std::make_unique<Machine>(CpuSelection{}, loadMachineConfig("clock.toml", {}));
            check(machine->cpuHz() == unsigned(mhz) * 500'000, "CPU runs at half the configured AT crystal");
        }
        for (const auto* value : {"0", "6", "8", "14", "20", "268", "12.0", "'16'", "true"}) {
            writeFile("clock.toml", std::string("[clock]\nat_crystal_mhz = ") + value);
            expectFailure([&]{ loadMachineConfig("clock.toml", {}); }, "clock.at_crystal_mhz");
        }

        check(loadMachineConfig({}, app).serial.mouse_port == 1, "mouse defaults to COM2");

        writeFile("mouse.toml", "[serial]\nmouse = 'com1'\nmouse_speed = 1.5\n");
        const auto serial = loadMachineConfig("mouse.toml", {}).serial;
        check(serial.mouse_port == 0 && serial.mouse_speed == 1.5, "configure serial mouse port and speed");

        writeFile("mouse.toml", "[serial]\nmouse = 'none'\n");
        check(!loadMachineConfig("mouse.toml", {}).serial.mouse_port, "disconnect mouse");

        writeFile("mouse.toml", "[serial]\nmouse = 'com3'\n");
        expectFailure([&]{ loadMachineConfig("mouse.toml", {}); }, "serial.mouse");

        for (const auto* value : {"0", "-1", "nan", "inf", "false"}) {
            writeFile("mouse.toml", std::string("[serial]\nmouse_speed = ") + value);
            expectFailure([&]{ loadMachineConfig("mouse.toml", {}); }, "serial.mouse_speed");
        }

        {
            auto machine = std::make_unique<Machine>(CpuSelection{}, loadMachineConfig({}, app));
            auto& bus = *machine->getBus();
            check(!bus.vga().isEga(), "VGA is the default adapter");
            check(bus.peek(0xc0000) == 0x55 && bus.peek(0xc0001) == 0xaa && bus.peek(0xc0002) == 64,
                  "default VGA option ROM header declares a 32 KiB image");
            uint8_t checksum = 0;
            for (uint32_t address = 0xc0000; address < 0xc8000; ++address) {
                checksum += bus.peek(address);
            }
            check(checksum == 0 && bus.isRom(0xc7fff) && !bus.isRom(0xc8000),
                  "VGA option ROM passes POST checksum and leaves space for IDE");
            bus.writeMemoryByte(0xc0000, 0);
            check(bus.peek(0xc0000) == 0x55, "default VGA ROM is read-only");
        }
        writeFile(app / "video.toml", "[video]\nadapter = 'ega'\n");
        {
            auto machine = std::make_unique<Machine>(CpuSelection{}, loadMachineConfig(app / "video.toml", {}));
            check(machine->getBus()->vga().isEga(), "select EGA");
            check(!machine->getBus()->isRom(0xc0000), "EGA does not install the VGA BIOS");
        }
        writeFile("bad.toml", "[video]\nadapter = 'cga'\n");
        expectFailure([&]{ loadMachineConfig("bad.toml", {}); }, "video.adapter");
        writeFile(app / "video.toml", "[[rom]]\naddress = 0xc0000\npath = 'custom.bin'\n");
        writeFile(app / "custom.bin", "custom");
        {
            auto machine = std::make_unique<Machine>(CpuSelection{}, loadMachineConfig(app / "video.toml", {}));
            check(machine->peekPhysical(0xc0000) == 'c' && !machine->getBus()->isRom(0xc0006),
                  "an explicit video ROM mapping replaces the entire bundled ROM");
        }

        writeFile(app / "video.toml", "[video]\nadapter = 'ega'\nega_switches = 0b0011\nrom = 'ega.bin'\n");
        std::string ega_image(0x4000, '\0');
        ega_image.replace(0x3ffd, 3, "\x20\xaa\x55", 3);
        writeFile(app / "ega.bin", ega_image);
        {
            auto ega = std::make_unique<Machine>(CpuSelection{}, loadMachineConfig(app / "video.toml", {}));
            auto& card = ega->getBus()->vga();
            check(card.isEga(), "select EGA with an external ROM");
            check(!(card.readIO(0x3c2) & 0x10), "apply configured EGA switches");
            check(ega->peekPhysical(0xc0000) == 0x55 && ega->peekPhysical(0xc0001) == 0xaa &&
                  ega->peekPhysical(0xc4000) == 0xff, "load a reversed IBM EGA ROM relative to the configuration");
        }
        writeFile(app / "video.toml", "[video]\nadapter = 'vga'\nrom = 'vga.bin'\n");
        std::string vga_image(0x8000, '\0');
        vga_image.replace(0x2000, 3, "\x55\xaa\x30", 3);
        writeFile(app / "vga.bin", vga_image);
        {
            auto vga = std::make_unique<Machine>(CpuSelection{}, loadMachineConfig(app / "video.toml", {}));
            check(!vga->getBus()->vga().isEga(), "select VGA");
            check(vga->peekPhysical(0xc0000) == 0x55 && vga->peekPhysical(0xc0002) == 0x30 &&
                  vga->peekPhysical(0xc6000) == 0xff, "strip leading padding from the IBM VGA image");
        }
        writeFile("bad.toml", "[video]\nadapter = 'unknown'\n");
        expectFailure([&]{ loadMachineConfig("bad.toml", {}); }, "video.adapter");
        for (const auto* value : {"-1", "16", "true"}) {
            writeFile("bad.toml", std::string("[video]\nega_switches = ") + value);
            expectFailure([&]{ loadMachineConfig("bad.toml", {}); }, "video.ega_switches");
        }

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
        writeFile(app / "second.img", std::string(1440 * 1024, '\0'));
        writeFile(app / "machine.toml", R"(
[memory]
conventional_kib = 512
extended_kib = 1024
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
floppy0_type = '360k'
floppy1 = 'second.img'
floppy1_type = '1.44m'
nvram = 'state/at.nvr'
)");
        const auto config = loadMachineConfig(app / "machine.toml", {});
        Machine machine({}, config);
        auto& bus = *machine.getBus();
        bus.writeMemoryByte(0x7ffff, 0x5a);
        bus.writeMemoryByte(0x80000, 0x12);
        const auto ram = bus.memory().conventionalRamImage();
        check(ram.size() == 512 * 1024 && ram.back() == 0x5a && bus.peek(0x80000) == 0xff,
              "512 KiB configuration limits both mapped RAM and the RAM dump");
        bus.startAccess(0x80000, BusStatus::MemoryRead, 2);
        check(!bus.ready(), "an unpopulated address above 512 KiB uses the ISA bus");
        machine.resetMachine();
        check(bus.peek(0x7ffff) == 0 && bus.peek(0x80000) == 0xff, "reset preserves installed RAM size");
        bus.writeMemoryByte(0x100000, 0x81);
        bus.writeMemoryByte(0x1fffff, 0x82);
        bus.writeMemoryByte(0x200000, 0x83);
        check(bus.peek(0x100000) == 0x81 && bus.peek(0x1fffff) == 0x82 && bus.peek(0x200000) == 0xff,
              "1 MiB of extended RAM maps at 1 MiB independently of conventional RAM");
        check(bus.memory().biosCrc32() == 0x3400b7f3, "CRC-32 covers the system BIOS image once");
        check(bus.peek(0xe0000) == 0xea && bus.peek(0xfffff0) == 0xea && !bus.isRom(0xffff0),
              "configured BIOS base and reset alias");
        check(bus.fdc()->hasDisk(0) && bus.fdc()->isWriteProtected(0), "configured floppy mounted read-only");
        check(bus.fdc()->hasDisk(1) && bus.fdc()->isWriteProtected(1), "drive B mounted read-only");
        check(bus.fdc()->driveType(0) == FloppyDriveType::K360 &&
              bus.fdc()->driveType(1) == FloppyDriveType::M1440, "explicit floppy drive types");
        const auto cmos = [&](uint8_t offset) { bus.rtc().select(offset); return bus.rtc().read(); };
        check(cmos(0x10) == 0x14 && (cmos(0x14) & 0xc1) == 0x41, "CMOS advertises both drives");
        unsigned sum = 0;
        for (uint8_t i = 0x10; i <= 0x2d; ++i) { sum += cmos(i); }
        check(sum == (cmos(0x2e) << 8 | cmos(0x2f)), "AT CMOS checksum includes configured floppy drives");
        expectFailure([&]{ machine.mountFloppy(1, app / "floppy.img"); }, "drive B:");
        check(bus.fdc()->isWriteProtected(1), "a failed mount leaves drive B intact");
        const auto& stored = machine.configuration();
        check(stored.nvram == app / "state/at.nvr" && fs::file_size(stored.nvram) == 64,
              "create a 64-byte CMOS image relative to the config");
        check(stored.device_vhd[0].empty() && stored.device_vhd[1].empty(), "IDE devices default to empty");

        bus.startAccess(0x047e, BusStatus::IoWrite);
        bus.write(0xff); // NMI mask and unused address bit set, select CMOS byte 3Fh.
        bus.startAccess(0x047f, BusStatus::IoWrite);
        bus.write(0x56);
        bus.writeMemoryByte(0x123456, 0);
        bus.writeMemoryByte(0x123455, 0x55);

        check(bus.peek(0x123456) == 0xb8 && bus.peek(0x123455) == 0x55, "read-only ROM at byte-granular base");

        machine.resetMachine();
        bus.startAccess(0x70, BusStatus::IoWrite);
        bus.write(0x3f);
        bus.startAccess(0x71, BusStatus::IoRead);

        check(bus.read() == 0x56, "CMOS byte survives motherboard reset");
        {
            Machine reopened({}, config);
            auto& other = *reopened.getBus();
            other.startAccess(0x70, BusStatus::IoWrite);
            other.write(0x3f);
            other.startAccess(0x71, BusStatus::IoRead);
            check(other.read() == 0x56, "configured machine loads saved CMOS");
        }

        writeFile(app / "bad.nvr", "short");

        auto invalid_nvram = config;
        invalid_nvram.nvram = app / "bad.nvr";

        expectFailure([&]{ Machine rejected({}, invalid_nvram); }, "64-byte CMOS image");

        check(fs::file_size(invalid_nvram.nvram) == 5, "preserve a malformed CMOS image");

        // Start at 23:59:58 on February 28 in a raw BCD image written two days ago.
        std::string snapshot(64, '\0');
        snapshot[0] = '\x58';
        snapshot[2] = '\x59';
        snapshot[4] = '\x23';
        snapshot[6] = 4;
        snapshot[7] = '\x28';
        snapshot[8] = 2;
        snapshot[9] = '\x24';
        snapshot[0x0a] = '\x26';
        snapshot[0x0b] = 2;
        snapshot[0x3e] = '\x42';

        const auto saved = app / "offline.nvr";
        writeFile(saved, snapshot);

        fs::last_write_time(saved, fs::file_time_type::clock::now() - std::chrono::hours(48) -
                                   std::chrono::seconds(8));
        {
            RTC reopened;
            reopened.attachBackingFile(saved);
            reopened.select(7);
            check(reopened.read() == 2, "battery clock counts leap day while powered off");
            reopened.select(8);
            check(reopened.read() == 3, "offline calendar crosses into March");
            reopened.select(0x3e);
            check(reopened.read() == 0x42, "offline update preserves configuration RAM");
        }
        std::ifstream saved_clock(saved, std::ios::binary);
        saved_clock.seekg(7);

        check(saved_clock.get() == 2 && saved_clock.get() == 3, "shutdown checkpoints the advanced calendar");

        machine.run();
        machine.run_for(3000);

        check(machine.cpuState().regs[0] == 0x1234 && bus.fdc()->hasDisk(0) && bus.fdc()->hasDisk(1),
              "reset retains ROMs and both floppies");
        checkFloppySave(machine);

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
            check(paired.getBus()->memory().biosCrc32() == bus.memory().biosCrc32(),
                  "split chips and a contiguous BIOS have the same checksum");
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
            const auto startNativeWord = [&](uint32_t address, BusStatus operation) {
                board.startAccess(address, operation, 2);
                check(!board.ready(), "native ROM starts with READY low");
                board.tick();
                check(!board.ready(), "native ROM needs one wait state");
                board.tick();
                check(board.ready(), "native ROM completes on the third bus clock");
            };

            startNativeWord(0xc8002, BusStatus::InstructionFetch);

            check(!board.dataBus().bhe_n &&
                  board.readTransfer(0xc8002, 2, BusStatus::InstructionFetch) == 0xb22b,
                  "opposite ROM sockets serve one native word fetch");

            check(board.peek(0xc8004) == 0x3c && board.peek(0xc8005) == 0xff,
                  "shorter odd ROM ends independently on open bus");

            startNativeWord(0xc8004, BusStatus::MemoryRead);
            check(board.readTransfer(0xc8004, 2, BusStatus::MemoryRead) == 0xff3c,
                  "one populated AT socket still responds in one native word cycle");

            board.startAccess(0x123458, BusStatus::MemoryWrite, 2);
            board.writeTransfer(0x123458, 0x6789, 2, BusStatus::MemoryWrite);

            check(board.peek(0x123457) == 0 && board.peek(0x123458) == 0x1a && board.peek(0x123459) == 0x67,
                  "word writes protect only the populated ROM lane");

            expectFailure([&] { board.memory().mountRomChips(0xc8004, {{{0x42}, {0x99}}}); }, "overlaps");
            check(board.peek(0xc8005) == 0xff, "rejected mapping leaves both sockets intact");

            board.memory().mountRomChips(0xc9000, {{{}, {0x42}}});
            startNativeWord(0xc9000, BusStatus::MemoryRead);
            check(board.readTransfer(0xc9000, 2, BusStatus::MemoryRead) == 0x42ff,
                  "an odd ROM alone also selects a native word cycle");

            expectFailure([&] { board.memory().mountRomChips(0xc9000, {{{0xa5}, {0x55}}}); }, "overlaps");
            check(!board.isRom(0xc9000) && board.peek(0xc9001) == 0x42, "second socket collision rolls back first");
            expectFailure([&] { board.memory().mountRomChips(0xffffff, {{{1}, {}}}); }, "24-bit ROM range");

            board.writeMemoryByte(0x204, 0x38);
            board.writeMemoryByte(0x205, 0xc2);

            const auto dump = board.memory().conventionalRamImage();
            check(dump.size() == 0xa0000, "omitting the memory setting installs 640 KiB");
            board.writeMemoryByte(0xfdffff, 0x5a);
            board.writeMemoryByte(0xfe0000, 0xa5);
            check(board.peek(0xfdffff) == 0x5a && board.peek(0xfe0000) == 0xff,
                  "default extended RAM ends below the system ROM reservation");
            check(dump[0x204] == 0x38 && dump[0x205] == 0xc2, "RAM dump preserves physical byte order");

            std::vector<uint8_t> odd_length(17);
            for (unsigned i = 0; i < odd_length.size(); ++i) {
                odd_length[i] = uint8_t(i + 1);
            }

            board.loadBios(odd_length, 0xe0000);

            for (unsigned i = 0; i < odd_length.size(); ++i) {
                check(board.peek(0xe0000 + i) == i + 1 && board.peek(0xffffef + i) == i + 1,
                      "linear BIOS keeps byte order across opposite-parity aliases");
            }
        }

        writeFile("no-extended.toml", "[memory]\nextended_kib = 0\n");
        {
            Machine base_only({}, loadMachineConfig("no-extended.toml", {}));
            auto& board = *base_only.getBus();
            board.writeMemoryByte(0x100000, 0x5a);
            check(board.peek(0x100000) == 0xff && board.peek(0x9ffff) == 0,
                  "disabling extended RAM keeps the default conventional RAM");
        }

        auto bad = config;
        for (const auto value : {"641", "-1", "512.5", "'512'"}) {
            writeFile("bad.toml", std::string("[memory]\nconventional_kib = ") + value);
            expectFailure([&]{ loadMachineConfig("bad.toml", {}); }, "memory.conventional_kib");
        }

        for (const auto value : {"15233", "-1", "1024.5", "'1024'"}) {
            writeFile("bad.toml", std::string("[memory]\nextended_kib = ") + value);
            expectFailure([&]{ loadMachineConfig("bad.toml", {}); }, "memory.extended_kib");
        }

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
        writeFile("bad.toml", "[storage]\nfloppy1_type = '2.88m'\n");
        expectFailure([&]{ loadMachineConfig("bad.toml", {}); }, "floppy1_type");
        writeFile("floppies.toml", "[storage]\nfloppy0_type = '720k'\nfloppy1_type = 'none'\n");
        {
            Machine single({}, loadMachineConfig("floppies.toml", {}));
            auto& rtc = single.getBus()->rtc();
            rtc.select(0x10);
            check(rtc.read() == 0x30, "one 720 KB drive in CMOS");
            expectFailure([&]{ single.mountFloppy(1, app / "second.img"); }, "disabled");
        }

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
