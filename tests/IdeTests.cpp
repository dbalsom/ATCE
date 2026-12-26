// SPDX-License-Identifier: MIT
// Copyright (C) 2026-2027 Daniel Balsom
#include "Machine.h"
#include "HardDiskTestImage.h"

namespace {
uint16_t input(Bus& bus, uint16_t port, unsigned width = 1) {
    bus.startAccess(port, BusStatus::IoRead, width);
    while (!bus.ready()) { bus.tick(); }
    return bus.readTransfer(port, width, BusStatus::IoRead);
}

void output(Bus& bus, uint16_t port, uint16_t value, unsigned width = 1) {
    bus.startAccess(port, BusStatus::IoWrite, width);
    bus.driveWriteData(value);
    while (!bus.ready()) { bus.tick(); }
    bus.writeTransfer(port, value, width, BusStatus::IoWrite);
}

void selectSector(Bus& bus, unsigned device, uint8_t command) {
    output(bus, 0x1f6, 0xe0 | (device << 4));
    output(bus, 0x1f2, 1);
    output(bus, 0x1f3, 2);
    output(bus, 0x1f4, 0);
    output(bus, 0x1f5, 0);
    output(bus, 0x1f7, command);
    bus.tick();
}
}

int main(int argc, char** argv) {
    diskRequire(argc == 2, "expected the default ATCE configuration path");
    {
        // Load just the shipped ROM mappings, without requiring a system BIOS or VHD.
        MachineConfig config;
        config.roms = loadMachineConfig(argv[1], {}).roms;
        Machine machine({}, std::move(config));
        auto& bus = *machine.getBus();
        unsigned sum = 0;
        const unsigned length = bus.peek(0xc8002) * 512;
        for (unsigned i = 0; i < length; ++i) { sum += bus.peek(0xc8000 + i); }
        diskRequire(length == 8192 && bus.peek(0xc8000) == 0x55 && bus.peek(0xc8001) == 0xaa &&
                    (sum & 255) == 0, "default configuration maps a valid XUB option ROM");
    }

    TestVhd first;
    TestVhd second;
    first.readOnly(true);
    xtce::TemporaryFilePath config_file(std::filesystem::temp_directory_path() / "ide.toml");
    {
        std::ofstream config(config_file.path());
        const auto directory = config_file.path().parent_path();
        config << "[storage]\ndevice0_vhd = '" << first.path.lexically_relative(directory).generic_string()
               << "'\ndevice1_vhd = '" << second.path.lexically_relative(directory).generic_string() << "'\n";
    }
    {
        Machine machine({}, loadMachineConfig(config_file.path(), {}));
        auto& bus = *machine.getBus();
        diskRequire(!bus.isRom(0xc8000), "mounting a VHD does not install an implicit option ROM");
        for (unsigned i = 1; i < bus.clock().busHz() / 5; ++i) {
            bus.tick();
        }
        diskRequire(bus.ide().readRegister(0x3f6) & 0x80, "ATA is busy for 200 ms after reset");
        bus.tick();
        diskRequire(bus.ide().readRegister(0x3f6) == 0x50, "ATA ready after 200 ms");

        // Legacy BIOS controller diagnostic, without a PIO data phase.
        output(bus, 0x1f6, 0xa0);
        output(bus, 0x1f7, 0x90);
        diskRequire(bus.ide().isBusy(), "diagnostic command enters BSY");
        bus.tick();
        diskRequire(input(bus, 0x3f6) == 0x50 && bus.ide().interruptPending(),
                    "diagnostics complete ready with no ERR or DRQ and raise IRQ");
        diskRequire(input(bus, 0x1f1) == 0x01, "diagnostics report a successful test");
        diskRequire(input(bus, 0x1f7) == 0x50 && !bus.ide().interruptPending(),
                    "diagnostic IRQ is acknowledged by status read");

        // Switch to device 1 while device 0 runs VERIFY.
        output(bus, 0x1f6, 0xe0);
        output(bus, 0x1f2, 3);
        output(bus, 0x1f7, 0x40);
        bus.ide().writeRegister(0x1f6, 0xf0);
        for (unsigned sector = 0; sector < 3; ++sector) {
            diskRequire(bus.ide().isBusy(), "VERIFY stays busy until its last sector");
            bus.tick();
        }
        diskRequire(!bus.ide().isBusy() && !bus.ide().interruptPending(), "idle drive hides its peer's IRQ");
        bus.ide().writeRegister(0x1f6, 0xe0);
        bus.tick();
        diskRequire(bus.ide().interruptPending() && input(bus, 0x1f7) == 0x50, "idle clocks preserve VERIFY completion");

        selectSector(bus, 1, 0xec);
        diskRequire(input(bus, 0x3f6) == 0x58 && bus.ide().interruptPending(), "alternate status preserves IRQ14");
        diskRequire(input(bus, 0x1f7) == 0x58 && !bus.ide().interruptPending(), "status acknowledges IRQ14");
        diskRequire(input(bus, 0x1f0, 2) == 0x40 && input(bus, 0x1f0, 2) == 16, "IDENTIFY returns native words");
        for (unsigned i = 2; i < 256; ++i) { input(bus, 0x1f0, 2); }

        selectSector(bus, 1, 0x30);
        for (unsigned i = 0; i < 256; ++i) { output(bus, 0x1f0, 0xa500 + i, 2); }
        bus.tick();
        diskRequire(input(bus, 0x1f7) == 0x50, "sector write completes");
        selectSector(bus, 0, 0x20);
        diskRequire(input(bus, 0x1f0, 2) == 0x0302, "device 0 retains its original sector");
        output(bus, 0x3f6, 4);
        diskRequire((input(bus, 0x3f6) & 0x80) != 0, "software reset interrupts the data phase");
        output(bus, 0x3f6, 0);
        for (unsigned i = 0; i < bus.clock().busHz() / 5; ++i) {
            bus.tick();
        }
        selectSector(bus, 0, 0x30);
        diskRequire((input(bus, 0x1f7) & 9) == 1, "write to read-only VHD is rejected before DRQ");
        diskRequire(input(bus, 0x1f1) == 0x04, "read-only write reports ABRT");

        output(bus, 0x1f4, 0xff);
        output(bus, 0x1f7, 0x20);
        bus.tick();
        diskRequire(input(bus, 0x1f7) == 0x51 && input(bus, 0x1f1) == 0x10, "out-of-range LBA reports IDNF");
        diskRequire((input(bus, 0x3f7) & 0x80) != 0, "diskette change status remains on port 3F7h");
    }

    std::string error;
    auto disk = VhdImage::open(second.path, error);

    std::array<uint8_t, 512> data{};
    diskRequire(disk && disk->readSector(2, data) == DiskError::None, "reopen device 1");
    for (unsigned i = 0; i < 256; ++i) {
        diskRequire(data[2 * i] == i && data[2 * i + 1] == 0xa5, "every PIO word persists in little-endian order");
    }
    diskRequire(disk->writeSector(TestVhd::kSectors, data) == DiskError::Address,
                "sector writes stop before the footer");
    disk.reset();
    {
        std::fstream image(second.path, std::ios::binary | std::ios::in | std::ios::out);
        image.seekp(-1, std::ios::end);
        image.put(1);
    }
    diskRequire(!VhdImage::open(second.path, error), "invalid VHD checksum prevents mounting");

    TestVhd dynamic(3);
    diskRequire(!VhdImage::open(dynamic.path, error), "dynamic VHD type is rejected even with a valid checksum");
}
