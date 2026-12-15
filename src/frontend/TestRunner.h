// SPDX-License-Identifier: MIT
// Copyright (C) 2026-2027 Daniel Balsom
#pragma once
#include <algorithm>
#include <cctype>
#include <charconv>
#include <filesystem>
#include <iostream>
#include <vector>
#include "CpuSelection.h"

class TestRunner {
public:
    explicit TestRunner(CpuSelection, std::string_view mode) : compare_cycles_(mode == "cycles") {}
    // Collect .MOO and .MOO.gz files, skipping the instruction-timed interrupt suite.
    void addFiles(const std::filesystem::path& path, int first_opcode = -1, int last_opcode = 255) {
        namespace fs = std::filesystem;
        const fs::path p = fs::absolute(path);
        const auto isInstructionTimed = [](const fs::path& component) {
            return std::ranges::equal(component.u8string(), std::string_view{"tin_instruction"}, {},
                                      [](unsigned char c) { return std::tolower(c); });
        };
        if (!fs::exists(p) || std::ranges::any_of(p.lexically_normal(), isInstructionTimed)) {
            return;
        }

        auto add = [&](const fs::path& file) {
            const auto name = file.filename().string();
            auto lower = name;
            std::ranges::transform(lower, lower.begin(), [](unsigned char c) { return char(std::tolower(c)); });
            if (!lower.ends_with(".moo") && !lower.ends_with(".moo.gz")) {
                return;
            }
            if (first_opcode >= 0) {
                // Extended opcodes use four hex digits, e.g. 0F10.MOO.gz.
                const auto length = name.find('.');
                if ((length != 2 && length != 4) ||
                    !std::all_of(name.begin(), name.begin() + length, [](unsigned char c) { return std::isxdigit(c); })) {
                    return;
                }
                int opcode = 0;
                std::from_chars(name.data(), name.data() + 2, opcode, 16);
                if (opcode < first_opcode || opcode > last_opcode) {
                    return;
                }
            }
            files_.push_back(file);
        };

        if (fs::is_regular_file(p)) {
            add(p);
        }
        else if (fs::is_directory(p)) {
            for (fs::recursive_directory_iterator it(p), end; it != end; ++it) {
                if (it->is_regular_file()) {
                    add(it->path());
                }
                else if (isInstructionTimed(it->path().filename())) {
                    it.disable_recursion_pending();
                }
            }
        }
    }

    void listFiles() const {
        for (const auto& f : files_) {
            std::cout << f.string() << "\n";
        }
    }

    bool runAllTests(size_t max_tests = 0);

private:
    bool compare_cycles_;
    std::vector<std::filesystem::path> files_;
};
