// SPDX-License-Identifier: MIT
// Copyright (C) 2026-2027 Daniel Balsom
#pragma once

#include "../src/core/HardDisk.h"
#include "../src/core/TemporaryFilePath.h"
#include <algorithm>
#include <fstream>
#include <stdexcept>
#include <vector>

inline void diskRequire(bool value, const char* message) {
    if (!value) {
        throw std::runtime_error(message);
    }
}

struct TestVhd {
    xtce::TemporaryFilePath temporary{std::filesystem::temp_directory_path() / "atce-ide-test.vhd"};
    std::filesystem::path path = temporary.path();
    static constexpr uint32_t kSectors = 16 * 4 * 17;

    explicit TestVhd(uint32_t disk_type = 2) {
        std::vector<uint8_t> bytes(kSectors * 512 + 512);
        for (uint32_t i = 0; i < kSectors * 512; ++i) {
            bytes[i] = static_cast<uint8_t>((i / 512) ^ i);
        }
        auto* footer = bytes.data() + kSectors * 512;
        std::copy_n("conectix", 8, footer);

        const auto write_big_endian = [&](unsigned offset, unsigned count, uint64_t value) {
            while (count) {
                --count;
                footer[offset + count] = static_cast<uint8_t>(value);
                value >>= 8;
            }
        };

        write_big_endian(8, 4, 2); // Features
        write_big_endian(12, 4, 0x00010000); // Version
        write_big_endian(16, 8, UINT64_MAX); // Data offset
        write_big_endian(40, 8, kSectors * 512); // Original size
        write_big_endian(48, 8, kSectors * 512); // Current size
        write_big_endian(56, 2, 16); // Cylinders
        footer[58] = 4; // Heads
        footer[59] = 17; // Sectors per track
        write_big_endian(60, 4, disk_type);

        uint32_t sum = 0;
        for (unsigned i = 0; i < 512; ++i) {
            sum += footer[i];
        }
        write_big_endian(64, 4, ~sum);
        std::ofstream out(path, std::ios::binary);
        out.write(reinterpret_cast<const char*>(bytes.data()), bytes.size());

        diskRequire(static_cast<bool>(out), "create temporary VHD");
    }

    void readOnly(bool value) {
        using P = std::filesystem::perms;
        std::filesystem::permissions(path, P::owner_write | P::group_write | P::others_write,
            value ? std::filesystem::perm_options::remove : std::filesystem::perm_options::add);
    }

    ~TestVhd() {
        std::error_code ec;
        std::filesystem::permissions(path, std::filesystem::perms::owner_write, std::filesystem::perm_options::add, ec);
    }
};
