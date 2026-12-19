"""Build both standard VGA targets and check their ROMs and as86 listings."""

import re
import shutil
import subprocess
import tempfile
from pathlib import Path


def check_rom(directory, cpu, debug):
    suffix = (".at" if cpu == 286 else "") + (".debug" if debug else "")
    path = directory / ("VGABIOS-lgpl-latest" + suffix + ".bin")
    rom = path.read_bytes()
    assert len(rom) == 32768 and rom[:3] == b"\x55\xaa\x40", path
    assert sum(rom) % 256 == 0, path

    # Only inspect assembled instructions. Fonts and tables can contain
    # the same bytes, and macro definitions appear without addresses.
    listing = (directory / ("vgabios" + suffix + ".txt")).read_text()
    offsets = re.findall(
        r"^.{6}([0-9A-F]{4}) +[0-9A-F]+ +.*?\b(?:pusha|popa|shl|shr|sar)\b",
        listing, re.MULTILINE)
    opcodes = [rom[int(offset, 16)] for offset in offsets]
    saves = (2 if debug else 1) if cpu == 286 else 0
    assert opcodes.count(0x60) == opcodes.count(0x61) == saves, path
    if cpu == 286:
        assert opcodes.count(0xC0) >= 7, path  # handwritten byte shifts
        assert 0xC1 in opcodes, path           # bcc word shifts
    else:
        assert 0xC0 not in opcodes and 0xC1 not in opcodes, path
    assert 0xD3 in opcodes, path               # variable shift counts
    print(path.name, "OK")


def main():
    root = Path(__file__).resolve().parents[1]
    with tempfile.TemporaryDirectory() as tmp:
        directory = Path(tmp)
        for pattern in ("Makefile", "*.c", "*.h", "at-shifts.sed"):
            for source in root.glob(pattern):
                shutil.copy(source, directory)
        subprocess.run(["make", "-s"], cwd=directory, check=True)
        subprocess.run(["make", "-s", "CPU=286"], cwd=directory, check=True)
        for cpu in (8086, 286):
            for debug in (False, True):
                check_rom(directory, cpu, debug)


if __name__ == "__main__":
    main()
