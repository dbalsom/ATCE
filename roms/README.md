# ROMs

## AT system BIOS

The default machine uses the two 32 KiB Award 5170 dumps named in [atce.default.toml](../atce.default.toml). Place both in this directory. U27 connects to D7–D0 and supplies even-addressed bytes. U47 connects to D15–D8 and supplies odd-addressed bytes. The pair occupies `0x0F0000..0x0FFFFF` and also appears at `0xFF0000..0xFFFFFF` for reset.

## 5788005.u33

This binary represents the character ROM from the IBM CGA card.
Legal precedent in the United States has determined that IBM's character ROMs are not subject to copyright protection.

https://cdn.loc.gov/copyright/history/mls/ML-393.pdf

