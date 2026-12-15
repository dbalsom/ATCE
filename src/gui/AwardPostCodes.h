// SPDX-License-Identifier: MIT
// Copyright (C) 2026-2027 Daniel Balsom
#pragma once

#include <array>

namespace award {

// The 20 Oct 1987 Award 3.03GS BIOS emits 0Bh and 0Ch, but both handlers immediately
// return success (CLC, RET). At 0Dh it writes FFh and 00h to PIT channel 2 and checks each readback.
// Reference: https://mrbios.com/techsupport/award/postcodes.htm (3.00–3.03, 8/26/87).
inline constexpr auto checkpoints303gs = std::to_array<const char*>({
    nullptr,                                // 00h
    "Test CPU flags",                       // 01h
    "Check for manufacturing test mode",    // 02h
    "Start the 8042 self-test",             // 03h
    "Check the 8042 self-test result",      // 04h
    "Read the 8042 input port",             // 05h
    "Initialize motherboard devices",       // 06h
    "Test CPU registers",                   // 07h
    "Initialize the RTC and CMOS",          // 08h
    "Verify the BIOS ROM checksum",         // 09h
    "Initialize the video interface",       // 0Ah
    "PIT channel 0 test (skipped)",         // 0Bh
    "PIT channel 1 test (skipped)",         // 0Ch
    "Test PIT channel 2",                   // 0Dh
    "Check the RTC clock",                  // 0Eh
    "Test the CMOS shutdown byte",          // 0Fh
    "Test the primary DMA controller",      // 10h
    "Test the secondary DMA controller",    // 11h
    "Test DMA page-register readback",      // 12h
    "Test the keyboard controller",         // 13h
    "Check the memory refresh toggle",      // 14h
    "Test the first 64 KiB of RAM",         // 15h
    "Install the interrupt vectors",        // 16h
    "Set up video I/O",                     // 17h
    "Test video memory",                    // 18h
    "Test the primary PIC interrupt mask",  // 19h
    "Test the secondary PIC interrupt mask", // 1Ah
    "Check the CMOS battery",               // 1Bh
    "Verify the CMOS checksum",             // 1Ch
    "Apply the CMOS configuration",         // 1Dh
    "Compare RAM size with CMOS",           // 1Eh
    "Test system RAM",                      // 1Fh
    "Check for stuck PIC interrupt bits",   // 20h
    "Check for a stuck NMI",                // 21h
    "Test PIC interrupt delivery",          // 22h
    "Test protected mode and the A20 gate", // 23h
    "Size extended memory",                 // 24h
    "Test extended memory",                 // 25h
    "Test protected-mode exceptions",       // 26h
});

} // namespace award
