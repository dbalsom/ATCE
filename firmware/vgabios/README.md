# Plex86/Bochs VGABios for the 80286

ATCE embeds `VGABIOS-lgpl-latest.at.bin`, a 32 KiB AT build of Plex86/Bochs
VGABios 0.7-atce. It includes 80286 INT 10h routines for text output,
cursor positioning, strings and pixel access in planar and linear VGA modes.

Copyright (C) 2001–2008 LGPL Plex86/Bochs Team.

See [COPYING](COPYING) for the GNU Lesser General Public License and the
[source directory](source/) for the firmware, build scripts and tests.

## Backported fixes

The AT build includes four fixes from Volker Ruppert in Bochs VGABIOS.

- [2f7a17a](https://github.com/bochs-emu/VGABIOS/commit/2f7a17a4c32960ac1f613a8e7e26891e6fd23332) rounds the INT 10h AX=1C00h buffer size up to 64-byte blocks.
- [8db629e](https://github.com/bochs-emu/VGABIOS/commit/8db629e73a1fbda982ef78f72c531b224cb013d7) adds scrolling in mode 13h.
- [abf7b01](https://github.com/bochs-emu/VGABIOS/commit/abf7b01d248f6e8d40b07392b16e28b37f92c084) corrects the copy direction when scrolling graphics down.
- [5292efe](https://github.com/bochs-emu/VGABIOS/commit/5292efefe511ac8309a483ecc8e1f57eb63d4c9e) fixes the font pointers returned by INT 10h AX=1130h.

## Building

Install GNU Make, GCC, bcc and as86 (Ubuntu packages `build-essential`, `bcc`
and `bin86`). From `firmware/vgabios/`, run the following to reproduce the AT
target with the bundled build date.

```sh
cd source
make CPU=286 RELDATE='12 Dec 2026' vgabios.bin
```

The output file is `VGABIOS-lgpl-latest.at.bin`. The SHA-256 of the bundled
image is `91065079d80db23e2b7019473e3d0011515dd11ac57f1a2b1135d3c3ece736ef`.
