# AT IDE and XTIDE Universal BIOS

ATCE ships with the XTIDE Universal BIOS (XUB). To attach a hard disk, uncomment the corresponding line
under `[storage]` in your TOML file and point it at your image. You can use either drive on its own or both
together. Paths are relative to the TOML file.

```toml
[storage]
device0_vhd = 'hdd/system.vhd'
device1_vhd = 'hdd/data.vhd'
```

Use a fixed VHD with 512-byte sectors and ATA-compatible CHS geometry. ATCE writes directly to the image,
so if you want to keep the original intact, make it read-only or work on a copy.

Leave both hard disk types set to **None** in the AT BIOS Setup when you're using XUB. The default
configuration loads the 8 KiB option ROM with this entry.

```toml
[[rom]]
path = 'roms/ide_at.bin'
address = 0xC8000
```

If you'd prefer to use the system BIOS alone, remove this `[[rom]]` entry. You can leave the drive paths
in place.

The primary IDE channel uses ports `1F0h` through `1F7h` for the ATA task registers, `3F6h` for alternate
status and device control, and IRQ14. The data register at `1F0h` is 16 bits wide.

## Firmware source and build

The bundled ROM is built from XUB revision 631 for the 286 AT. It checks both devices on the primary
16-bit IDE channel, detects their geometry automatically and tries to boot from the floppy first.

For a tagged build, download **Source code (zip)** from the matching
[ATCE release](https://github.com/dbalsom/atce/releases). The `firmware/xub/` directory contains the
assembly source and `rebuild_xub.py`. With Python 3 and NASM on your path, run this from the repository root.

```sh
python firmware/xub/rebuild_xub.py --output build/ide_at.bin
```

The script also writes `packaging/xub/xub-r631-source.zip` with the assembly source and rebuild script.

For a GitHub Actions build, you can also download the **xub-source** artifact from the same run.
Extract it and run `python rebuild_xub.py --output ide_at.bin --source-archive rebuilt-source.zip`
from the extracted directory.

To try a rebuilt ROM, point the `[[rom]]` path at the new file and restart ATCE.
For example, use `path = 'build/ide_at.bin'` with a configuration in the repository root.
The emulator does not need to be recompiled.

The distributed ROM's SHA-256 is `a58fb40ae9067539d367bad07891908df58abe0ec11c3e81d8d053e2e409953d`.

See the [XUB license](XUB-LICENSE.txt) and [copyright notices](XUB-Copyrights.txt).
