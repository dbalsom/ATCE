# ROMs

## AT system BIOS

The default machine uses the two 32 KiB Award 5170 dumps named in [atce.default.toml](../atce.default.toml). 

Place both in this directory. 

U27 connects to D7–D0 and supplies even-addressed bytes. U47 connects to D15–D8 and supplies odd-addressed bytes. 

The pair occupies `0x0F0000..0x0FFFFF` and is aliased at `0xFF0000..0xFFFFFF` to provide a far jump at the reset vector.

### IBM 5170 POST card

The POST Card window shows the last byte written to port `80h` in hexadecimal. 
When the CRC-32 of a concatenated BIOS image in CPU address order matches a known ROM, the window also shows its checkpoint description.

| IBM BIOS date | ROM set | CRC-32 |
| --- | --- | --- |
| 10 Jan 1984 | Four 16 KiB chips or two 32 KiB chips | `92AB64AC` |
| 10 Jun 1985 | U27 6480090, U47 6480091 | `3154C2A2` |
| 15 Nov 1985 | U27 62X0820, U47 62X0821 | `1823B533` |
| 15 Nov 1985 | U27 61X9266, U47 61X9265 | `674426BE` |

For a two-chip set, use U27 for `bios.even` and U47 for `bios.odd`.
For the four-chip set, concatenate U17 followed by U27 for the even file, and U37 followed by U47 for the odd file.

[IBM 5170 BIOS ROM inventory](https://minuszerodegrees.net/bios/bios.htm)

## 5788005.u33

This binary represents the character ROM from the IBM CGA card.
Legal precedent in the United States has determined that IBM's character ROMs are not subject to copyright protection.

https://cdn.loc.gov/copyright/history/mls/ML-393.pdf

