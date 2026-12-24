# SPDX-License-Identifier: GPL-3.0-only
"""Offline Mode's code for the dealers' list, on an emulated CPU, with the game's own zlib and JSON reader.

    python3 tests/dealers_emu.py <eboot.elf of PPSA01317 01.710.000>   (needs unicorn and capstone; part of make test-career-hook)

The patch is read from patches/offline_mode.S; the files are made up. A dealer that opens takes the list
from the file in /data, else from the one the payload put into /download0, else from the patch itself,
in memory. So there are cars whatever GT7 can reach. Where it can, it also writes the file, whole or not at all.
"""
import json
import re
import struct
import sys
from multiprocessing import Pool
from pathlib import Path

import unicorn.x86_const as X86
from unicorn import UC_ARCH_X86, UC_HOOK_CODE, UC_MODE_64, Uc

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "tools"))
import dealers  # noqa: E402
from emulated_avx import BASE, Avx  # noqa: E402

IMAGE_END = 0x7158000
HEAP, HEAP_SIZE, STACK, RETURN = 0x20000000, 0x4000000, 0x40000000, 0x50000000
OPEN_DEALER, ALLOCATE, READ_FILE, READ_TEXT = 0x3f0e844, 0x1f95e0, 0x876eb0, 0x1f6940
LOG_ABOUT, LOG = 0x17cc9c0, 0x70c520
READ_LIST = 0x3f0eb1b, 0x3f0eb7d  # the patch's own code, up to its ret
KEPT = [X86.UC_X86_REG_RBX, X86.UC_X86_REG_RBP, X86.UC_X86_REG_R12, X86.UC_X86_REG_R13, X86.UC_X86_REG_R14, X86.UC_X86_REG_R15, X86.UC_X86_REG_RSP]
READER = 0x1f4000, 0x1f9000  # the code around READ_TEXT
MEMBER, STACK_GUARD = 0xb0be2f, 0x55dee90
LIBRARY = range(0x3f0a200, 0x3f0e720, 0x10)
STUBS = {0x3f0a300: "new", 0x3f0ce30: "free", 0x3f0a2a0: "free", 0x3f0a650: "free", 0x3f0a3c0: "mkdir", 0x3f0d510: "open",
         0x3f0d900: "write", 0x3f0d870: "fsync", 0x3f0d540: "close", 0x3f0d8b0: "unlink", 0x3f0d480: "memcpy",
         0x3f0d490: "memcpy", 0x3f0d470: "memset", 0x3f0d4a0: "gettimeofday", 0x3f0a310: "strlen", 0x3f0a550: "atof", 0x3f0a540: "strncmp", 0x3f0a4c0: "memcmp", 0x3f0a3b0: "strtoull", ALLOCATE: "allocate", READ_FILE: "read_file", LOG_ABOUT: "nothing", LOG: "nothing"}
ARGUMENTS = [X86.UC_X86_REG_RDI, X86.UC_X86_REG_RSI, X86.UC_X86_REG_RDX]
FILE, COPY = "/data/gt7offline/shop_catalog_1710.json", "/download0/shop_catalog_1710.json"
MISSING, REFUSED, FULL, EXISTS = 0x80020002, 0x8002000d, 0x8002001c, 0x80020011
# The game's numbers for the names in the list, from the code at OPEN_DEALER
USED, LEGEND, SHOP, CARS = 0x18, 0x28, 0x3a, 0x4a


