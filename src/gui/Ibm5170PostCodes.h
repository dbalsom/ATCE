// SPDX-License-Identifier: MIT
// Copyright (C) 2026-2027 Daniel Balsom
#pragma once

#include <array>

namespace ibm5170 {

// Port 80h writes in the IBM AT Technical Reference BIOS listings (TEST1 through TEST7).
// https://www.pcjs.org/software/pcx86/dev/rom/ibm/5170/
constexpr auto make1985Checkpoints() {
    std::array<const char*, 256> codes{};
    codes[0x01] = "Test the 80286 registers";
    codes[0x02] = "Verify the BIOS ROM checksum";
    codes[0x03] = "Check the CMOS shutdown byte";
    codes[0x04] = "Check that PIT channel 1 can read all ones";
    codes[0x05] = "Check that PIT channel 1 can read all zeros";
    codes[0x06] = "Initialize and test the primary DMA controller";
    codes[0x07] = "Test secondary DMA and start the refresh timer";
    codes[0x08] = "Test the DMA page registers";
    codes[0x09] = "Check that the memory refresh bit toggles";
    codes[0x0a] = "Clear the keyboard controller buffers";
    codes[0x0b] = "Start the keyboard controller self-test";
    codes[0x0c] = "Check the self-test reply and read the keyboard controller input port";
    codes[0x0d] = "Keyboard controller timed out accepting a command";
    codes[0x0e] = "Clear the first 64 KiB of RAM on a warm boot";
    codes[0x0f] = "Test the first 64 KiB of RAM";
    codes[0x11] = "Check the machine status word and motherboard speed";
    codes[0x12] = "Test the 286 descriptor-table registers and initialize the primary PIC";
    codes[0x13] = "Initialize the secondary PIC";
    codes[0x14] = "Install temporary interrupt handlers";
    codes[0x15] = "Install the BIOS interrupt vectors";
    codes[0x16] = "Check the CMOS battery status and configuration checksum";
    codes[0x17] = "Record a CMOS battery failure";
    codes[0x18] = "Disable memory and I/O parity checks";
    codes[0x19] = "Enter protected mode to size memory";
    codes[0x1a] = "Set up the protected-mode stack and verify protected mode";
    codes[0x1b] = "Measure conventional memory";
    codes[0x1c] = "Record whether RAM extends from 512 to 640 KiB";
    codes[0x1d] = "Measure extended memory";
    codes[0x1e] = "Save the extended memory size in CMOS";
    codes[0x1f] = "Test address lines A19 through A23";
    codes[0x20] = "Return to real mode after sizing memory";
    codes[0x21] = "Initialize the MDA or CGA display";
    codes[0x22] = "Display a test bar on the MDA or CGA screen";
    codes[0x23] = "Scan for a video option ROM and run its initialization routine";
    codes[0x24] = "Test that both PIC interrupt masks can be cleared";
    codes[0x25] = "Test that both PIC interrupt masks can be set";
    codes[0x26] = "Check for interrupts while all IRQs are masked";
    codes[0x27] = "Test word-to-byte I/O conversion and check for an unexpected NMI";
    codes[0x28] = "Report an unexpected NMI (error 107)";
    codes[0x29] = "Test the PIT channel 2 data bus";
    codes[0x2a] = "Test PIT channel 0 with a short count";
    codes[0x2b] = "Test PIT channel 0 with a long count";
    codes[0x2c] = "Wait for the PIT channel 0 interrupt";
    codes[0x2d] = "Wait for the keyboard controller to accept its last command";
    codes[0x2f] = "Start the main memory test on a cold boot";
    codes[0x30] = "Enter protected mode for the memory test";
    codes[0x31] = "Test a 64 KiB block of RAM";
    codes[0x32] = "Test the address lines within the 64 KiB block";
    codes[0x33] = "Advance to the next block of RAM";
    codes[0x34] = "Return to real mode after protected-mode tests";
    codes[0x35] = "Check video memory aliasing or begin the keyboard test";
    codes[0x36] = "Reset the keyboard if needed";
    codes[0x37] = "Check for the keyboard self-test reply (AAh)";
    codes[0x38] = "Check for stuck keys";
    codes[0x39] = "Read and report the stuck key's scan code";
    codes[0x3a] = "Configure the keyboard controller to honor the key lock";
    codes[0x3b] = "Initialize DMA and scan adapter ROMs";
    codes[0x3c] = "Check the diskette configuration";
    codes[0x3d] = "Initialize the diskette drives";
    codes[0x3e] = "Initialize the fixed disks configured in CMOS";
    codes[0x3f] = "Wait for F1 after a POST error";
    codes[0x40] = "Detect and initialize the 80287";
    codes[0x41] = "Check for a system expansion ROM at E0000h";
    codes[0x42] = "Call the system expansion ROM";
    codes[0x43] = "Start the INT 19h bootstrap loader";
    codes[0x44] = "Attempt to boot from fixed disk";
    codes[0x45] = "Call INT 18h for ROM BASIC";
    codes[0x81] = "Build the protected-mode descriptor tables";
    codes[0x85] = "Protected-mode entry complete";

    // The BIOS also writes a checkpoint from each protected-mode interrupt handler.
    for (unsigned code = 0x90; code <= 0xaf; ++code) {
        codes[code] = "Entered a protected-mode exception handler";
    }
    for (unsigned code = 0xb0; code <= 0xb6; ++code) {
        codes[code] = "Entered a protected-mode system interrupt handler";
    }

    codes[0xdd] = "Memory test failed in the first 64 KiB";
    codes[0xf0] = "Enter protected mode for the 80286 instruction tests";
    codes[0xf1] = "Test software interrupt delivery in protected mode";
    codes[0xf2] = "Trigger a general protection fault with a segment limit violation";
    codes[0xf3] = "Test the local descriptor table register";
    codes[0xf4] = "Test the BOUND instruction and its exception";
    codes[0xf5] = "Test PUSHA and POPA register preservation";
    codes[0xf6] = "Test write protection on a read-only segment";
    codes[0xf7] = "Test selector privilege adjustment with ARPL";
    codes[0xf8] = "Read descriptor access rights with LAR";
    codes[0xf9] = "Read the segment limit with LSL";
    codes[0xfa] = "Check whether extended memory aliases video RAM";
    return codes;
}

inline constexpr auto checkpoints1985 = make1985Checkpoints();

// The January BIOS tests CMOS first and assigns the same code to exceptions 18 and 19.
inline constexpr auto checkpoints1984 = [] {
    auto codes = checkpoints1985;
    codes[0x02] = checkpoints1985[0x03];
    codes[0x03] = checkpoints1985[0x02];
    codes[0x11] = "Check the machine status word";
    codes[0xaf] = checkpoints1985[0xb0];
    codes[0xb6] = nullptr;
    return codes;
}();

} // namespace ibm5170
