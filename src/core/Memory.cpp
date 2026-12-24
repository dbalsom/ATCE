// SPDX-License-Identifier: MIT
// Copyright (C) 2026-2027 Daniel Balsom
#include "Memory.h"
#include <algorithm>
#include <format>
#include <stdexcept>

namespace {

// Index zero starts at the first byte of a contiguous image, regardless of
// its eventual physical base. Each socket then advances once every two bytes.
Memory::Chips splitImage(const std::span<const uint8_t> image) {
    Memory::Chips chips;

    for (unsigned i = 0; i < 2; ++i) {
        chips[i].reserve((image.size() + 1 - i) / 2);
        for (size_t p = i; p < image.size(); p += 2) {
            chips[i].push_back(image[p]);
        }
    }

    return chips;
}

} // namespace

Memory::Memory(const uint32_t conventional_kib, const uint32_t extended_kib)
    : conventional_bytes_(conventional_kib * 1024u), extended_end_(kExtendedBase + extended_kib * 1024u) {
    if (conventional_kib > kMaxConventionalKiB) {
        throw std::invalid_argument("conventional RAM cannot extend above 0xA0000");
    }

    if (extended_kib > kMaxExtendedKiB) {
        throw std::invalid_argument("extended RAM cannot extend into the ROM region at 0xFE0000");
    }

    const uint32_t ram_end = extended_kib == 0 ? conventional_bytes_ : extended_end_;
    for (auto& lane : ram_) {
        lane.resize(ram_end / 2);
    }
    updateDirectRam();
}

void Memory::updateDirectRam() {
    for (uint32_t i = 0; i < direct_ram_.size(); ++i) {
        const uint32_t base = i << 16;
        direct_ram_[i] = isRam(base) && isRam(base | 0xffff);
    }

    // Any overlap, even a single chip, needs normal per-lane decoding.
    for (const auto& bank : roms_) {
        for (const auto& mapping : bank) {
            // Chip indices count words, so each range contains 2^15 entries.
            const auto last = mapping.first_word + mapping.chip->size() - 1;
            for (auto i = mapping.first_word >> 15; i <= (last >> 15); ++i) {
                direct_ram_[i] = false;
            }
        }
    }
}

void Memory::clearRam() {
    for (auto& lane : ram_) {
        std::ranges::fill(lane, 0);
    }
}

std::vector<uint8_t> Memory::conventionalRamImage() const {
    std::vector<uint8_t> bytes(conventional_bytes_);

    for (uint32_t a = 0; a < conventional_bytes_; ++a) {
        bytes[a] = readRam(a);
    }

    return bytes;
}

void Memory::loadBios(std::span<const uint8_t> image, std::optional<uint32_t> base) {
    if (image.size() < 16 || image.size() > 65536) {
        throw std::invalid_argument("286 BIOS must contain 16 to 65536 bytes including the reset vector");
    }

    installBios(static_cast<uint32_t>(image.size()), splitImage(image), base);
}

void Memory::loadBiosChips(Chips chips, const std::optional<uint32_t> base) {
    const auto size = chips[0].size();

    if (size != chips[1].size()) {
        throw std::invalid_argument("bios.even and bios.odd must contain the same number of bytes");
    }

    if (size < 8 || size > 32768 || (base.value_or(0) & 1)) {
        throw std::invalid_argument("split BIOS requires an even base and 8 to 32768 bytes per chip");
    }

    installBios(static_cast<uint32_t>(size * 2), std::move(chips), base);
}

void Memory::installBios(const uint32_t size, Chips chips, const std::optional<uint32_t> base) {
    // CRC-32/ISO-HDLC over the BIOS bytes in CPU address order, counting the reset alias only once.
    constexpr uint32_t reflectedPolynomial = 0xedb88320;
    uint32_t crc = 0xffffffff;
    for (uint32_t i = 0; i < size; ++i) {
        crc ^= chips[i & 1][i >> 1];
        for (unsigned bit = 0; bit < 8; ++bit) {
            crc = (crc & 1) ? (crc >> 1) ^ reflectedPolynomial : crc >> 1;
        }
    }

    install(base.value_or(0x100000 - size), std::move(chips), RomKind::Bios, kAddressSpace - size);
    bios_crc32_ = ~crc;
}

void Memory::mountRom(uint32_t base, const std::span<const uint8_t> image) {
    if (image.empty() || base >= kAddressSpace || image.size() > kAddressSpace - base) {
        throw std::invalid_argument(std::format("invalid 24-bit ROM range at {:#08x} ({} bytes)", base, image.size()));
    }
    install(base, splitImage(image), RomKind::Isa);
}

void Memory::mountRomChips(const uint32_t base, Chips chips) {
    if (chips[0].empty() && chips[1].empty()) { throw std::invalid_argument("empty ROM chip mapping"); }
    // Convert physical lane order to offsets from the supplied byte address.
    if (base & 1) { std::swap(chips[0], chips[1]); }
    install(base, std::move(chips), RomKind::Native);
}

void Memory::install(const uint32_t base, Chips chips, const RomKind kind, const std::optional<uint32_t> mirror) {
    if (base >= kAddressSpace) { throw std::invalid_argument("invalid 24-bit ROM range"); }

    // Validate both sockets and any reset alias before replacing the live map.
    RomBanks next = roms_;
    if (kind == RomKind::Bios) {
        for (auto& bank : next) {
            std::erase_if(bank, [](const auto& mapping) { return mapping.kind == RomKind::Bios; });
        }
    }
    for (unsigned offset = 0; offset < 2; ++offset) {
        if (chips[offset].empty()) { continue; }
        const auto chip = std::make_shared<const std::vector<uint8_t>>(std::move(chips[offset]));
        const auto map = [&](uint32_t first_byte) {
            if (first_byte >= kAddressSpace || chip->size() > 1u + (kAddressSpace - 1u - first_byte) / 2) {
                throw std::invalid_argument(std::format("invalid 24-bit ROM range at {:#08x}", first_byte));
            }
            const uint32_t word = first_byte >> 1;
            auto& bank = next[first_byte & 1];
            for (const auto& other : bank) {
                if (word < other.first_word + other.chip->size() && other.first_word < word + chip->size()) {
                    throw std::invalid_argument(std::format("ROM at {:#08x} overlaps {} on the {} lane",
                        first_byte, other.kind == RomKind::Bios ? "the BIOS" : "ROM", (first_byte & 1) ? "odd" : "even"));
                }
            }
            bank.push_back({word, chip, kind});
        };
        map(base + offset);
        if (mirror && *mirror != base) { map(*mirror + offset); }
    }
    roms_.swap(next);
    updateDirectRam();
}
