![ATCE Logo](doc/img/ATCE.svg)

ATCE (AT Cycle-Exact) is an IBM AT emulator with a microcode-based 80286 CPU core.

The SDL3 frontend includes a live ImGui-based debugger.

> [!WARNING]
> ATCE is a work in progress.
> Disassembly of the 286 microcode is not fully complete - ATCE paves over a lot of gaps to make itself functional.
>
> ATCE is also not yet fully cycle-exact.

> [!WARNING]
> ATCE is currently **very slow**. You'll need a modern CPU, preferably one less than five years old.

## Build

Use a C++20 compiler with `std::format` support and [CMake](https://cmake.org/).
Build ATCE and its regression tests from the repository root.

ATCE includes SDL dependencies as submodules. Pass `--recurse-submodules` to `git clone` to fetch them.

### Build Example

```sh
git submodule update --init SDL SDL_image SDL_mixer imgui
git -C SDL_image submodule update --init external/zlib
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DXTCE_BUILD_TESTS=ON
cmake --build build --config Release --parallel
ctest --test-dir build -C Release --output-on-failure
```

Configure with `-DATCE_PROFILE_CORE=OFF` to skip PGO training during development.

## Run

Launch `build/Release/atce` (`atce.exe` on Windows).

```sh
atce --config atce.example.toml --benchmark
atce --floppy0 boot.img --floppy1 data.img
atce --bios firmware.bin
```

## Benchmarking

`--benchmark` runs the motherboard headless up to the BIOS bootstrap interrupt (`INT 19h`). `--floppy0` and `--floppy1`
mount raw images in drives A and B with write protection. `--bios` accepts a 16-byte to 64 KiB ROM with its reset entry
16 bytes from the end.

## Machine configuration

Copy [atce.example.toml](atce.example.toml) to `atce.toml` in your working directory, or select a file explicitly.

```sh
atce --config machines/at.toml
atce --config machines/at.toml --benchmark
```

Both the GUI and benchmark use the same settings. Without `--config`, ATCE searches for `atce.toml` in the working
directory and then in the SDL application directory. If not found it will look for `atce.default.toml`.

The example loads a user-supplied AT BIOS from `roms/system.bin`. Paths inside TOML are relative to the configuration
file.

The `--bios`, `--floppy0` and `--floppy1` command-line switches override any configured file paths for one run and
resolve relative to the working directory.

| Setting                                        | Meaning                                                                                                                                                                                                                                                                                        |
|------------------------------------------------|------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------|
| `clock.at_crystal_mhz`                         | AT crystal in MHz. Choose `16` (default) for an 8 MHz CPU and bus, or `12` for 6 MHz. ISA OSC stays at 14.31818 MHz and clocks the PIT through a divide-by-12 circuit.                                                                                                                         |
| `memory.conventional_kib`                      | Conventional RAM starting at physical address zero, in whole KiB from 0 to 640. The default of 640 maps RAM through `0x9FFFF`.                                                                                                                                                                 |
| `memory.extended_kib`                          | Extended RAM starting at `0x100000`, in whole KiB. Set to 0 to disable it. If you omit this setting, ATCE maps the full 15232 KiB through `0xFDFFFF`.                                                                                                                                          |
| `bios.path`                                    | System BIOS image, 16 bytes through 64 KiB.                                                                                                                                                                                                                                                    |
| `bios.even`, `bios.odd`                        | Two equal-length chip dumps at an even base. Each chip is mapped to its own bus lane at both BIOS addresses.                                                                                                                                                                                   |
| `bios.address`                                 | Physical base of the system BIOS. Defaults to 1 MiB minus the image size, with mirroring at the end of the address space for the RESET vector.                                                                                                                                                 |
| `[[rom]]`                                      | An additional read-only mapping with a 24-bit `address`. Use `path` for a contiguous image, or specify an `even` chip, an `odd` chip, or both. Each chip starts at the first address of its parity at or above the base, then advances by two. Overlap is checked independently for each lane. |
| `storage.floppy0_type`, `storage.floppy1_type` | Drive types for A and B. Defaults are `'1.2m'` and `'1.44m'`.                                                                                                                                                                                                                                  |
| `storage.floppy0`, `storage.floppy1`           | Optional paths to raw floppy images for A and B.                                                                                                                                                                                                                                               |
| `storage.nvram`                                | Optional raw 64-byte RTC/CMOS image. The default configuration uses `state/at.nvram`.                                                                                                                                                                                                          |
| `storage.device0_vhd`, `storage.device1_vhd`   | Fixed VHDs for the two devices on the primary IDE channel. See [IDE setup](packaging/xub/README.md).                                                                                                                                                                                           |

## CMOS NVRAM

ATCE creates a missing CMOS image with the host's local date and time. At startup it sets the configured floppy
types in CMOS byte `10h`, the drive count and presence bits in `14h`, and the AT checksum at `2Eh–2Fh`.

Other configuration bytes must be manually set. With a new CMOS image, the Award BIOS may pause for F1 during POST
until such values are correctly specified. For unattended benchmarks, first save the machine settings in BIOS Setup and
use the same `storage.nvram` file.

ATCE saves guest writes to the image immediately except for the BIOS shutdown byte (`0Fh`), which gets toggled very
frequently during Windows 3.1 standard mode operation. Changes to that byte take effect immediately in the RTC and are
written to disk on the next CMOS save or clean exit. Closing the emulator while this byte is written may cause the next
boot to fail; simply restart the machine.

On startup ATCE advances the clock by the time elapsed since the image was last modified; no date or time configuration
is necessary.

## Floppy drives

Set `floppy0_type` and `floppy1_type` independently in `[storage]`. A drive can be empty at startup.
Use `'none'` to disable a drive.

| Type      | Physical size | Raw image sizes                 |
|-----------|----------------|---------------------------------|
| `'360k'`  | 5 1/4-inch DD     | 160, 180, 320 or 360 KB         |
| `'1.2m'`  | 5 1/4-inch HD     | 160, 180, 320, 360 KB or 1.2 MB |
| `'720k'`  | 3 1/2-inch DD     | 720 KB                          |
| `'1.44m'` | 3 1/2-inch HD     | 720 KB or 1.44 MB               |

Drag a single floppy image over ATCE and release it on the highlighted drive.
On systems without drag position events, select the drive after dropping the file.
An incompatible image leaves the existing disk mounted.

Use **Media → Drive A** or **Drive B** to load, eject or change write protection. Images are mounted
write-protected by default. Clear **Write protected** to allow guest writes. After a write, the drive menu
shows **(modified)** next to the filename. Choose **Save floppy image** to overwrite the original file.
Before ejecting or replacing a modified disk, ATCE asks whether to **Save**, **Discard** or **Cancel**.
**Cancel** or Esc keeps the disk mounted. Exiting ATCE still discards unsaved changes.

## Keyboard

A number of keys and key chords can be sent to the guest machine via the **Machine → Send** menu.

ATCE releases held keys and modifiers when its window loses focus. If a key still gets stuck, choose **Machine → Reset
Keyboard** to also release both sides of Shift, Ctrl and Alt.

## Serial ports

ATCE provides two 16550A UARTs. COM1 uses `03F8h` and IRQ4. COM2 uses `02F8h` and IRQ3. The ports start with FIFOs
disabled. Guest software can enable 16-byte transmit and receive FIFOs. **Debug → Serial Ports** shows both ports'
registers, line format, queue depths, interrupt state and traffic counters.

## Serial Mouse

A two-button Microsoft serial mouse is emulated, defaulting to COM2.
In DOS, you may need to load a serial mouse driver such as CuteMouse. Some operating environments like Windows and
GeoWorks support their own mouse drivers.

> [!NOTE]
> The last version of CuteMouse to support the 8088/8086 was v1.9.1.

### Mouse Capture

- Middle-click the guest display or choose **Machine → Capture mouse** to send movement and clicks to the guest.
- Press **F12**, middle-click again, or switch away from the window to release the pointer.

The following settings are optional. Set `mouse` to `'com1'`, `'com2'` or `'none'`.
The serial mouse uses 1200 baud, 7N1.

`mouse_speed` multiplies the default sensitivity and accepts values of 0.01 or greater.

```toml
[serial]
mouse = 'com2'
mouse_speed = 1.0
```

## Video

ATCE defaults to VGA with the [Plex86/Bochs VGA BIOS for the 80286](firmware/vgabios/README.md) built into the
executable. You can omit the entire `[video]` section. To use a different VGA BIOS, set `rom` as shown below.

```toml
[video]
adapter = 'vga'
rom = 'roms/vga.bin'
```

For EGA, supply a matching EGA BIOS.

```toml
[video]
adapter = 'ega'
rom = 'roms/ega.bin'
ega_switches = 0b1001
```

`video.rom` maps a user-supplied option ROM at `0xC0000`. It also recognizes the reversed 16 KiB IBM EGA dump and the 32
KiB IBM VGA dump with 8 KiB of leading zeros. An explicit `[[rom]]` mapping at `0xC0000` also replaces the built-in
BIOS. Use only one of these two settings.

The four EGA switch bits default to EGA's enhanced color setting. Use `0b1011` for a monochrome display. Clock
selections 0 through 3 read bits 3 through 0 respectively.

Both adapters have 256 KiB of video memory. VGA adds the programmable DAC, 256-color shift mode, chain four and
write mode 3. The VRAM Viewer shows planes 0 through 3 in consecutive 64 KiB blocks. The Memory Viewer shows the CPU
mapping and leaves the read latches untouched.

## ROMs

See the [ROM setup instructions](roms/README.md) for the system BIOS and the bundled IDE option ROM.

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

