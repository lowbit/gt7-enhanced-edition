# SPDX-License-Identifier: GPL-3.0-only
"""Offline Mode's code that writes the dealers' list, on an emulated CPU, with the game's own zlib.

    python3 tests/dealers_emu.py <eboot.elf of PPSA01317 01.710.000>   (needs unicorn; part of make test-career-hook)

The patch is read from patches/offline_mode.S; the files are made up. A dealer that opens reads the
list. When there is none, it is written first: whole, or not at all.
"""
import struct
import sys
from pathlib import Path

import unicorn.x86_const as X86
from unicorn import UC_ARCH_X86, UC_HOOK_CODE, UC_MODE_64, Uc

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "tools"))
import dealers  # noqa: E402

BASE, IMAGE_END = 0x400000, 0x7158000
HEAP, STACK, RETURN = 0x20000000, 0x40000000, 0x50000000
OPEN_DEALER, READ_JSON, STACK_GUARD = 0x3f0eb1b, 0x876eb0, 0x55dee90
STUBS = {0x3f0a300: "new", 0x3f0ce30: "free", 0x3f0a3c0: "mkdir", 0x3f0d510: "open", 0x3f0d900: "write",
         0x3f0d870: "fsync", 0x3f0d540: "close", 0x3f0d8b0: "unlink", 0x3f0d480: "memcpy",
         0x3f0d490: "memcpy", 0x3f0d470: "memset", READ_JSON: "read_json"}
ARGUMENTS = [X86.UC_X86_REG_RDI, X86.UC_X86_REG_RSI, X86.UC_X86_REG_RDX]
PATH = "/data/gt7offline/shop_catalog_1710.json"
MISSING, FULL, EXISTS = 0x80020002, 0x8002001c, 0x80020011


def image_of(elf, at):
    blob = Path(elf).read_bytes()
    table, = struct.unpack_from("<Q", blob, 0x20)
    image = bytearray(IMAGE_END)
    for i in range(struct.unpack_from("<H", blob, 0x38)[0]):
        kind, _, offset, address, _, size, _, _ = struct.unpack_from("<IIQQQQQQ", blob, table + 56 * i)
        if kind == 1 and address + size <= IMAGE_END:
            image[address:address + size] = blob[offset:offset + size]
    for address, (_, _, value) in at.items():
        image[address - BASE] = value
    return bytes(image)


class Dealer:
    """One opening of a dealer. room: how many bytes fit on the disk; piece: the most one write takes."""

    def __init__(self, image, files, room=1 << 30, piece=1 << 30, fsync=0, close=0):
        self.files, self.room, self.piece, self.results = files, room, piece, {"fsync": fsync, "close": close}
        self.heap, self.live, self.opened, self.read, self.flags = HEAP + 0x1000, set(), None, None, []
        u = self.u = Uc(UC_ARCH_X86, UC_MODE_64)
        u.mem_map(BASE, IMAGE_END)
        u.mem_write(BASE, image)
        u.mem_map(HEAP, 0x1000000)
        u.mem_write(BASE + STACK_GUARD, struct.pack("<Q", HEAP + 0x800))
        u.mem_map(STACK, 0x100000)
        u.mem_map(RETURN, 0x1000)
        for rva, name in STUBS.items():
            u.mem_write(BASE + rva, b"\xc3")
            u.hook_add(UC_HOOK_CODE, self.library, name, BASE + rva, BASE + rva)
        stack = STACK + 0xff008
        u.mem_write(stack, struct.pack("<Q", RETURN))
        u.reg_write(X86.UC_X86_REG_RSP, stack)
        u.reg_write(X86.UC_X86_REG_RDI, HEAP)
        u.emu_start(BASE + OPEN_DEALER, RETURN)
        self.shown = u.reg_read(X86.UC_X86_REG_RAX) & 0xffffffff
        assert u.reg_read(X86.UC_X86_REG_RSP) == stack + 8 and not self.live and self.opened is None

    def text(self, at):
        return bytes(self.u.mem_read(at, 256)).split(b"\0")[0].decode()

    def library(self, u, address, size, name):
        u.reg_write(X86.UC_X86_REG_RAX, getattr(self, name)(*(u.reg_read(r) for r in ARGUMENTS)) & 0xffffffffffffffff)

    def new(self, size, *_):
        at = (self.heap + 31) & ~31
        self.heap = at + size
        self.live.add(at)
        return at

    def free(self, at, *_):
        self.live.remove(at)
        return 0

    def memcpy(self, to, source, size):
        self.u.mem_write(to, bytes(self.u.mem_read(source, size)))
        return to

    def memset(self, to, value, size):
        self.u.mem_write(to, bytes([value & 255]) * size)
        return to

    def mkdir(self, path, *_):
        assert self.text(path) == PATH.rsplit("/", 1)[0]
        return EXISTS

    def open(self, path, flags, mode):
        assert self.text(path) == PATH and self.opened is None
        if flags & 0x200:  # O_CREAT with O_EXCL
            assert flags == 0xa01 and PATH not in self.files
            self.files[PATH] = b""
        elif PATH not in self.files:
            return MISSING
        self.opened = 7
        return 7

    def write(self, file, data, size):
        assert file == self.opened
        size = min(size, self.piece, self.room - len(self.files[PATH]))
        if not size:
            return FULL - (1 << 32)
        self.files[PATH] += bytes(self.u.mem_read(data, size))
        return size

    def fsync(self, *_):
        return self.results["fsync"]

    def close(self, *_):
        self.opened = None
        return self.results["close"]

    def unlink(self, path, *_):
        assert self.text(path) == PATH
        del self.files[PATH]
        return 0

    def read_json(self, path, *_):
        assert self.text(path) == "/SYSTEM_ROOT" + PATH  # the game's name for the same file
        self.read = self.files[PATH]
        return 1


def main():
    at = dealers.read_patch(dealers.PATCH.read_text(encoding="ascii"))
    image, new = image_of(sys.argv[1], at), dealers.unpack(at)
    files = {}
    dealer = Dealer(image, files)
    assert dealer.shown == 1 and dealer.read == files[PATH] == new
    files = {}
    assert Dealer(image, files, piece=65536).shown and files[PATH] == new
    files = {PATH: b"a list of the player"}
    dealer = Dealer(image, files)
    assert dealer.shown == 1 and dealer.read == files[PATH] == b"a list of the player"
    # The disk is full or lets the write down: no file stays, and the next opening tries again.
    for trouble in ({"room": 0}, {"room": 1}, {"room": len(new) // 2}, {"room": len(new) - 1}, {"fsync": -5}, {"close": -5}):
        files = {}
        dealer = Dealer(image, files, **trouble)
        assert not dealer.shown and dealer.read is None and not files, trouble
        assert Dealer(image, files).shown and files[PATH] == new
    print("dealers: the game writes the list whole or not at all")


if __name__ == "__main__":
    main()
