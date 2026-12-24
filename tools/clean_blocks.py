#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Checksums of the clean game's program in blocks of 64 KiB, for the report of the file cleaner.

Writes data/clean_blocks.json (part of the web page). The page compares an eboot.bin it does not
know with it and says which blocks differ. No game bytes are stored, one CRC-32 for each block.

Needs the plain ELF of the clean PPSA01317 01.710.000 eboot.bin (ps5rs extract):

    python3 tools/clean_blocks.py <eboot.elf>
"""
import base64
import hashlib
import json
import struct
import sys
import zlib
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "tools"))
from clean_sites import ELF_SHA256  # noqa: E402

BLOCK = 0x10000
# The clean copy was made to run on older firmware. An original one (disc or store) differs in exactly these blocks.
ORIGINAL = 0x0, 0x830000, 0x870000, 0x880000, 0x3f00000, 0x55d8000


def segments(elf):
    """(address, bytes) of what the console loads from the file."""
    table, = struct.unpack_from("<Q", elf, 0x20)
    count, = struct.unpack_from("<H", elf, 0x38)
    for i in range(count):
        kind, flags, offset, address, _, size, _, _ = struct.unpack_from("<IIQQQQQQ", elf, table + 56 * i)
        if kind == 1 and flags and size:
            yield address, elf[offset:offset + size]


def main():
    elf = Path(sys.argv[1]).read_bytes()
    assert hashlib.sha256(elf).hexdigest() == ELF_SHA256, "not the clean 01.710.000 eboot"
    out, original, first = [], [], 0
    for address, data in segments(elf):
        crc = b"".join(struct.pack("<I", zlib.crc32(data[at:at + BLOCK])) for at in range(0, len(data), BLOCK))
        out.append({"address": address, "size": len(data), "crc": base64.b64encode(crc).decode()})
        original += [first + (block - address) // BLOCK for block in ORIGINAL if address <= block < address + len(data)]
        first += len(crc) // 4
    (ROOT / "data/clean_blocks.json").write_bytes((json.dumps({"block": BLOCK, "original": original, "segments": out}, indent=1) + "\n").encode())
    print(sum(-(-s["size"] // BLOCK) for s in out), "blocks")


if __name__ == "__main__":
    main()
