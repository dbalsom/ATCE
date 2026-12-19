# Plex86/Bochs VGABios 0.7-atce

Build the standard VGA BIOS with GNU Make, GCC, bcc and as86. On Ubuntu the build tools are in the `build-essential`, `bcc` and `bin86` packages.

| Target                                  | Command                   | ROM                          |
| --------------------------------------- | ------------------------- | ---------------------------- |
| VirtualXT and other 8086/8088 emulators | `make` or `make CPU=8086` | `VGABIOS-lgpl-latest.bin`    |
| AT (80286)                              | `make CPU=286`            | `VGABIOS-lgpl-latest.at.bin` |

Each build also produces a `.debug.bin` ROM and assembler listings.

The AT build uses `PUSHA` and `POPA` for INT 10h and immediate counts for multi-bit shifts. Variable counts still use `CL`. The 8086 build saves registers individually and uses single-bit or `CL` shifts.

The 286 routines in [at-int10.h](at-int10.h) handle cursor position, text character I/O, teletype output, single-row strings and pixel I/O in planar and linear VGA modes. Strings that wrap or contain control characters, scrolling, graphics text and CGA pixel I/O use the general routines in `vgabios.c`. The 8086 build keeps its original INT 10h paths.

Run `python3 tests/check_cpu.py` to build both targets in a temporary directory and check the ROM headers, checksums and instruction encodings.
