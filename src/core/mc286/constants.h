// SPDX-License-Identifier: MIT
// Copyright (C) 2026-2027 Daniel Balsom
//
// 80286 microcode constant ROM and register selector names.
#pragma once
#include <array>
#include <cstdint>
namespace marty::mc286::data {

inline constexpr char iu_pla_source_sha256[] = "6004b023f9162bda269b6f15ae5b82e920e0bfc4965fcb3948161c577a876c3a";
inline constexpr char rom_sha256[] = "17ded887623fe0c4f55b7dc51734f228dbee4c4ed01510987b66029efcb570f9";
inline constexpr char profile_sha256[] = "6a8e5fe24036d45b88e5760e56a876301d0de1215d219b7a159ad9b0f0b59af3";
inline constexpr char implementation_sha256[] = "54477ebfe0ac6f8c03873ea62cbeb4c0c4b259b98e0c879b58570c0f14032def";

inline constexpr std::array<uint16_t, 32> constants = {
    0x0008, 0x0002, 0x0001, 0xFFFF, 0x0007, 0x0006, 0xFFFC, 0x0004, 0x0028, 0x0017, 0xF000, 0x000F, 0x000E, 0x0005, 0x00F8, 0xFF00, 0x001A, 0x0016, 0x000C, 0x000A, 0xFFFE, 0x0018, 0x00FF, 0x002A, 0xFDFF, 0x0000, 0x0000, 0x0800, 0x0000, 0x0000, 0x0000, 0xFFF0
};

inline constexpr unsigned constant_index_xor = 3;

inline constexpr std::array<const char*, 64> source_names = {
    "AX", "CX", "DX", "BX", "SP", "BP", "SI", "DI", "ES", "CS", "SS", "DS", "LDTR", "IP", "FLAGS", "TR", "X9", "X8", "X7", "X6", "X5", "X4", "X3", "MSW", "X2", "X1", "X0", "{1B}", "{1C}", "ZERO", "{1E}", "ONES", "AL", "{21}", "{22}", "{23}", "AH", "{25}", "{26}", "{27}", "{28}", "{29}", "SIGMA", "SIGN_RESULT", "INST_DATA", "COUNT_TMP", "IP_NEXT", "{2F}", "OPR_R", "{31}", "{32}", "{33}", "{34}", "BIU_DATA", "{36}", "{37}", "{38}", "{39}", "EA_SEG", "EA_INPUT", "INDEXED_REG", "SEG_OP", "REG_OP0", "REG_OP1"
};

struct Destination {
    const char* name;
    bool ordinary; // Eligible for the common register write after special destinations are handled.
};

inline constexpr std::array<Destination, 64> destinations = {{
    {"AX", true},                // 0x00
    {"CX", true},                // 0x01
    {"DX", true},                // 0x02
    {"BX", true},                // 0x03
    {"SP", true},                // 0x04
    {"BP", true},                // 0x05
    {"SI", true},                // 0x06
    {"DI", true},                // 0x07
    {"ES", true},                // 0x08
    {"CS", true},                // 0x09
    {"SS", true},                // 0x0A
    {"DS", true},                // 0x0B
    {"LDTR", true},              // 0x0C
    {"IP", true},                // 0x0D
    {"FLAGS", false},            // 0x0E
    {"TR", true},                // 0x0F
    {"X9", true},                // 0x10
    {"X8", true},                // 0x11
    {"X7", true},                // 0x12
    {"X6", true},                // 0x13
    {"X5", true},                // 0x14
    {"X4", true},                // 0x15
    {"X3", true},                // 0x16
    {"MSW", false},              // 0x17
    {"X2", true},                // 0x18
    {"X1", true},                // 0x19
    {"X0", true},                // 0x1A
    {"SELECTOR", true},          // 0x1B
    {"TMP1C", true},             // 0x1C
    {"{1D}", false},             // 0x1D
    {"{1E}", false},             // 0x1E
    {"NONE", false},             // 0x1F
    {"AL", true},                // 0x20
    {"{21}", false},             // 0x21
    {"{22}", false},             // 0x22
    {"{23}", false},             // 0x23
    {"AH", true},                // 0x24
    {"{25}", false},             // 0x25
    {"{26}", false},             // 0x26
    {"{27}", false},             // 0x27
    {"{28}", false},             // 0x28
    {"{29}", false},             // 0x29
    {"SEG_OP", true},            // 0x2A
    {"{2B}", false},             // 0x2B
    {"{2C}", false},             // 0x2C
    {"COUNT_TMP", false},        // 0x2D
    {"FLAGS_LOW", false},        // 0x2E
    {"OPR_W", false},            // 0x2F
    {"OFFSET_ES", false},        // 0x30
    {"{31}", false},             // 0x31
    {"OFFSET_SS", false},        // 0x32
    {"{33}", false},             // 0x33
    {"{34}", false},             // 0x34
    {"{35}", false},             // 0x35
    {"OFFSET_IDT", false},       // 0x36
    {"ADDR_DESC", false},        // 0x37
    {"OFFSET_TSS", false},       // 0x38
    {"{39}", false},             // 0x39
    {"{3A}", false},             // 0x3A
    {"{3B}", false},             // 0x3B
    {"INDEXED_REG", false},      // 0x3C
    {"COUNT_LOAD", false},       // 0x3D
    {"REG_OP1", true},           // 0x3E
    {"REG_OP0", true},           // 0x3F
}};

// Keep a names-only view
inline constexpr auto destination_names = []
{
    std::array<const char*, destinations.size()> names{};
    for (unsigned i = 0; i < destinations.size(); ++i) {
        names[i] = destinations[i].name;
    }
    return names;
}();
} // namespace marty::mc286::data
