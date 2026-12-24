#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Checksums of the clean game's bytes at every place the payload patches.

Writes data/clean_sites.json (built into the payload by generate.py). The payload refuses a GT7
whose bytes differ, so a patch never lands on files that were changed before. No game bytes are
stored, only a 64-bit FNV-1a checksum per place.

Needs the plain ELF of the clean PPSA01317 01.710.000 eboot.bin (ps5rs extract) and the patch
objects in build/ (run make first). Run it again after changing a patch:

    python3 tools/clean_sites.py <eboot.elf>
"""
import hashlib
import json
import struct
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT))
from generate import PATCH_SOURCES, object_patch_lines  # noqa: E402

ELF_SHA256 = "e5ee4cb4a1c747bde46ee1536206d012fe6158dabd44c7a1343ca29066ec6a3d"
IMAGE_BASE = 0x400000
PAGE = 0x4000
# Places patched by code in src/config.c: (address, length).
BUILT = [
    (0x00cf434d, 4), (0x00466a44, 4), (0x00466a5c, 4),  # network waits
    (0x00c22060, 71), (0x01c4e7f0, 11), (0x01c4e800, 11), (0x01c4e810, 11), (0x01c4e820, 11),  # display units
    (0x00c21e93, 5), (0x00c21e98, 2),  # language
    (0x03b97047, 10), (0x0430ea10, 44),  # player country
    (0x00df9aa0, 0xc00), (0x059e7d48, 0x2b8),  # career check: code and texts
    (0x02223244, 5), (0x00f0bdd0, 5), (0x00c88640, 5), (0x00a1e92f, 5), (0x038003dd, 7),  # career check: into Offline Mode
    (0x0092190d, 4), (0x00921915, 4), (0x059e7d40, 8),  # aspect ratio
]


def checksum(data):
    value = 0xcbf29ce484222325
    for byte in data:
        value = (value ^ byte) * 0x100000001b3 & 0xffffffffffffffff
    return value


class Image:
    """The ELF as GT7 has it in memory: zeros after each segment, up to its last page."""

    def __init__(self, blob):
        self.blob, self.segments = blob, []
        table, = struct.unpack_from("<Q", blob, 0x20)
        count, = struct.unpack_from("<H", blob, 0x38)
        dynamic = None
        for i in range(count):
            kind, _, offset, address, _, size, memory, _ = struct.unpack_from("<IIQQQQQQ", blob, table + 56 * i)
            if kind == 1:
                self.segments.append((address, offset, size, -(-memory // PAGE) * PAGE))
            elif kind == 2:
                dynamic = offset, size
        tags = dict(struct.unpack_from("<QQ", blob, dynamic[0] + i) for i in range(0, dynamic[1], 16))
        relocations, size = self.offset(tags[7]), tags[8]
        self.relocated = {where for where, _, _ in struct.iter_unpack("<QQq", blob[relocations:relocations + size])}

    def offset(self, rva):
        return next(o + rva - a for a, o, size, _ in self.segments if a <= rva < a + size)

    def read(self, rva, length):
        for address, offset, size, memory in self.segments:
            if address <= rva and rva + length <= address + memory:
                at = rva - address
                data = self.blob[offset + at:offset + min(at + length, size)] if at < size else b""
                # The loader writes 8 bytes at each relocated address: never patch there.
                assert not any(w in self.relocated for w in range(rva - 7, rva + length)), hex(rva)
                return data + bytes(length - len(data))
        raise ValueError(f"{rva:#x} is not in the game's image")


def sites():
    found = set(BUILT)
    for name in PATCH_SOURCES:
        path = ROOT / "build" / f"{name}.o"
        if (ROOT / "patches" / f"{name}.S").exists():
            found |= {(address, len(data)) for address, data in object_patch_lines(path)}
    return sorted(found)


def main():
    blob = Path(sys.argv[1]).read_bytes()
    assert hashlib.sha256(blob).hexdigest() == ELF_SHA256, "not the clean 01.710.000 eboot"
    image = Image(blob)
    lines = [f'  ["{address:08x}", {length}, "{checksum(image.read(address - IMAGE_BASE, length)):016x}"]'
             for address, length in sites()]
    (ROOT / "data/clean_sites.json").write_bytes(("[\n" + ",\n".join(lines) + "\n]\n").encode())
    print(f"{len(lines)} places")


if __name__ == "__main__":
    main()
