#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright (C) 2026-2027 Daniel Balsom
"""Assemble the AT option ROM and package its corresponding XUB source."""
import argparse
import hashlib
import re
import subprocess
import tempfile
from pathlib import Path
from zipfile import ZIP_DEFLATED, ZipFile

HERE = Path(__file__).resolve().parent
SOURCE_TREE = HERE / "source"
BIOS = SOURCE_TREE / "XTIDE_Universal_BIOS"
ROM_SIZE = 8192


def at_options():
    """Use XUB's include paths and AT defines without requiring make."""
    variables = {}
    for line in (BIOS / "makefile").read_text().splitlines():
        match = re.match(r"(\w+)\s*(\+?=)\s*(.*)", line)
        if match:
            name, operation, value = match.groups()
            value = value.partition("#")[0].strip()
            if operation == "+=":
                value = (variables.get(name, "") + " " + value).strip()
            variables[name] = value

    def expand(value):
        return re.sub(r"\$\((\w+)\)", lambda m: expand(variables[m[1]]), value)

    omit = {"MODULE_STRINGS_COMPRESSED", "MODULE_SERIAL", "MODULE_SERIAL_FLOPPY", "MODULE_8BIT_IDE"}
    for path in expand(variables["HEADERS"]).split():
        yield "-I" + path
    for flag in expand(variables["DEFINES_AT"]).split():
        if flag not in omit:
            yield "-D" + flag


def assemble(nasm):
    with tempfile.TemporaryDirectory(prefix="atce-xub-") as temp:
        binary = Path(temp) / "ide_at.bin"
        command = [
            nasm, "Src/Main.asm", "-f", "bin", "-Ox",
            "-D__DATE__=\"2025-02-01\"",  # Keep the ROM identical across builds.
            f"-DBIOS_SIZE={ROM_SIZE}", *at_options(), "-o", str(binary),
        ]
        subprocess.run(command, cwd=BIOS, check=True)
        data = bytearray(binary.read_bytes())

    if data[:3] != bytes.fromhex("55 aa 10") or data[6:12] != b"XUB210":
        raise ValueError("unexpected XUB AT ROM header")

    # ROMVARS for one primary 16-bit IDE channel on IRQ14, booting from A: first.
    if data[0x48:0x4A] != bytes([1, 0]) or data[0x4E:0x54] != bytes.fromhex("f0 01 f0 03 00 0e"):
        raise ValueError("unexpected XUB AT controller configuration")
    if len(data) >= ROM_SIZE:
        raise ValueError("no room for the option ROM checksum")

    data.extend(bytes(ROM_SIZE - len(data)))
    data[-1] = (-sum(data)) & 0xFF
    return data


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--nasm", default="nasm")
    parser.add_argument(
        "--source-archive", type=Path,
        default=HERE.parent.parent / "packaging/xub/xub-r631-source.zip",
        help="destination ZIP for binary distributions",
    )
    args = parser.parse_args()

    data = assemble(args.nasm)
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_bytes(data)
    print(f"{args.output}: {len(data)} bytes, SHA-256 {hashlib.sha256(data).hexdigest()}")

    args.source_archive.parent.mkdir(parents=True, exist_ok=True)
    with ZipFile(args.source_archive, "w", ZIP_DEFLATED) as archive:
        archive.write(__file__, "rebuild_xub.py")
        for path in sorted(SOURCE_TREE.rglob("*")):
            if path.is_file():
                archive.write(path, path.relative_to(HERE))
    print(f"Packaged XUB source in {args.source_archive}")


if __name__ == "__main__":
    main()
