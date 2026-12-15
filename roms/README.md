# ROMs

## AT system BIOS

You'll need to supply the AT system BIOS. The default configuration uses the two 32 KiB Award 5170
[BIOS dumps](https://minuszerodegrees.net/bios/bios.htm). Place both files in this directory using the
names in [atce.default.toml](../atce.default.toml), or set `bios.even` and `bios.odd` to their paths.

### Even/Odd ROMs

AT systems typically employed two 8-bit ROMs, each servicing one of the AT's two *byte lanes*.

![Even and odd BIOS ROM mapping on the AT data bus](../doc/img/rom_mapping_01.png)

U27 connects to D7–D0 and supplies even-addressed bytes. U47 connects to D15–D8 and supplies odd-addressed bytes. 

Together, they occupy `0x0F0000..0x0FFFFF` and are aliased at `0xFF0000..0xFFFFFF` to provide a far jump at the reset
vector.

### IBM 5170 POST card ROM identification

The POST Card window shows the last byte written to port `80h` in hexadecimal.
When the CRC-32 of a concatenated BIOS image in CPU address order matches a known ROM, the window will show its
checkpoint description. If you use a different ROM the POST card will only show the raw hex value. If you find POST
code references for additional AT-compatible ROMs, please consider contributing them.

| IBM BIOS date | ROM set | CRC-32 |
| --- | --- | --- |
| 10 Jan 1984 | Four 16 KiB chips or two 32 KiB chips | `92AB64AC` |
| 10 Jun 1985 | U27 6480090, U47 6480091 | `3154C2A2` |
| 15 Nov 1985 | U27 62X0820, U47 62X0821 | `1823B533` |
| 15 Nov 1985 | U27 61X9266, U47 61X9265 | `674426BE` |

For the four-chip set, concatenate U17 followed by U27 for the even file and U37 followed by U47 for the odd file.

## IDE controller BIOS

The default `[[rom]]` entry loads `ide_at.bin` at `0xC8000`. Change its path or address to use a different
controller ROM. See the [XUB configuration and rebuild instructions](../packaging/xub/README.md).

## 5788005.u33

This binary represents the character ROM from the IBM CGA card.
Legal precedent in the United States has determined that IBM's character ROMs are not subject to copyright protection.

https://cdn.loc.gov/copyright/history/mls/ML-393.pdf

