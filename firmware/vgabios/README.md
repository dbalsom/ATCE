# Plex86/Bochs VGABios for the 80286

ATCE embeds `VGABIOS-lgpl-latest.at.bin`, a 32 KiB AT build of Plex86/Bochs
VGABios 0.7-atce. It includes 80286 INT 10h routines for text output,
cursor positioning, strings and pixel access in planar and linear VGA modes.

Copyright (C) 2001–2008 LGPL Plex86/Bochs Team.

See [COPYING](COPYING) for the GNU Lesser General Public License and the
[source directory](source/) for the firmware, build scripts and tests.

## Building

Install GNU Make, GCC, bcc and as86 (Ubuntu packages `build-essential`, `bcc`
and `bin86`). From `firmware/vgabios/`, run the following to reproduce the AT
target with the bundled build date.

```sh
cd source
make CPU=286 RELDATE='12 Dec 2026' vgabios.bin
```

The output file is `VGABIOS-lgpl-latest.at.bin`. The SHA-256 of the bundled
image is `19480792043a278d699c6f6855471310e557edde3e64bde9356f73b4848db874`.