def image_of(elf, at):
    """The patched game as it is in memory at BASE."""
    blob = Path(elf).read_bytes()
    table, = struct.unpack_from("<Q", blob, 0x20)
    image, segments, tags = bytearray(IMAGE_END), [], {}
    for i in range(struct.unpack_from("<H", blob, 0x38)[0]):
        kind, _, offset, address, _, size, _, _ = struct.unpack_from("<IIQQQQQQ", blob, table + 56 * i)
        if kind == 1:
            segments.append((address, offset, size))
            if address + size <= IMAGE_END:
                image[address:address + size] = blob[offset:offset + size]
        elif kind == 2:
            tags = dict(struct.unpack_from("<QQ", blob, offset + i) for i in range(0, size, 16))
    relocations = next(offset + tags[7] - address for address, offset, size in segments if address <= tags[7] < address + size)
    for where, how, value in struct.iter_unpack("<QQq", blob[relocations:relocations + tags[8]]):
        if how == 8:  # an address in the game
            struct.pack_into("<Q", image, where, BASE + value)
    for address, (_, _, value) in at.items():
        image[address - BASE] = value
    return bytes(image)


class Dealer(Avx):
    """One opening of a dealer. folders: what GT7 can reach; refused: files it may not open;
    room: how many bytes fit on the disk; piece: the most one write takes; now: seconds since 1970;
    memory: the largest piece GT7 can get; spoiled: the packed list in the patch is damaged."""

    def __init__(self, image, files, folders=("/data", "/data/gt7offline", "/download0"), refused=(), room=1 << 30,
                 piece=1 << 30, fsync=0, close=0, now=1_798_000_000, memory=1 << 30, spoiled=False):
        self.memory, self.entered, self.returned = memory, None, False
        self.files, self.folders, self.refused, self.room, self.piece = files, set(folders), refused, room, piece
        self.results, self.now = {"fsync": fsync, "close": close}, now
        self.heap, self.live, self.opened, self.read = HEAP + 0x1000, {}, None, []
        u = Uc(UC_ARCH_X86, UC_MODE_64)
        self.start_avx(u, image)
        self.step_only(u, *READER)
        u.mem_map(BASE, IMAGE_END)
        u.mem_write(BASE, image)
        if spoiled:
            u.mem_write(dealers.LIST + 5000, bytes(16))
        u.hook_add(UC_HOOK_CODE, self.registers, None, BASE + READ_LIST[0], BASE + READ_LIST[1])
        u.mem_map(HEAP, HEAP_SIZE)
        u.mem_write(BASE + STACK_GUARD, struct.pack("<Q", HEAP + 0x800))
        u.mem_map(STACK, 0x100000)
        u.mem_map(RETURN, 0x1000)
        for rva in LIBRARY:
            u.mem_write(BASE + rva, b"\xc3")
        u.hook_add(UC_HOOK_CODE, self.library, None, BASE + LIBRARY[0], BASE + LIBRARY[-1] + 15)
        for rva in (ALLOCATE, READ_FILE, LOG_ABOUT, LOG):
            u.mem_write(BASE + rva, b"\xc3")
            u.hook_add(UC_HOOK_CODE, self.library, None, BASE + rva, BASE + rva)
        self.list = HEAP + 0x100
        self.shown = self.call(OPEN_DEALER, 0, self.list) & 0xff
        assert self.opened is None and self.returned

    def registers(self, u, address, *_):
        """What the game has in its registers is the same after the patch's code."""
        now = [u.reg_read(r) for r in KEPT]
        if address == BASE + READ_LIST[0]:
            self.entered = now
        elif address == BASE + READ_LIST[1]:
            assert now == self.entered, "a register is lost"
            self.returned = True

    def call(self, rva, *arguments):
        u, stack = self.u, STACK + 0xff008
        u.mem_write(stack, struct.pack("<Q", RETURN))
        u.reg_write(X86.UC_X86_REG_RSP, stack)
        for register, value in zip(ARGUMENTS, arguments):
            u.reg_write(register, value)
        u.emu_start(BASE + rva, RETURN)
        assert u.reg_read(X86.UC_X86_REG_RSP) == stack + 8
        return u.reg_read(X86.UC_X86_REG_RAX)

    def cars(self, dealer):
        """How many cars the dealer offers."""
        cars = self.call(MEMBER, self.call(MEMBER, self.call(MEMBER, self.list, dealer), SHOP), CARS)
        kind, _, vector = struct.unpack("<IIQ", self.u.mem_read(cars, 16))
        first, last = struct.unpack("<QQ", self.u.mem_read(vector, 16))
        assert kind == 5 and not (last - first) % 0x18
        return (last - first) // 0x18

    def text(self, at):
        return bytes(self.u.mem_read(at, 256)).split(b"\0")[0].decode()

    def library(self, u, address, size, _):
        name = STUBS.get(address - BASE)
        assert name, f"the game calls {address - BASE:#x}"
        assert u.reg_read(X86.UC_X86_REG_RSP) % 16 == 8
        result = getattr(self, name)(*(u.reg_read(r) for r in ARGUMENTS))
        if result is not None:
            u.reg_write(X86.UC_X86_REG_RAX, result & 0xffffffffffffffff)

    def nothing(self, *_):
        return 0

    def new(self, size, *_):
        if size > self.memory:
            return 0
        at = (self.heap + 31) & ~31
        self.heap = at + size
        assert self.heap < HEAP + HEAP_SIZE
        self.live[at] = size
        self.u.mem_write(at, b"\xaa" * size)  # what was there before
        return at

    def allocate(self, alignment, size, *_):
        assert alignment <= 32
        return self.new(size)

    def free(self, at, *_):
        if at:
            del self.live[at]
        return 0

    def memcpy(self, to, source, size):
        self.u.mem_write(to, bytes(self.u.mem_read(source, size)))
        return to

    def memset(self, to, value, size):
        self.u.mem_write(to, bytes([value & 255]) * size)
        return to

    def strlen(self, at, *_):
        size = 0
        while (part := bytes(self.u.mem_read(at + size, 16))).find(0) < 0:
            size += 16
        return size + part.find(0)

    def atof(self, at, *_):
        number = re.match(rb"[-+.0-9eE]*", bytes(self.u.mem_read(at, 32)))[0]
        self.u.reg_write(X86.UC_X86_REG_XMM0, int.from_bytes(struct.pack("<d", float(number)), "little"))

    def strtoull(self, at, end, base):
        assert not end and base == 10
        return int(re.match(rb"-?[0-9]*", bytes(self.u.mem_read(at, 32)))[0])

    def memcmp(self, one, other, size):
        one, other = (bytes(self.u.mem_read(at, size)) for at in (one, other))
        return (one > other) - (one < other)

    def strncmp(self, one, other, size):
        one, other = (bytes(self.u.mem_read(at, size)).split(b"\0")[0] for at in (one, other))
        return (one > other) - (one < other)

    def gettimeofday(self, at, *_):
        self.u.mem_write(at, struct.pack("<QQ", self.now, 0))
        return 0

    def mkdir(self, path, *_):
        path = self.text(path)
        assert path == FILE.rsplit("/", 1)[0]
        if path in self.folders:
            return EXISTS
        if path.rsplit("/", 1)[0] not in self.folders:
            return MISSING
        self.folders.add(path)
        return 0

    def open(self, path, flags, mode):
        path = self.text(path)
        assert path in (FILE, COPY) and self.opened is None
        if path in self.refused:
            return REFUSED
        if path.rsplit("/", 1)[0] not in self.folders:
            return MISSING
        if flags & 0x200:  # O_CREAT with O_EXCL
            assert path == FILE and flags == 0xa01 and path not in self.files
            self.files[path] = b""
        elif path not in self.files:
            return MISSING
        self.opened = 7
        return 7

    def write(self, file, data, size):
        assert file == self.opened
        size = min(size & 0xffffffff, self.piece, self.room - len(self.files[FILE]))
        if not size:
            return FULL - (1 << 32)
        self.files[FILE] += bytes(self.u.mem_read(data, size))
        return size

    def fsync(self, *_):
        return self.results["fsync"]

    def close(self, *_):
        self.opened = None
        return self.results["close"]

    def unlink(self, path, *_):
        assert self.text(path) == FILE
        del self.files[FILE]
        return 0

    def read_file(self, path, where, *_):
        """The game's loader brings the file, its reader of a JSON text does the rest."""
        path = self.text(path)
        assert path.startswith("/SYSTEM_ROOT/")  # the game's name for the same file
        path = path.removeprefix("/SYSTEM_ROOT")
        self.read.append(path)
        at = HEAP + HEAP_SIZE - 0x400000
        self.u.mem_write(at, self.files[path] + b"\0")
        self.u.mem_write(HEAP + 0x700, struct.pack("<Q", at))
        for register, value in zip(ARGUMENTS, (where, HEAP + 0x700, 0)):
            self.u.reg_write(register, value)
        self.u.reg_write(X86.UC_X86_REG_RIP, BASE + READ_TEXT)


