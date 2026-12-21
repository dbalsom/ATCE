// SPDX-License-Identifier: MIT
// Copyright (C) 2026-2027 Daniel Balsom
#include "MachineConfig.h"
#include "../third_party/tomlplusplus/toml.hpp"
#include <algorithm>
#include <cmath>
#include <format>
#include <fstream>
#include <stdexcept>

namespace fs = std::filesystem;

namespace {

const toml::table& asTable(const toml::node& node, std::string_view section,
                           const std::initializer_list<std::string_view> allowed) {

    const auto* table = node.as_table();

    if (!table) { throw std::runtime_error(std::format("{} must be a table", section)); }

    for (const auto& [key, value] : *table) {
        if (std::find(allowed.begin(), allowed.end(), key.str()) == allowed.end()) {
            throw std::runtime_error(std::format("unknown key '{}' in {}", key.str(), section));
        }
    }

    return *table;
}

fs::path readPath(const toml::table& table, std::string_view key, const fs::path& directory) {
    const auto* node = table.get(key);
    if (!node) { return {}; }
    const auto* value = node->as_string();

    if (!value || value->get().empty() || value->get().find('\0') != std::string::npos) {
        throw std::runtime_error(std::format("{} must be a nonempty file path", key));
    }

    return (directory / pathFromUtf8(value->get())).lexically_normal();
}

std::optional<uint32_t> readAddress(const toml::table& table) {
    const auto* node = table.get("address");
    if (!node) { return std::nullopt; }
    const auto* address = node->as_integer();

    if (!address || address->get() < 0 || address->get() > 0xffffff) {
        throw std::runtime_error("address must be an integer in the range 0x000000..0xFFFFFF");
    }

    return static_cast<uint32_t>(address->get());
}

void readRamSize(const toml::table& table, std::string_view key, uint32_t max_kib, uint32_t& size_kib) {
    const auto* node = table.get(key);
    if (!node) {
        return;
    }

    const auto* value = node->as_integer();
    if (!value || value->get() < 0 || value->get() > max_kib) {
        throw std::runtime_error(std::format("memory.{} must be an integer from 0 to {}", key, max_kib));
    }
    size_kib = static_cast<uint32_t>(value->get());
}

MachineConfig readConfig(const fs::path& file) {
    std::ifstream input(file, std::ios::binary);
    if (!input) { throw std::runtime_error("cannot open configuration file"); }
    const auto root = toml::parse(input);
    asTable(root, "configuration", {"clock", "bios", "rom", "storage", "memory", "video", "serial"});

    MachineConfig config;
    const auto directory = file.parent_path();

    if (const auto* node = root.get("clock")) {
        const auto& table = asTable(*node, "clock", {"at_crystal_mhz"});
        if (const auto* crystal = table.get("at_crystal_mhz")) {
            const auto* value = crystal->as_integer();
            if (!value || (value->get() != 12 && value->get() != 16)) {
                throw std::runtime_error("clock.at_crystal_mhz must be the integer 12 or 16");
            }
            config.at_crystal = static_cast<AtCrystal>(value->get());
        }
    }

    if (const auto* node = root.get("serial")) {
        const auto& table = asTable(*node, "serial", {"mouse", "mouse_speed"});

        if (const auto* mouse = table.get("mouse")) {
            const auto name = mouse->value<std::string_view>();

            if (name == "com1") {
                config.serial.mouse_port = 0;
            } else if (name == "com2") {
                config.serial.mouse_port = 1;
            } else if (name == "none") {
                config.serial.mouse_port.reset();
            } else {
                throw std::runtime_error("serial.mouse must be 'com1', 'com2' or 'none'");
            }
        }

        if (const auto* speed = table.get("mouse_speed")) {
            const auto value = speed->value<double>();

            if (!speed->is_number() || !value || !std::isfinite(*value) || *value < 0.01) {
                throw std::runtime_error("serial.mouse_speed must be a finite number of at least 0.01");
            }

            config.serial.mouse_speed = *value;
        }
    }

    if (const auto* node = root.get("video")) {
        const auto& table = asTable(*node, "video", {"adapter", "ega_switches", "rom"});
        config.video_rom = readPath(table, "rom", directory);

        if (const auto* adapter = table.get("adapter")) {
            const auto name = adapter->value<std::string_view>();
            if (name == "ega") {
                config.video.adapter = VideoAdapter::EGA;
            } else if (name == "vga") {
                config.video.adapter = VideoAdapter::VGA;
            } else {
                throw std::runtime_error("video.adapter must be 'ega' or 'vga'");
            }
        }

        if (const auto* switches = table.get("ega_switches")) {
            const auto* value = switches->as_integer();
            if (!value || value->get() < 0 || value->get() > 15) {
                throw std::runtime_error("video.ega_switches must be an integer from 0 to 15");
            }
            config.video.ega_switches = static_cast<uint8_t>(value->get());
        }
    }

    if (const auto* node = root.get("memory")) {
        const auto& table = asTable(*node, "memory", {"conventional_kib", "extended_kib"});
        readRamSize(table, "conventional_kib", Memory::kMaxConventionalKiB, config.conventional_kib);
        readRamSize(table, "extended_kib", Memory::kMaxExtendedKiB, config.extended_kib);
    }

    if (const auto* node = root.get("bios")) {
        const auto& table = asTable(*node, "bios", {"path", "even", "odd", "address"});
        config.bios = readPath(table, "path", directory);
        config.bios_even = readPath(table, "even", directory);
        config.bios_odd = readPath(table, "odd", directory);

        if (config.bios_even.empty() != config.bios_odd.empty()) {
            throw std::runtime_error("split BIOS requires both bios.even and bios.odd");
        }

        if (!config.bios.empty() && !config.bios_even.empty()) {
            throw std::runtime_error("choose either bios.path or the bios.even and bios.odd pair");
        }
        config.bios_address = readAddress(table);
    }

    if (const auto* node = root.get("rom")) {
        const auto* list = node->as_array();
        if (!list) {
            throw std::runtime_error("use [[rom]] for each ROM mapping");
        }

        for (const auto& item : *list) {
            const auto& table = asTable(item, "rom", {"path", "address", "even", "odd"});
            const auto address = readAddress(table);
            auto path = readPath(table, "path", directory);
            auto even = readPath(table, "even", directory);
            auto odd = readPath(table, "odd", directory);

            if (!address) {
                throw std::runtime_error("each [[rom]] requires an address");
            }

            if (path.empty() && even.empty() && odd.empty()) {
                throw std::runtime_error("each [[rom]] requires a path, even chip, or odd chip");
            }

            if (!path.empty() && (!even.empty() || !odd.empty())) {
                throw std::runtime_error("choose either rom.path or individual rom.even and rom.odd chips");
            }
            config.roms.push_back({std::move(path), *address, std::move(even), std::move(odd)});
        }
    }

    if (const auto* node = root.get("storage")) {
        const auto& table = asTable(*node, "storage", {"floppy0", "floppy1", "floppy0_type", "floppy1_type",
                                                      "nvram", "device0_vhd", "device1_vhd"});
        for (size_t i = 0; i < config.floppy.size(); ++i) {
            const auto key = std::format("floppy{}", i);
            config.floppy[i] = readPath(table, key, directory);
            if (const auto* type = table.get(key + "_type")) {
                const auto name = type->value<std::string_view>();
                if (name == "360k") { config.floppy_types[i] = FloppyDriveType::K360; }
                else if (name == "1.2m") { config.floppy_types[i] = FloppyDriveType::M1200; }
                else if (name == "720k") { config.floppy_types[i] = FloppyDriveType::K720; }
                else if (name == "1.44m") { config.floppy_types[i] = FloppyDriveType::M1440; }
                else if (name == "none") { config.floppy_types[i] = FloppyDriveType::None; }
                else {
                    throw std::runtime_error(std::format(
                        "storage.{}_type must be '360k', '1.2m', '720k', '1.44m' or 'none'", key));
                }
            }
        }
        config.nvram = readPath(table, "nvram", directory);
        config.device_vhd[0] = readPath(table, "device0_vhd", directory);
        config.device_vhd[1] = readPath(table, "device1_vhd", directory);
    }

    return config;
}
} // namespace

MachineConfig loadMachineConfig(const fs::path& file, const fs::path& app_directory) {
    auto path = file;
    if (path.empty()) {
        for (const char* name : {"atce.toml", "atce.default.toml"}) {
            if (fs::exists(name)) { path = name; break; }
            if (!app_directory.empty() && fs::exists(app_directory / name)) {
                path = app_directory / name;
                break;
            }
        }
        if (path.empty()) { return {}; }
    }

    path = fs::absolute(path);
    const auto name = path.u8string();
    const std::string label(name.begin(), name.end());

    try {
        return readConfig(path);
    } catch (const toml::parse_error& error) {
        const auto pos = error.source().begin;
        throw std::runtime_error(std::format("{}:{}:{}: {}", label, pos.line, pos.column, error.description()));
    } catch (const std::runtime_error& error) {
        throw std::runtime_error(label + ": " + error.what());
    }
}
