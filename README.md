# ATCE

ATCE (AT Cycle-Exact) is an IBM AT emulator with a microcode-based 80286 CPU core.

The SDL3 frontend includes CGA video, keyboard, floppy, PC speaker, and an ImGui debugger. 

This is a work in progress. The motherboard currently uses a single interrupt controller, XT DMA, and XT keyboard hardware. A20 is enabled.

## Build

Use a C++20 compiler with `std::format` support and CMake. Initialize the dependencies and build the application and regression tests from the repository root.

```sh
git submodule update --init SDL SDL_image SDL_mixer imgui
git -C SDL_image submodule update --init external/zlib
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DXTCE_BUILD_TESTS=ON
cmake --build build --config Release --parallel
ctest --test-dir build -C Release --output-on-failure
```

## Run

Launch `build/Release/atce` (`atce.exe` on Windows).

```sh
atce --config atce.example.toml --benchmark
atce --floppy0 disk.img
atce --bios firmware.bin
```

## Benchmark

`--benchmark` runs the motherboard headless up to the BIOS bootstrap interrupt (`INT 19h`). `--floppy0` mounts a raw image in drive A with write protection. `--bios` accepts a 16-byte to 64 KiB ROM with its reset entry 16 bytes from the end.

## Machine configuration

Copy [atce.example.toml](atce.example.toml) to `atce.toml` in your working directory, or select a file explicitly.

```sh
atce --config machines/at.toml
atce --config machines/at.toml --benchmark
```

Both the GUI and benchmark use the same settings. Without `--config`, ATCE searches for `atce.toml` in the working directory and then in the SDL application directory. It repeats that search for `atce.default.toml` if no user configuration exists. The example loads a user-supplied AT BIOS from `roms/system.bin`. Paths inside TOML are relative to the configuration file. The `--bios` and `--floppy0` switches override their respective file paths for one run and resolve relative to the working directory.

| Setting                                        | Meaning                                                                                                                                                                                                                                                                                        |
|------------------------------------------------|------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------|
| `memory.conventional_kib`                      | Conventional RAM starting at physical address zero, in whole KiB from 0 to 640. The default of 640 maps RAM through `0x9FFFF`. |
| `memory.extended_kib`                          | Extended RAM starting at `0x100000`, in whole KiB. Set to 0 to disable it. The default and maximum is 15232 KiB, ending at `0xFDFFFF`. |
| `bios.path`                                    | System BIOS image, 16 bytes through 64 KiB.                                                                                                                                                                                                                                                    |
| `bios.even`, `bios.odd`                        | Two equal-length chip dumps at an even base. Each chip is mapped to its own bus lane at both BIOS addresses.                                                                                                                                                                                   |
| `bios.address`                                 | Physical base of the system BIOS. Defaults to 1 MiB minus the image size, with mirroring at the end of the address space for the RESET vector.                                                                                                                                                 
| `[[rom]]`                                      | An additional read-only mapping with a 24-bit `address`. Use `path` for a contiguous image, or specify an `even` chip, an `odd` chip, or both. Each chip starts at the first address of its parity at or above the base, then advances by two. Overlap is checked independently for each lane. |
| `storage.floppy0`                              | Optional raw floppy image for drive A, mounted write-protected.                                                                                                                                                                                                                                |
| `storage.nvram`                                | Optional raw 64-byte RTC/CMOS image. The default configuration uses `state/at.nvram`.                                                                                                                                                                                                          |
| `storage.primary_vhd`, `storage.secondary_vhd` | Image filenames reserved for the future hard-disk controller.                                                                                                                                                                                                                                  |

ATCE creates a missing CMOS image with the host's local date and time and empty BIOS configuration RAM.
Guest writes are saved to the image. On startup the clock is advanced by the time since the image was last written,
using its modification timestamp.

## ROMs

The [default configuration](atce.default.toml) uses the [Award 3.03GS BIOS](https://minuszerodegrees.net/bios/bios.htm).
Put both ROM files in `roms/`, relative to the configuration file, or set `bios.even` and `bios.odd` to their local
paths.
No copyrighted ROMs are included in the repository or ATCE release distributions.

On the 5170, ROM socket `U27` supplies even bytes and socket `U47` supplies odd bytes. The 286's reset vector at
physical address `FFFFF0h` usually is a far jump to the start of the BIOS at `F000:E05B` in the low BIOS mapping.

## 80286 SingleStepTests

Point the runner at a real-mode MOO test file, or the suite's `v1_real_mode` directory. It reads raw and gzip-compressed files. 

Architecture mode checks masked registers, RAM, and the ordered memory and I/O data accesses. 

Cycle mode also checks the captured T-states, transfer addresses, bus status, byte enables, and active data lanes through the terminating HALT. 

See [80286 SingleStepTests](https://github.com/SingleStepTests/80286)

```sh
atce run-tests --test-path /path/to/80286/v1_real_mode/F6.7.MOO.gz
atce run-tests --test-path /path/to/80286/v1_real_mode --opcode-start 90 --opcode-end 90 --test-mode cycles --test-max 100
```

`--test-max` limits the maximum cases per file. The runner uses the suite's revocation list when it is present alongside the capture directory.

## 80c286 Microcode Disassembly

Despite now having a working microcode-based emulator, the 80286 microcode has not been fully decoded. Consider
contributing to the effort to fully understand the 80286's various microcode fields.
[80286 Microcode Disassembly](https://github.com/dbalsom/x86_microcode/tree/main/80286)

## Special Thanks

  - [InfoSecDJ](https://infosecdj.net/) for decapping, delayering and imaging the Harris 80c286 allowing for microcode extraction.
  - dreNorteR for help [decoding the 80286 microcode](https://forum.vcfed.org/index.php?threads/the-80286-microcode.1259452/).
  - Omar Cornut for [Dear ImGui](https://github.com/ocornut/imgui).
  - Blargg for [Blip_Buffer](https://github.com/blarggs-audio-libraries/Blip_Buffer).