def own_list(new):
    """A list a player made: only as many cars as a dealer offers at a time."""
    shops = json.loads(new)
    for dealer, count in (("used_car_dealer", 30), ("legend_car_dealer", 12)):
        shop = shops[dealer]["online_car_shop"]
        shop["cars"] = shop["cars"][:count]
    return dealers.written(shops)


AT = dealers.read_patch(dealers.PATCH.read_text(encoding="ascii"))
NEW = dealers.unpack(AT)
OWN, CUT = own_list(NEW), NEW[:5000]
NO_DATA = {"folders": ("/download0",)}
# (what it is, files there are, what is different, which file is read, the files after it)
CASES = [
    ("no file yet: GT7 writes it", {}, {}, [], {FILE: NEW}),
    ("in small pieces, the folder is new", {}, {"piece": 65536, "folders": ("/data",)}, [], {FILE: NEW}),
    ("a file: it counts, and stays", {FILE: OWN}, {}, [FILE], {FILE: OWN}),
    ("no /data (no ShadowMountPlus): from memory", {}, NO_DATA, [], {}),
    ("no /data, no /download0", {}, {"folders": ()}, [], {}),
    ("/data that GT7 may not use", {FILE: OWN}, {"refused": (FILE,)}, [], {FILE: OWN}),
    ("no /data, the player's list in /download0", {COPY: OWN}, NO_DATA, [COPY], {COPY: OWN}),
    ("the file in /data goes before it", {FILE: OWN, COPY: CUT}, {}, [FILE], {FILE: OWN, COPY: CUT}),
    ("both broken: from memory", {FILE: CUT, COPY: CUT}, {}, [FILE, COPY], {FILE: CUT, COPY: CUT}),
    # The disk is full or lets the write down: no file stays, and there are cars all the same.
    ("disk full", {}, {"room": 0}, [], {}),
    ("disk full before the last byte", {}, {"room": len(NEW) - 1}, [], {}),
    ("fsync fails", {}, {"fsync": -5}, [], {}),
    ("close fails", {}, {"close": -5}, [], {}),
]
# No list at all: the dealer says so, and nothing is written.
NO_CARS = [
    ("no memory", {}, {"memory": 100000}, [], {}),
    ("the packed list is damaged", {}, {"spoiled": True}, [], {}),
]


def run(number):
    name, files, how, read, after = (CASES + NO_CARS)[number]
    dealer = Dealer(image_of(sys.argv[1], AT), dict(files), **how)
    if number < len(CASES):
        assert dealer.shown == 1 and (dealer.cars(USED), dealer.cars(LEGEND)) == (30, 12), name
    else:
        assert dealer.shown == 0, name
    assert dealer.read == read and dealer.files == after, name
    # The list's text is given back.
    assert not any(size > 100000 for size in dealer.live.values()), name
    return name


def main():
    with Pool() as pool:
        for name in pool.imap(run, range(len(CASES + NO_CARS))):
            print(f"dealers: {name}")
    print(f"dealers: cars in {len(CASES)} cases, none in {len(NO_CARS)}")


if __name__ == "__main__":
    main()
