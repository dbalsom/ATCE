// SPDX-License-Identifier: MIT
// Copyright (C) 2026-2027 Daniel Balsom
#pragma once

#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <vector>

// A0 selects a memory bank.
// A23..A1 select the same word in each bank.
class Memory {
public:
    using Chips = std::array<std::vector<uint8_t>, 2>; // even (D7..0), odd (D15..8)
    static constexpr uint32_t kAddressSpace = 1u << 24;
    static constexpr uint32_t kConventionalSize = 0xb8000;
    static constexpr uint32_t kExtendedEnd = 0xff0000;

    Memory();
    void clearRam();

    static bool isRam(const uint32_t a) {
        return a < kConventionalSize || (a >= 0x100000 && a < kExtendedEnd);
    }

    uint8_t readRam(const uint32_t a) const {
        return ram_[a & 1][a >> 1];
    }

    void writeRam(const uint32_t a, const uint8_t value) {
        ram_[a & 1][a >> 1] = value;
    }

    std::vector<uint8_t> conventionalRamImage() const;

    void loadBios(std::span<const uint8_t> image, std::optional<uint32_t> base = {});
    void loadBiosChips(Chips chips, std::optional<uint32_t> base = {});
    [[nodiscard]] std::optional<uint32_t> biosCrc32() const { return bios_crc32_; }
    void mountRom(uint32_t base, std::span<const uint8_t> image);
    void mountRomChips(uint32_t base, Chips chips);

    const uint8_t* romByte(const uint32_t address) const {
        const auto* mapping = findRom(address);
        return mapping ? &(*mapping->chip)[(address >> 1) - mapping->first_word] : nullptr;
    }

    bool isNativeRom(const uint32_t address) const {
        const auto* mapping = findRom(address);
        return mapping && mapping->kind != RomKind::Isa;
    }

private:
    enum class RomKind { Bios, Native, Isa };
    struct RomMapping {
        uint32_t first_word;
        std::shared_ptr<const std::vector<uint8_t>> chip;
        RomKind kind;
    };
    using RomBanks = std::array<std::vector<RomMapping>, 2>;
    Chips ram_;
    RomBanks roms_;
    std::optional<uint32_t> bios_crc32_;

    const RomMapping* findRom(const uint32_t address) const {
        const uint32_t word = address >> 1;
        for (const auto& mapping : roms_[address & 1]) {
            if (word - mapping.first_word < mapping.chip->size()) { return &mapping; }
        }
        return nullptr;
    }

    void installBios(uint32_t size, Chips chips, std::optional<uint32_t> base);
    void install(uint32_t base, Chips chips, RomKind kind, std::optional<uint32_t> mirror = {});
};
