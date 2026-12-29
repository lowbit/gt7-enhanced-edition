# SPDX-License-Identifier: GPL-3.0-only
"""Runs the career check on an emulated CPU, inside the patched game image.

Real code: the check, Offline Mode's mount routine and record filter, the game's own reader and
loader of the online save, its login thread and its writer of the online save. Made up: the system
libraries, the records (38, as in the game) and all save contents. Code pages are execute-only, as
on the console, and what a library leaves in the unused part of rax is rubbish.

    make test-career-hook ELF=<eboot.elf of PPSA01317 01.710.000>   (needs unicorn and capstone)

More arguments are real saves (memory.dat, gt7save.bin), which are only read into memory:

    python3 tests/career_hook_emu.py <eboot.elf> <save> ...

BUILD=<folder> takes offline_mode.o and career_hook_blob.h from another build. PART=2/4 does the
second quarter of the starts, so that several runs side by side share the work.
"""
import os
import re
import struct
import sys
from pathlib import Path

from unicorn import (UC_ARCH_X86, UC_HOOK_CODE, UC_HOOK_MEM_INVALID, UC_HOOK_MEM_WRITE, UC_MODE_64,
                     UC_PROT_EXEC, UC_PROT_READ, UC_PROT_WRITE, Uc, UcError)
from unicorn.x86_const import (UC_X86_REG_FS_BASE, UC_X86_REG_R12, UC_X86_REG_R13, UC_X86_REG_R14, UC_X86_REG_R15,
                               UC_X86_REG_RAX, UC_X86_REG_RBP, UC_X86_REG_RBX, UC_X86_REG_RCX, UC_X86_REG_RDI,
                               UC_X86_REG_RDX, UC_X86_REG_RIP, UC_X86_REG_RSI, UC_X86_REG_RSP)

ROOT = Path(__file__).resolve().parent.parent
BUILD = Path(os.environ.get("BUILD", ROOT / "build"))
sys.path.insert(0, str(ROOT))
from generate import object_patch_lines  # noqa: E402
from emulated_avx import Avx  # noqa: E402

BASE, TEXT_END, IMAGE_END = 0x400000, 0x3f10000, 0x7158000
LIB, HEAP, STACK, STACK_SIZE = 0x20000000, 0x30000000, 0x40000000, 0x40000
RELOCATIONS = 0x7169d10 - 0x7156ed0 + 0x5d22ed0  # file offset
SAVED = [UC_X86_REG_RBX, UC_X86_REG_RBP, UC_X86_REG_R12, UC_X86_REG_R13, UC_X86_REG_R14, UC_X86_REG_R15]
STATE = 0x7156ec8
FIELDS = ("step saving user load online import_ answer dialog loaded_ms online_ms answered_ms done_ms blocked reading").split()  # reading: all_records and own_styles
NOT_FOUND, USER = 0x809f0008, 0x1a2b3c4d
NAMES = {0: "BRCRPLY", 1: "CARCOLIV", 4: "CARDICIV", 5: "CUSSTSIV", 7: "DATALOGGER", 8: "ETMTIV", 10: "EVTRECIV", 12: "FVTDCAL", 13: "GAMECTX",
         14: "GMSTATS", 16: "GARAGE", 17: "INVITEIV", 19: "GIFTIV", 21: "LRDTINV", 23: "LCLRKG", 24: "LRTTINV", 26: "MLSTNACV", 27: "MISC",
         28: "OPTION", 29: "PAINTIV", 31: "PPRECIV", 33: "PROGRESS", 34: "QSTARCIV", 37: "QUEST", 38: "RACEASST", 39: "RESID", 40: "SCAPES",
         41: "STGDBK", 44: "STOCKPIV", 45: "DRIVERIV", 46: "DRFILEIV", 48: "LIVERYIV", 51: "STYLEIV", 53: "VCIV", 55: "WHEELIV", 57: "BCWLIV",
         58: "LCWLIV", 59: "UCWLIV"}
KIND2 = (46, 48)
# The versions that this GT7 gives its records, from the check of the page.
OWN = {name: int(version) for name, version in re.findall(r'\{"(\w+)", (\d+)\}', (ROOT / "src/career.c").read_text())}
EXTRAS = [45, 46, 48, 51]
BESIDE = [45, 46, 48]  # with an offline save, which has the styles of its own cars
NO_FILES = {46: [-9], 48: [-9]}


def size_of(i):
    return 0x40 + i * 8


def fresh(i):
    """A record of a career that has just begun."""
    return bytes([0xF0]) + bytes(0x20 + i)


def body(i, mark, more=0):
    """more: that much newer than this GT7."""
    data = bytes([mark]) + bytes((i * 7 + k) & 255 for k in range(size_of(i) - 1))
    return data[:4] + struct.pack(">H", OWN[NAMES[i]] + more) + data[6:]


def offline_save(mark=0xA0, skip=(), change=None):
    out = b""
    for i in NAMES:
        if i in skip:
            continue
        data = b"" if i in KIND2 else body(i, mark)
        out += struct.pack("<IIiI", i, 2 if i in KIND2 else 0, -1 if i in KIND2 else 1, len(data)) + bytes(8) + NAMES[i].encode().ljust(32, b"\0") + data
    return change(out) if change else out


NEEDED = (10, 13, 14, 16, 33, 37, 41)  # CAREER_NEEDED


def online_save(skip=(), larger=None, change=None):
    out = b""
    for i in NAMES:
        if i in KIND2 or i in skip or len(NAMES[i]) > 8:
            continue
        data = (change or {}).get(i, body(i, 0xB0)) + (b"x" * 8 if i == larger else b"")
        out += struct.pack("<I", len(data)) + NAMES[i].encode().ljust(8, b"\0") + data
    return out + bytes(64)


# As a console that was online writes it: 40 characters of an account at 0x5c.
QUEUE = b"BQDT\0\x25" + bytes(0x55) + b"\x28" + b"0123456789abcdef0123456789abcdef01234567" + bytes(12)


def played_online(records):
    return struct.pack("<I", len(QUEUE)) + b"BATCHQUE" + QUEUE + records


def split_offline(save):
    """{index: (flag, body)} of an offline save."""
    out, at = {}, 0
    while at < len(save):
        i, _, flag, n = struct.unpack_from("<IIiI", save, at)
        out[i] = flag, save[at + 56:at + 56 + n]
        at += 56 + n
    return out


def split(save):
    """[(name, body)] of an online save."""
    out, at = [], 0
    while at + 12 <= len(save) and struct.unpack_from("<I", save, at)[0]:
        n, = struct.unpack_from("<I", save, at)
        out.append((save[at + 4:at + 12].rstrip(b"\0").decode(), save[at + 12:at + 12 + n]))
        at += 12 + n
    return out


# Where the login thread can get in between: a call by the game or the check, from these places, for the n-th time.
THREAD = {
    "before the online records are read": ("mutex_lock", 0x888530, 0x889000, 1),
    "right after they were read": ("process_time", 0, TEXT_END, 2),
    "before the game takes them": ("mutex_lock", 0x889ec0, 0x88a400, 1),
    "while the question is open": ("dialog_update", 0, TEXT_END, 1),
}


class Stop(Exception):
    pass


def build_image(path, check=True, without=None):
    """The patched game: with the career check or without, and without the one patch at that place."""
    blob = Path(path).read_bytes()
    image = bytearray(IMAGE_END)
    table, = struct.unpack_from("<Q", blob, 0x20)
    for i in range(struct.unpack_from("<H", blob, 0x38)[0]):
        kind, _, offset, address, _, size, _, _ = struct.unpack_from("<IIQQQQQQ", blob, table + 56 * i)
        if kind == 1 and address < 0x7156ed0:
            image[address:address + size] = blob[offset:offset + size]
    # Pointers inside the image, as the loader leaves them (the table lies behind the image).
    for where, info, addend in struct.iter_unpack("<QQq", blob[RELOCATIONS:RELOCATIONS + 0xc0fb28]):
        if info == 8:
            struct.pack_into("<Q", image, where, BASE + addend)
    patches = [(at, data) for at, data in object_patch_lines(BUILD / "offline_mode.o") if at != BASE + (without or 0)]
    if not check:
        for at, data in patches:
            image[at - BASE:at - BASE + len(data)] = data
        return bytes(image)
    header = (BUILD / "career_hook_blob.h").read_text()
    for name, at in (("career_code", 0x9f9aa0), ("career_data", 0x55e7d48)):
        text = re.search(name + r"\[\w+\]=\{([\d,]+)\}", header).group(1)
        patches.append((BASE + at, bytes(map(int, text.split(",")))))
    for at, text in re.findall(r"\{0x([0-9a-f]{8})u,\d,\{([\d,]+)\}\}", header):
        if int(at, 16) != BASE + (without or 0):
            patches.append((int(at, 16), bytes(map(int, text.split(",")))))
    for at, data in patches:
        image[at - BASE:at - BASE + len(data)] = data
    return bytes(image)


class Game(Avx):
    """One start of GT7: CreateInitialUserData, the login thread, and what is then written to the online save."""

    def __init__(self, image, offline=None, online=None, mount=None, buttons=(), refuse=(), users=(), import_users=(), had=(), restore=(), make_error=None, anyway=(0, ()), sdmem_fails=0, dialog_error=0,
                 waits=400, reload_during_import=False, network=0, real_offline=False, files=None, account=b"", thread=None, room=0, newer_files=()):
        self.newer_files = newer_files  # a newer GT7 wrote these
        self.offline, self.online, self.mount_errors = offline, online, list(mount or [])
        self.buttons, self.refuse, self.sdmem_fails, self.dialog_error = list(buttons), set(refuse), sdmem_fails, dialog_error
        self.waits, self.reload = waits, reload_during_import
        self.taken, self.shown, self.saves, self.mounted, self.locks, self.clock, self.at, self.live = [], [], 0, 0, 0, 1000, 0, set()
        self.dialog, self.error_dialogs, self.network = 0, 0, network
        self.files = {i: list((files or {}).get(i, [0])) for i in KIND2}  # what each mount of the livery and driver file gives; the last for ever
        self.file_mounts, self.copies, self.account = 0, set(), account
        self.thread, self.paused, self.depth, self.stepping = thread and list(THREAD[thread]), None, 0, False
        self.own = {}  # the livery and the driver file, once they were written
        self.now = {i: fresh(i) for i in NAMES}  # what the game has in memory
        stored = dict(split(online or b""))
        self.real = len(stored.get("GARAGE", b"")) > size_of(16) + 8  # a save from a console
        self.sizes = {i: max(size_of(i), len(stored.get(NAMES[i], b"")) if self.real else 0) for i in NAMES}
        if real_offline:
            self.real = True
            self.sizes = {i: max(size_of(i), len(data)) for i, (_, data) in split_offline(offline).items()}
        self.written = None
        u = self.u = Uc(UC_ARCH_X86, UC_MODE_64)
        text = BASE + TEXT_END
        u.mem_map(BASE, TEXT_END)
        u.mem_write(BASE, image[:TEXT_END])
        u.mem_protect(BASE, TEXT_END, UC_PROT_EXEC)
        u.mem_map(text, 0x5078000 - TEXT_END, UC_PROT_READ | UC_PROT_WRITE)
        u.mem_write(text, image[TEXT_END:0x5078000])
        u.mem_map(BASE + 0x5078000, IMAGE_END - 0x5078000, UC_PROT_READ | UC_PROT_WRITE)
        u.mem_write(BASE + 0x5078000, image[0x5078000:])
        u.mem_map(LIB, 0x10000, UC_PROT_READ | UC_PROT_EXEC)
        u.mem_write(LIB, b"\xc3" * 0x10000)
        u.mem_map(HEAP, 0x4000000, UC_PROT_READ | UC_PROT_WRITE)
        u.mem_map(STACK, 2 * STACK_SIZE, UC_PROT_READ | UC_PROT_WRITE)
        self.heap = HEAP + 0x1000
        u.reg_write(UC_X86_REG_FS_BASE, HEAP + 0x800)
        self.functions = {}
        # Every import slot leads to a named function here or to "missing".
        for stub in range(0x3f0a200, 0x3f0e720, 0x10):
            if image[stub:stub + 2] == b"\xff\x25":
                slot = stub + 6 + struct.unpack_from("<i", image, stub + 2)[0]
                index = len(self.functions)
                self.functions[LIB + index * 16] = IMPORTS.get(stub, f"missing_{stub:x}")
                self.w64(BASE + slot, LIB + index * 16)
        # The dump's own detour around sceSaveDataMount3 calls through the slot.
        index = len(self.functions)
        self.functions[LIB + index * 16] = "sd_mount"
        self.w64(BASE + 0x55dff00, LIB + index * 16)
        guard = self.new(8)
        for site in (0x888544, 0x889ed8, 0x833a91, 0x833cf1, 0x88b719):
            self.w64(BASE + site + 7 + struct.unpack_from("<i", image, site + 3)[0], guard)
        self.entries = {BASE + k: v for k, v in GAME.items()}
        for at in self.entries:
            u.mem_write(at, b"\xc3")
        # Where the game waits for the thread that reads a livery or driver file, that thread's code runs: 0x8348d0(work, 3).
        at = BASE + 0xa6ff20
        u.mem_write(at, bytes.fromhex("488b7f08be03000000e9") + struct.pack("<i", BASE + 0x8348d0 - at - 14))
        self.records = {}
        vtable = self.new(0xa0)
        for offset, name in {0x18: "rec_version", 0x28: "rec_name", 0x30: "rec_kind", 0x48: "rec_pack", 0x50: "rec_pack2", 0x58: "rec_parts2",
                             0x90: "rec_changed", 0x60: "rec_take", 0x68: "rec_take2", 0x70: "rec_load2", 0x78: "rec_size",
                             0x80: "rec_size2", 0x98: "rec_done2"}.items():
            index = len(self.functions)
            self.functions[LIB + index * 16] = name
            self.w64(vtable + offset, LIB + index * 16)
        for i in NAMES:
            record = self.new(16)
            self.w64(record, vtable)
            self.records[i] = record
        self.record_names = {i: self.bytes_(n.encode() + b"\0") for i, n in NAMES.items()}
        # The object that holds the online records, the manager of the online save and that of the kind 2 saves.
        self.object = self.new(0x1f00)
        head = self.new(0x40)
        for offset in (0, 8, 16):
            self.w64(head + offset, head)
        u.mem_write(head + 0x18, b"\1\1")
        self.w64(self.object + 0x1ec8, head)
        manager, self.file, inner, second, state = self.new(0x40), self.new(0x100), self.new(0x700), self.new(0x40), self.new(0x200)
        self.w64(manager + 8, self.file)
        self.w64(self.file + 8, inner)
        self.w64(inner + 0x698, self.new(0x20))
        room = room or max(0x20000, len(self.online) + 0x1000 if self.real else 0)
        self.buffer = self.new(room)
        self.w64(self.file + 0x28, room)
        self.w64(self.file + 0x30, self.buffer)
        self.w64(self.file + 0x38, sum(12 + len(b) for _, b in split(online or b"")))  # as 0x834dc0 counts it
        self.w64(second + 8, state)
        self.second = state
        self.w64(state + 8, inner)
        self.w64(inner + 8, self.new(0x20))
        self.w64(state + 0x10, self.new(0x2b0))
        self.w64(BASE + 0x66ea270, self.object)
        self.w64(BASE + 0x67c1390, manager)
        self.w64(BASE + 0x67c13a8 + 8, second)
        self.w64(BASE + 0x67c13b0, second)
        def string(at, text=b""):
            u.mem_write(at, text.ljust(16, b"\0") + struct.pack("<QQ", len(text), 15))
        string(self.object + 0x1ea8, b"BATCHQUE")
        for i in range(61):
            slot = self.object + 0x20 + i * 0x80
            string(slot + 8, NAMES.get(i, "").encode())
            string(slot + 0x28, NAMES.get(i, "").encode())
            u.mem_write(slot + 0x60, struct.pack("<I", 2 if i in KIND2 else 0))
        # The queue of the login thread. Offline Mode sets "signed in" (+0x11).
        self.queue, self.queue_data, self.stays = self.new(0x130), self.new(0x100), 0
        u.mem_write(self.queue + 0x11, b"\1")
        u.mem_write(self.queue + 0x14, struct.pack("<i", -1))
        for at in (0x48, 0x68, 0x88, 0xa8, 0xc8):
            string(self.queue + at)
        string(self.queue_data + 0x60)
        clear = self.new(0x18)
        self.functions[LIB + len(self.functions) * 16] = "nothing"
        self.w64(clear + 0x10, LIB + (len(self.functions) - 1) * 16)
        self.w64(self.queue_data, clear)
        self.w64(self.queue + 0x128, self.queue_data)
        self.w64(BASE + 0x6b976c0, self.queue)
        # Who plays, and the list of what the queue has under way (empty).
        self.user = self.new(0x20)
        inner = self.new(0x1e00)
        self.w64(self.user + 0x18, inner)
        string(inner + 0x1cf0)
        self.w64(BASE + 0x66ea160, self.new(0x40))
        # CareerChoices: the users, and which of them are in each of the four lists.
        known = list(dict.fromkeys([*users, *import_users, *had, *restore]))
        lists = [sum(1 << known.index(x) for x in dict.fromkeys(l)) for l in (users, import_users, had, restore)]
        u.mem_write(BASE + 0x55e7d48, struct.pack("<16IQI4H", *known, *[0] * (16 - len(known)), sum(1 << i for i in anyway[1]), anyway[0], *lists))
        self.make_error, self.steps, self.made = make_error or {}, [], False
        u.hook_add(UC_HOOK_CODE, self.library, begin=LIB, end=LIB + 0xffff)
        for at in self.entries:
            u.hook_add(UC_HOOK_CODE, self.library, begin=at, end=at)
        u.hook_add(UC_HOOK_MEM_INVALID, self.fault)
        u.hook_add(UC_HOOK_MEM_WRITE, self.write, begin=BASE, end=BASE + IMAGE_END)
        self.image_writes = set()
        self.trace = []
        self.start_avx(u, image)

    # memory helpers
    def new(self, size):
        at = (self.heap + 31) & ~31
        self.heap = at + size
        return at

    def bytes_(self, data):
        at = self.new(len(data))
        self.u.mem_write(at, data)
        return at

    def w64(self, at, value):
        self.u.mem_write(at, struct.pack("<Q", value & 0xffffffffffffffff))

    def r64(self, at):
        return struct.unpack("<Q", self.u.mem_read(at, 8))[0]

    def r32(self, at):
        return struct.unpack("<I", self.u.mem_read(at, 4))[0]

    def text(self, at):
        out = b""
        while not out.endswith(b"\0"):
            out += bytes(self.u.mem_read(at + len(out), 1))
        return out[:-1].decode()

    # hooks
    def fault(self, u, access, address, size, value, data):
        self.error = f"memory access {access} at {address:#x} from {u.reg_read(UC_X86_REG_RIP) - BASE:#x}"
        return False

    def write(self, u, access, address, size, value, data):
        self.image_writes.add(address - BASE)

    def library(self, u, address, size, data):
        name = self.functions.get(address) or self.entries.get(address)
        if not name or self.error or self.paused:
            return
        if self.thread and self.thread[0] == name and self.thread[1] <= self.r64(u.reg_read(UC_X86_REG_RSP)) - BASE < self.thread[2]:
            self.thread[3] -= 1
            if not self.thread[3]:
                self.paused = address
                u.emu_stop()
                return
        try:
            sp = u.reg_read(UC_X86_REG_RSP)
            assert sp % 16 == 8, f"stack not aligned at {name}"
            args = [u.reg_read(r) for r in (UC_X86_REG_RDI, UC_X86_REG_RSI, UC_X86_REG_RDX, UC_X86_REG_RCX)]
            self.trace = self.trace[-7:] + [f"{name}<-{self.r64(sp) - BASE:#x}"]
            method = getattr(self, name, None)
            assert method, name
            result = method(*args[:method.__code__.co_argcount - 1])
            result = (result or 0) & 0xffffffffffffffff
            if name in FLAGS:
                result = 0xdeadbeefdeadbe00 | result
            elif name not in WIDE:
                result = 0xdeadbeef00000000 | result & 0xffffffff
            u.reg_write(UC_X86_REG_RAX, result)
            for r in (UC_X86_REG_RCX, UC_X86_REG_RDX, UC_X86_REG_RSI, UC_X86_REG_RDI):
                u.reg_write(r, 0xdead0000dead)  # callers may not rely on these
        except Stop:
            self.stopped = True
            u.emu_stop()
        except AssertionError as e:
            self.error = f"{name}: {e}"
            u.emu_stop()

    # system libraries
    def mutex_lock(self, m): self.locks += 1
    def mutex_unlock(self, m): self.locks -= 1; assert self.locks >= 0
    def op_new(self, n): at = self.new(n); self.live.add(at); return at
    def op_delete(self, p): assert not p or p in self.live, "free of unknown memory"; self.live.discard(p)
    def op_delete_sized(self, p): self.op_delete(p)
    def strlen(self, s): return len(self.text(s))
    def memcpy(self, to, src, n): self.u.mem_write(to, bytes(self.u.mem_read(src, n))) if n else None; return to
    def memset(self, to, v, n): self.u.mem_write(to, bytes([v & 255]) * n) if n else None; return to
    def memcmp(self, a, b, n): return int(self.u.mem_read(a, n) != self.u.mem_read(b, n)) if n else 0
    def usleep(self, us): pass
    def time_counter(self): self.clock += 1; return self.clock * 1000
    def process_time(self): self.clock += 1; return self.clock * 1000
    def initial_user(self, out): self.u.mem_write(out, struct.pack("<I", USER))
    def sd_init(self): pass
    def sd_mount(self, param, result):
        mode = self.r32(param + 0x20)
        assert mode in (1, 0x21) and not self.mounted
        assert self.r32(param) == USER and self.text(self.r64(param + 8)) == "gt7offline" and self.r64(param + 0x10) == 0x400
        if mode == 0x21:  # and make it when there is none
            assert self.offline is None and self.r32(param + 0x90) == 0x77
            self.steps.append("mount")
            if "mount" in self.make_error:
                return self.make_error["mount"]
            self.made, self.mounted = True, 1
            self.u.mem_write(result, b"/savedata7\0")
            return 0
        if self.mount_errors:
            return self.mount_errors.pop(0)
        if self.offline is None:
            return NOT_FOUND
        self.mounted += 1
        self.u.mem_write(result, b"/savedata7\0")
        return 0
    def sd_umount(self):
        self.mounted -= 1
        if self.made:
            self.steps.append("unmount")
            self.made = False
            if "commit" in self.steps and "lost" not in self.make_error:
                self.offline = self.make_error.get("found", "no file")
    def step_of(self, name, *mount_points):
        assert self.mounted == 1 and self.made and all(self.text(p) == "/savedata7" for p in mount_points), name
        self.steps.append(name)
        return self.make_error.get(name, 0)
    def sd_resource(self, size): assert size == 0x100000; self.steps.append("resource"); return self.make_error.get("resource", 0x77)
    def sd_prepare(self, point, resource): assert self.r32(resource) == 0x77; return self.step_of("prepare", point)
    def sd_param(self, point, kind, param, size):
        assert not kind and size == 0x530 and self.text(param) == "Gran Turismo 7"
        return self.step_of("param", point)
    def sd_commit(self, resource): assert self.r32(resource) == 0x77; return self.step_of("commit")
    def sd_memory(self, param):
        if self.sdmem_fails:
            self.sdmem_fails -= 1
            return 0x809f0012
        self.u.mem_write(self.buffer, self.online or bytes(16))
        return 0
    def file_open(self, path, flags, mode):
        assert self.mounted == 1 and self.text(path) == "/savedata7/gt7save.bin" and not flags & 0xffffffff, self.text(path)
        self.at = 0
        return 0x80020002 - (1 << 32) if self.offline == "no file" else 7
    def file_read(self, fd, to, n):
        assert fd == 7
        data = self.offline[self.at:self.at + min(n, 1000)]  # short reads happen
        self.at += len(data)
        if data:
            self.u.mem_write(to, data)
        return len(data)
    def file_close(self, fd): assert fd == 7
    # dialog
    def hide_splash(self): pass
    def dialog_used(self): return 0
    def dialog_init(self): assert not self.dialog; self.dialog = 1; return 0
    def dialog_open(self, p):
        assert self.dialog == 1
        if self.dialog_error:
            return self.dialog_error
        assert self.r64(p) == 0x30 and self.r32(p + 0x2c) == (p + 0xc0d1a109) & 0xffffffff and self.r64(p + 0x30) == 0x88 and self.r32(p + 0x38) == 1
        assert not self.r32(p + 0x58)
        m = self.r64(p + 0x40)
        kind, buttons = self.r32(m), self.r64(m + 0x10)
        assert (kind, bool(buttons)) in ((9, True), (0, False))
        if buttons:
            self.offered = self.text(self.r64(buttons)), self.text(self.r64(buttons + 8))
        text = self.text(self.r64(m + 8))
        assert text.isascii() and not text.endswith("\n") and len(text) < 300, text
        self.shown.append(text.split("\n")[0])
        if buttons:
            assert self.offered == (("Close GT7", "Go on") if "gone" in self.shown[-1] else ("Import", "New career"))
        self.dialog, self.polls = 2, 3
        return 0
    def dialog_update(self):
        assert self.dialog == 2
        self.polls -= 1
        return 2 if self.polls else 3
    def dialog_result(self, r):
        choice = self.buttons.pop(0) if self.buttons else 1
        self.u.mem_write(r, struct.pack("<iii", 1, 0 if choice else 1, choice))
        return 0
    def dialog_end(self): assert self.dialog; self.dialog = 0
    # the game
    def game_wait(self, us):
        assert not self.locks, "waits with a lock"
        self.clock += us // 1000
        self.waits -= 1
        if not self.waits:
            raise Stop
    def fresh_data(self): self.taken = []
    def singleton(self, slot, make): return 0
    def record(self, index): return self.records.get(index, 0)
    def index(self, record): return next(i for i, r in self.records.items() if r == record)
    def rec_name(self, r): return self.record_names[self.index(r)]
    def rec_kind(self, r): return 2 if self.index(r) in KIND2 else 0
    def rec_size(self, r): return self.sizes[self.index(r)]
    def rec_size2(self, r): return self.sizes[self.index(r)]
    def rec_take(self, r, context, data, n):
        i = self.index(r)
        assert self.r64(context) == 0
        n &= 0xffffffff
        if not n:  # the login thread starts over
            self.now[i] = fresh(i)
            return 1
        self.taken.append((i, self.u.mem_read(data, 1)[0]))
        self.now[i] = good = bytes(self.u.mem_read(data, n))
        assert struct.unpack(">H", good[4:6])[0] <= OWN[NAMES[i]], f"record {i} of a newer GT7 was handed over"
        assert self.real or good == body(i, good[0], struct.unpack(">H", good[4:6])[0] - OWN[NAMES[i]]), f"record {i} arrived damaged"
        if self.reload:  # another thread reads the online save again, with four records
            self.w64(self.object + 0x1ed0, 4)
        return 0 if {i, (i, good[0])} & self.refuse else 1
    def rec_take2(self, r, context, data, n):
        i = self.index(r)
        self.now[i] = bytes(self.u.mem_read(data, n)) if n else fresh(i)
        if n:
            self.copies.add(data if n < 0x1000 else self.r64(data - 8))
        if n:
            self.taken.append((i, self.now[i][0]))
            assert struct.unpack(">H", self.now[i][4:6])[0] <= OWN[NAMES[i]], f"record {i} of a newer GT7 was handed over"
        return i not in self.refuse
    def rec_load2(self, r): return 1
    def rec_done2(self, r): return 0
    def fill(self, vector, n): raise AssertionError("fill")
    def resize(self, vector, n, value):
        """std::vector<char>::resize."""
        begin, end = self.r64(vector), self.r64(vector + 8)
        if n > self.r64(vector + 16) - begin:
            self.vector_of(vector, bytes(self.u.mem_read(begin, end - begin)).ljust(n, b"\0") if begin else bytes(n))
        self.w64(vector + 8, self.r64(vector) + n)
    def grow(self, vector, n):
        """vector growth of the reader; contents need not survive (they are cleared before)."""
        self.vector_of(vector, bytes(n))
    def reserve(self, vector, n):
        self.vector_of(vector, bytes(n))
        self.w64(vector + 8, self.r64(vector))
    def second_begin(self, o, a, b, n):
        self.reading = 46 if n == self.sizes[46] else 48
        self.u.mem_write(self.second + 0x160, bytes(4))
    def file_mount(self, console, mode):
        """GT7's own number for the console's answer."""
        assert mode == 3 and self.file_mounts < 100, "mounts for ever"
        self.file_mounts += 1
        answers = self.files[self.reading]
        return answers.pop(0) if len(answers) > 1 else answers[0]
    def second_get(self, o, vector): self.u.mem_write(self.r64(vector), body(self.reading, 0xB0, self.reading in self.newer_files))
    def to_error(self, x, code): return code & 0xffffffff
    def error_dialog(self, *_): self.error_dialogs += 1
    def real_save(self): self.saves += 1; return 0

    # the login thread and the writer
    def vector_of(self, at, data):
        """Fills a std::vector<char>; large ones keep the start of their memory in front, as the game frees them."""
        raw = self.op_new(len(data) + 0x47)
        begin = (raw + 0x27) & ~31 if len(data) >= 0x1000 else raw
        if begin != raw:
            self.w64(begin - 8, raw)
        self.u.mem_write(begin, data)
        self.w64(at, begin); self.w64(at + 8, begin + len(data)); self.w64(at + 16, begin + len(data))
    def rec_version(self, r): return OWN[NAMES[self.index(r)]]
    def rec_pack(self, r, out): self.vector_of(out, self.now[self.index(r)]); return 1
    def rec_pack2(self, r, out, flag): self.vector_of(out, self.now[self.index(r)]); return 1
    def rec_parts2(self, r): return 1
    def rec_changed(self, r, parts):
        part = self.op_new(0x28)
        what = self.new(0x10)
        self.w64(what + 8, self.index(r))
        self.u.mem_write(part, struct.pack("<QQQQQ", what, 0, 0, 0, 0))
        self.w64(parts, part); self.w64(parts + 8, part + 0x28); self.w64(parts + 16, part + 0x28)
        return 1
    def nothing(self): return 0
    def account_object(self, out):
        self.w64(out, self.user); self.w64(out + 8, 0)
    def account_text(self, out):
        """Empty: nobody is signed in."""
        text = self.op_new(len(self.account) + 1) if self.account else 0
        if text:
            self.u.mem_write(text, self.account + b"\0")
        self.u.mem_write(out, struct.pack("<QQQQ", text, 0, len(self.account), max(len(self.account), 15)))
    def log_line(self, out): self.w64(out, self.op_new(0x58))
    def log_free(self, p): pass
    def request(self, out, function):
        """The question to Polyphony's server. Its answer ends in the int behind the function's second pointer."""
        self.u.mem_write(self.r64(function + 0x10), struct.pack("<I", self.network))
    def request_reset(self, function):
        self.u.mem_write(self.r64(function + 8), bytes(self.u.mem_read(self.r64(function + 16), 4)))
    def once(self, flag, unused, pending): self.u.mem_write(pending, bytes(4)); return 1
    def cond_wait(self): raise AssertionError("waits for ever")
    def strncpy(self, to, src, n):
        text = self.text(src).encode()[:n]
        self.u.mem_write(to, text.ljust(n, b"\0")); return to
    def sd_memory_set(self, param):
        self.written = bytes(self.u.mem_read(self.buffer, self.r64(self.file + 0x28)))
        self.online = self.written
        return 0
    def own_save(self, manager, name):
        """Writes a livery or driver file, whose content waits in its slot."""
        i = next(i for i in KIND2 if self.object + 0x20 + i * 0x80 + 8 == name)
        begin, end = struct.unpack("<QQ", self.u.mem_read(self.object + 0x20 + i * 0x80 + 0x48, 16))
        self.own[i] = bytes(self.u.mem_read(begin, end - begin))
        self.u.mem_write(self.second + 0x160, bytes(4))
    def read_queue(self, into, data, size):
        """Unpacks BATCHQUE (reflection code, too much of it to run here): the account text at 0x5c."""
        raw = bytes(self.u.mem_read(data, size))
        if raw[:4] != b"BQDT":
            return 0
        text = raw[0x5c:0x5c + raw[0x5b]]
        at = self.op_new(len(text) + 1)
        self.u.mem_write(at, text + b"\0")
        self.u.mem_write(into + 0x70, struct.pack("<QQQQ", at, 0, len(text), max(len(text), 15)))
        return 1

    def login(self):
        """The thread that starts beside the game: BatchQueue::init, then as long as it wants to stay."""
        if not self.stepping:
            self.stepping = self.u.hook_add(UC_HOOK_CODE, self.step, begin=BASE, end=BASE + TEXT_END)
        self.stays = self.call(0x82e0a0, [self.queue])[1] & 255
        return self.stays

    def listed(self):
        """The records in the game's list of online records."""
        head = self.r64(self.object + 0x1ec8)
        found, todo = [], [self.r64(head + 8)]
        while todo:
            node = todo.pop()
            if not self.u.mem_read(node + 0x19, 1)[0]:
                found.append(self.r32(node + 0x20))
                todo += [self.r64(node), self.r64(node + 16)]
        return sorted(found)

    def play(self, changed=NAMES):
        """The game says that these records changed; the online save is written as the game does it: right
        away for the few that Offline Mode lets through, or by the login thread if that stayed."""
        if self.stays:
            self.call(0x832e20, [self.object])
            return
        at = self.bytes_(struct.pack(f"<{len(changed)}I", *changed))
        self.call(0x88b360, [self.bytes_(b"play".ljust(16, b"\0") + struct.pack("<QQ", 4, 15)),
                             self.bytes_(struct.pack("<QQQ", at, at + 4 * len(changed), at + 4 * len(changed)))])

    def login_beside(self):
        """The same while the game is in the middle of something else."""
        game = self.u.context_save(), self.upper, self.locks, self.mounted, self.stopped, self.polls if self.dialog else 0
        self.locks = self.mounted = 0
        self.depth = 1
        self.login()
        if self.dialog == 2:  # nothing is loaded yet, so other work of the game must not write anything back
            before = self.online
            self.play()
            assert not self.own and split(self.online) == split(before), "written while the question is open"
        self.depth = 0
        context, self.upper, self.locks, self.mounted, self.stopped, self.polls = game
        self.u.context_restore(context)

    def run(self, begin):
        """Runs until the function returns; the login thread gets its turn in between."""
        while True:
            self.u.emu_start(begin, LIB + 0xfff0, count=30000000)
            if not self.paused:
                return
            begin, self.paused, self.thread = self.paused, None, None
            assert not self.locks, "the login thread cannot be here"
            self.login_beside()

    def call(self, rva, arguments=None):
        u = self.u
        self.stopped = False
        sp = STACK + STACK_SIZE * (self.depth + 1) - 0x1000 - 8
        self.w64(sp, LIB + 0xfff0)
        u.reg_write(UC_X86_REG_RSP, sp)
        args = self.new(16)
        self.w64(args, args)
        u.reg_write(UC_X86_REG_RSI, args)
        for register, value in zip((UC_X86_REG_RDI, UC_X86_REG_RSI, UC_X86_REG_RDX), arguments or []):
            u.reg_write(register, value)
        for n, r in enumerate(SAVED):
            u.reg_write(r, 0x1111111111111111 * (n + 1))
        try:
            self.run(BASE + rva)
        except UcError as e:
            raise AssertionError(f"{e}: {self.error} rip {u.reg_read(UC_X86_REG_RIP) - BASE:#x} after {self.trace}") from None
        assert not self.error, f"{self.error} after {self.trace}"
        s = dict(zip(FIELDS, struct.unpack("<14I", u.mem_read(BASE + STATE, 56))))
        if not self.stopped:
            assert u.reg_read(UC_X86_REG_RIP) == LIB + 0xfff0, f"did not come back: {u.reg_read(UC_X86_REG_RIP) - BASE:#x} after {self.trace}"
            assert u.reg_read(UC_X86_REG_RSP) == sp + 8
            for n, r in enumerate(SAVED):
                assert u.reg_read(r) == 0x1111111111111111 * (n + 1), "saved register changed"
        assert not self.locks and not self.mounted and (self.depth or not s["reading"] & 0xffff)
        return s, u.reg_read(UC_X86_REG_RAX) & 0xffffffff

    def start(self):
        return self.call(0xea4020)[0]

    def save(self):
        """What a world map visit does to the offline save: 1 when it is written."""
        before = self.saves
        self.call(0xb0bdd0)
        return self.saves - before


IMPORTS = {0x3f0a460: "mutex_lock", 0x3f0a470: "mutex_unlock", 0x3f0a300: "op_new", 0x3f0ce30: "op_delete", 0x3f0a2a0: "op_delete_sized",
           0x3f0a310: "strlen", 0x3f0d480: "memcpy", 0x3f0d490: "memcpy", 0x3f0d470: "memset", 0x3f0a4b0: "memcmp", 0x3f0d500: "usleep",
           0x3f0b0a0: "time_counter", 0x3f0b0b0: "time_counter", 0x3f0d6c0: "process_time", 0x3f0c410: "initial_user",
           0x3f0c130: "sd_umount", 0x3f0c110: "sd_resource", 0x3f0c140: "sd_prepare", 0x3f0c170: "sd_param", 0x3f0c150: "sd_commit", 0x3f0c190: "sd_memory", 0x3f0d510: "file_open", 0x3f0d530: "file_read", 0x3f0d540: "file_close", 0x3f0c370: "hide_splash",
           0x3f0b1a0: "dialog_used", 0x3f0b7d0: "dialog_init", 0x3f0b7e0: "dialog_open", 0x3f0b800: "dialog_update", 0x3f0b7b0: "dialog_result",
           0x3f0b7f0: "dialog_end",
           # login thread and writer
           0x3f0a440: "nothing", 0x3f0ceb0: "nothing", 0x3f0cec0: "nothing", 0x3f0a380: "nothing", 0x3f0ced0: "nothing", 0x3f0cee0: "cond_wait",
           0x3f0ce40: "once", 0x3f0a320: "strncpy", 0x3f0c1a0: "sd_memory_set"}
# Game functions replaced by the ones above: everything around the code under test.
GAME = {0xad19d0: "fresh_data", 0x8304a0: "game_wait", 0x88b710: "record", 0x88bdd0: "singleton", 0x833490: "singleton",
        0xbce890: "sd_init", 0x833a00: "to_error", 0x34003cd: "real_save", 0x39f140: "grow", 0x39f0d0: "resize",
        0x16170: "reserve", 0xa70ae0: "second_begin", 0x833f60: "file_mount", 0x833530: "nothing", 0x79bde0: "second_get", 0x3eb3df0: "error_dialog", 0x3eb3f50: "error_dialog",
        # login thread and writer: the log, the account, the server and the memory of the online save
        0x44840: "account_object", 0x2021a0: "account_text", 0x1f2360: "nothing", 0x1f4fd0: "nothing", 0x1f5800: "nothing", 0x9a2010: "log_line",
        0x9e4000: "nothing", 0x8ef0: "nothing", 0x1f9f10: "nothing", 0x832df0: "nothing", 0x59af40: "nothing", 0x59c9f0: "nothing",
        0x9f85a0: "request", 0x245b540: "request_reset", 0x832370: "read_queue", 0x2ed47f0: "own_save", 0x2422630: "nothing", 0x2586470: "nothing",
        0x79bf60: "nothing", 0x79c960: "nothing", 0x832ca0: "time_counter"}
# What the functions above return: a bool in al, or all of rax; the rest an int.
FLAGS = {"dialog_used", "rec_take", "rec_take2", "rec_load2"}
WIDE = {"op_new", "strlen", "memcpy", "memset", "file_read", "time_counter", "process_time", "record", "rec_name", "rec_size", "rec_size2"}


def main():
    image = build_image(sys.argv[1])
    all_ = list(NAMES)
    kept = [i for i in all_ if i not in KIND2]
    # Records whose name has more than 8 letters are not in the online save (as in the game).
    imported = [i for i in all_ if len(NAMES[i]) <= 8]
    done = count = 0
    part, parts = map(int, os.environ.get("PART", "1/1").split("/"))

    def mine():
        nonlocal count
        count += 1
        return count % parts == part - 1

    def scenario(title, check=None, **setup):
        nonlocal done
        if not mine():
            return
        g = Game(setup.pop("image", image), **setup)
        s = g.start()
        try:
            check(g, s)
        except AssertionError:
            print(title, {k: hex(v) for k, v in s.items()}, g.shown, g.taken)
            raise
        # Outside its own state the check writes nothing to the game's image.
        ours = {w for w in g.image_writes if not STATE <= w < STATE + 56}
        assert ours <= {0x6c10761, 0x6c10764, 0x6c4e268, 0x6c4a298}, [hex(w) for w in ours]
        done += 1

    def goes_on(g, s, load, taken, saving=1):
        assert not g.stopped and s["step"] == 5 and s["load"] == load and s["user"] == USER
        assert [i for i, _ in g.taken] == taken, g.taken
        assert g.save() == saving

    def loaded(g, s):
        goes_on(g, s, 1, kept + BESIDE)
        assert not g.shown and all(m == 0xA0 for _, m in g.taken[:len(kept)]) and g.now[51][0] == 0xA0

    def fails(g, s, load, text):
        assert g.stopped and s["step"] in (6, 7) and s["load"] == load and s["saving"] == 0, hex(s["load"])
        assert g.shown and all(x == text for x in g.shown)
        assert g.save() == 0 and g.save() == 0
        assert struct.unpack("<I", g.u.mem_read(BASE + STATE + 48, 4))[0] == 2

    unreadable = "Your offline save could not be read."
    not_imported = "Your online career could not be imported."
    question = "Your online career was found on this PS5."
    online = online_save()

    def without_patch(patch, check=True):
        return build_image(sys.argv[1], check, patch)
    unchecked = without_patch(None, check=False)

    scenario("offline save", loaded, offline=offline_save(), online=online)
    scenario("offline save, busy at first", loaded, offline=offline_save(), online=online, mount=[0x809f0003] * 5)

    def before_load(g, s):
        fresh = Game(image, offline=offline_save(), online=online)
        assert fresh.save() == 0
    scenario("save before the load", before_load, offline=offline_save(), online=online)

    # Damaged saves.
    def damaged(title, load, **setup):
        scenario(title, lambda g, s: fails(g, s, load, unreadable), online=online, waits=60, **setup)
    good = offline_save()
    damaged("broken image", 0x809f000f, offline=good, mount=[0x809f000f] * 6)
    damaged("no file in it", 0xe7010000, offline="no file")
    damaged("empty file", 0xe7060000, offline=b"")
    damaged("cut in a header", 0xe7020000, offline=good + b"\1")
    damaged("cut in a body", 0xe704003b, offline=good[:-1])
    damaged("cut after a record", 0xe706003b, offline=offline_save(skip=(59,)))
    damaged("record missing", 0xe7060010, offline=offline_save(skip=(16,)))
    damaged("index 60", 0xe7030000, offline=good + struct.pack("<QiI", 60, 1, 0) + bytes(40))
    damaged("index 2 to the 31", 0xe7030000, offline=good + struct.pack("<QiI", 1 << 31, 1, 0) + bytes(40))
    damaged("size 16 MiB", 0xe7030000, offline=good + struct.pack("<QiI", 59, 1, 0x1000000) + bytes(40))
    damaged("refused record", 0xe7050010, offline=good, refuse=[16])

    # "Start anyway once": exactly those records of exactly that user, and nothing else.
    def without(lost):
        return lambda g, s: goes_on(g, s, 1, [i for i in kept if i not in lost] + (EXTRAS if 51 in lost else BESIDE))
    scenario("anyway, refused record", loaded, offline=good, online=online, refuse=[16], anyway=(USER, [16]))
    scenario("anyway, record missing", without([16]), offline=offline_save(skip=(16,)), online=online, anyway=(USER, [16]))
    scenario("anyway, two records", without([37]), offline=offline_save(skip=(37,)), online=online, refuse=[16], anyway=(USER, [16, 37]))
    scenario("anyway, a whole save", loaded, offline=good, online=online, anyway=(USER, [16]))
    # Without good styles in the offline save, those of the online save are better than none.
    def online_styles(g, s):
        goes_on(g, s, 1, kept + EXTRAS)
        assert g.now[51][0] == 0xB0
    scenario("anyway, no styles", without([51]), offline=offline_save(skip=(51,)), online=online, anyway=(USER, [51]))
    scenario("anyway, refused styles", online_styles, offline=good, online=online, refuse=[(51, 0xA0)], anyway=(USER, [51]))
    damaged("anyway, another record", 0xe7050025, offline=good, refuse=[37], anyway=(USER, [16]))
    damaged("anyway, another user", 0xe7050010, offline=good, refuse=[16], anyway=(USER + 1, [16]))
    damaged("anyway, nobody", 0xe7050010, offline=good, refuse=[16], anyway=(0, [16]))
    damaged("anyway, cut in that record", 0xe704003b, offline=good[:-1], anyway=(USER, [59]))
    damaged("anyway, cut in a header", 0xe7020000, offline=good + b"\1", anyway=(USER, all_))
    damaged("anyway, broken image", 0x809f000f, offline=good, mount=[0x809f000f] * 6, anyway=(USER, all_))
    damaged("anyway, no file in it", 0xe7010000, offline="no file", anyway=(USER, all_))

    def not_packed(data):
        """The game marks a record it could not pack with 0; Offline Mode always let those pass."""
        return not_packed_one(data, 16)

    def not_packed_one(data, index):
        at = 0
        while struct.unpack_from("<I", data, at)[0] != index:
            at += 0x38 + struct.unpack_from("<I", data, at + 12)[0]
        return data[:at + 8] + bytes(4) + data[at + 12:]
    scenario("record the game could not pack", loaded, offline=offline_save(change=not_packed), online=online, refuse=[16])
    scenario("styles the game could not pack", online_styles, offline=offline_save(change=lambda data: not_packed_one(data, 51)), online=online)

    # No offline save.
    def import_fails(result, taken=None, asked=True):
        def check(g, s):
            assert s["import_"] == result, hex(s["import_"])
            assert taken is None or [i for i, _ in g.taken] == taken
            if asked:
                assert g.shown.pop(0) == question
            fails(g, s, NOT_FOUND, not_imported)
        return check
    def new_career(answer, shown, dialogs=1, read=2):
        def check(g, s):
            goes_on(g, s, NOT_FOUND, EXTRAS if read == 2 else [])
            assert s["answer"] == answer and s["online"] == read and g.shown == [question] * shown, s
        return check
    scenario("new career", new_career(2, 1), online=online, buttons=[2])
    scenario("closed twice, then new career", new_career(2, 3), online=online, buttons=[0, 0, 2])
    scenario("chosen before", new_career(0, 0), online=online, users=[5, USER])
    scenario("anyway, no save", new_career(2, 1), online=online, buttons=[2], anyway=(USER, [16]))
    scenario("another user chose", new_career(2, 1), online=online, users=[5, USER + 1], buttons=[2])
    scenario("no career online", new_career(0, 0), online=online_save(skip=(16,)))
    emptied = online_save(change={16: bytes.fromhex("d006b5d70004") + bytes(92)})
    scenario("online garage without a car", new_career(0, 0), online=emptied)
    scenario("online garage without a car, import chosen", import_fails(0x300 + 16, [], asked=False), online=emptied, import_users=[USER], waits=60)
    scenario("dialog does not open", new_career(3, 0), online=online, dialog_error=0x80b80003 - (1 << 32))

    # What could not be read at the start is not written later: the game would write empty ones.
    def nothing_kept_back(g, online=online):
        g.login()
        g.play()
        assert not g.own and split(g.online) == split(online), (list(g.own), "the online save changed")

    # The player had an offline save, and the console says "not there": it deletes one it cannot mount.
    gone, made = "Your offline save is gone.", "The PS5 made room for your backup."

    def closed(first, answer, steps=(), online=online, load=NOT_FOUND):
        """Closing, nothing loaded or saved, nothing written to the online save."""
        def check(g, s):
            assert g.stopped and s["step"] in (6, 7) and s["load"] == load and not s["saving"] and s["answer"] == answer, s
            assert g.shown and all(x == first for x in g.shown) and not g.taken and g.steps == list(steps), (g.shown, g.steps)
            assert g.save() == 0
            nothing_kept_back(g, online)
        return check

    def then(check, shown, answer=None):
        """The message, then the start of a player without a save."""
        def both(g, s):
            assert g.shown[:shown] == [gone] * shown, g.shown
            del g.shown[:shown]
            assert not g.steps and (answer is None or s["answer"] == answer)
            check(g, s)
        return both

    def after_go_on(g, s):
        goes_on(g, s, NOT_FOUND, EXTRAS)
        assert s["answer"] == 5 and not g.shown
        assert g.start()["step"] == 5 and not g.shown  # the scripts run it again: not said twice

    def import_asked(g, s):
        goes_on(g, s, NOT_FOUND, imported + EXTRAS)
        assert g.shown == [question]

    def not_shown(g, s):
        assert not g.shown
        g.shown = [gone]
        closed(gone, 4)(g, s)
    nobody = online_save(skip=(16,))
    scenario("save gone, close", closed(gone, 4), online=online, had=[5, USER], buttons=[1], waits=60)
    scenario("save gone, no online career, close", closed(gone, 4), online=online, had=[USER], buttons=[0, 0, 1], waits=60)
    scenario("save gone, message not shown", not_shown, online=online, had=[USER], dialog_error=0x80b80003 - (1 << 32), waits=200)
    scenario("save gone, go on, no online career", then(after_go_on, 1), online=nobody, had=[USER], buttons=[2])
    scenario("save gone, go on, new career", then(new_career(2, 1), 1), online=online, had=[USER], buttons=[2, 2])
    scenario("save gone, go on, import", then(import_asked, 2, 1), online=online, had=[USER], buttons=[0, 2, 1])
    scenario("save gone, import chosen before", then(lambda g, s: goes_on(g, s, NOT_FOUND, imported + EXTRAS), 1, 1), online=online, had=[USER], import_users=[USER], buttons=[2])
    scenario("save gone, new career chosen before", then(after_go_on, 1), online=online, had=[USER], users=[3, USER], buttons=[2])
    scenario("save gone, but another player's", new_career(2, 1), online=online, had=[USER + 1], buttons=[2])
    scenario("save there as expected", loaded, offline=good, online=online, had=[USER])
    damaged("save damaged, had one", 0xe7060000, offline=b"", had=[USER])
    damaged("save not mounted, had one", 0x809f000f, offline=good, had=[USER], mount=[0x809f000f] * 6)

    # A backup waits: Offline Mode's own code makes the save, without a file in it, and nothing of the game goes in.
    making = ["resource", "mount", "prepare", "param", "commit", "unmount"]
    scenario("backup waits", closed(made, 6, making), online=online, restore=[USER], had=[USER], waits=60)
    scenario("backup waits, never played offline", closed(made, 6, making, nobody), online=nobody, restore=[7, USER], users=[USER], waits=60)
    scenario("backup waits, busy at first", closed(made, 6, making), online=online, restore=[USER], mount=[NOT_FOUND, 0x809f0003, 0x809f0003], waits=60)
    scenario("backup waits, its empty save is there already", closed(made, 6, load=0xe7010000), offline="no file", online=online, restore=[USER], had=[USER], waits=60)
    damaged("backup of another waits, empty save", 0xe7010000, offline="no file", restore=[USER + 1], had=[USER])
    def there_after_all(g, s):
        assert g.steps == making
        loaded(g, s)
    scenario("backup waits, but there is a save after all", there_after_all, online=online, restore=[USER], make_error={"found": good}, buttons=[1])
    damaged("backup waits, but there is a damaged save after all", 0xe7060000, restore=[USER], make_error={"found": b""})
    scenario("backup of another waits", new_career(2, 1), online=online, restore=[USER + 1], buttons=[2])
    scenario("backup waits, there is a save", loaded, offline=good, online=online, restore=[USER])
    damaged("backup waits, damaged save", 0xe7060000, offline=b"", restore=[USER])

    def not_made(dialog, steps):
        """GT7 goes on as for a new player and makes the save itself."""
        def check(g, s):
            assert s["dialog"] == dialog and g.steps == steps, (hex(s["dialog"]), g.steps)
            new_career(2, 1)(g, s)
        return check
    for at, error in (("resource", -5), ("mount", 0x809f000a), ("prepare", 0x809f0012), ("param", 0x809f0013), ("commit", 0x809f0014), ("lost", NOT_FOUND)):
        steps = making if at == "lost" else making[:making.index(at) + 1] + (["unmount"] if making.index(at) > 1 else [])
        scenario(f"backup waits, {at} fails", not_made(error & 0xffffffff, steps), online=online, restore=[USER], had=[USER], make_error={at: error}, buttons=[2])

    def unreadable_online(g, s):
        assert not g.stopped and s["step"] == 5 and s["online"] != 2 and not g.shown and not g.taken and g.save() == 1
        assert g.error_dialogs == 1  # the game's own
        g.sdmem_fails = 0
        nothing_kept_back(g)
    scenario("online save unreadable", unreadable_online, online=online, sdmem_fails=1000)
    scenario("online save unreadable once", unreadable_online, online=online, sdmem_fails=1)

    def without_extras(errors):
        def check(g, s):
            goes_on(g, s, 1, kept)
            assert s["online"] != 2 and g.error_dialogs == errors and not g.shown
            g.sdmem_fails = 0
            nothing_kept_back(g)
        return check
    scenario("offline save, online save unreadable once", without_extras(1), offline=good, online=online, sdmem_fails=1)
    def without_files(g, s):
        """Never played online: no message, no waiting, and the state says why."""
        assert s["online"] == 3 and g.file_mounts == 1 and g.waits == 400
        without_extras(0)(g, s)
        g.sdmem_fails = 1  # another start in this session: now it is the online save that fails, not the files
        assert g.start()["online"] == 0 and g.error_dialogs == 1
    scenario("offline save, livery file damaged", without_extras(1), offline=good, online=online, files={48: [-22]})
    scenario("offline save, driver file damaged", without_extras(1), offline=good, online=online, files={46: [-16]})
    scenario("offline save, neither livery nor driver file", without_files, offline=good, online=online, files=NO_FILES)

    def busy_first(then):
        def check(g, s):
            assert g.file_mounts in (7, 9) and not g.error_dialogs and s["online"] == 2  # the game's thread does it by itself
            then(g, s)
        return check
    scenario("offline save, livery file busy at first", busy_first(loaded), offline=good, online=online, files={48: [-4] * 5 + [0]})
    scenario("new career, livery file busy at first", busy_first(new_career(2, 1)), online=online, buttons=[2], files={48: [-4] * 5 + [0]})
    # What the numbers above rest on: the console's code and GT7's own number for it, in GT7's table.
    numbers = {code: number for code, number, _ in struct.iter_unpack("<QqQ", image[0x55d7538:0x55d7538 + 24 * 16])}
    assert (numbers[0x809f0003] & 0xffffffff, numbers[NOT_FOUND] & 0xffffffff) == (-4 & 0xffffffff, -9 & 0xffffffff)

    def refused_liveries(g, s):
        goes_on(g, s, 1, kept + BESIDE)
        assert s["online"] != 2
        nothing_kept_back(g)
    scenario("offline save, livery file refused", refused_liveries, offline=good, online=online, refuse=[48])

    def no_liveries(g, s):
        assert not g.stopped and s["step"] == 5 and s["online"] != 2 and not g.shown and not g.taken and not g.error_dialogs
        nothing_kept_back(g)
    scenario("online save without its livery file", no_liveries, online=online, files=NO_FILES)

    def imports(g, s):
        goes_on(g, s, NOT_FOUND, imported + EXTRAS)
        assert s["import_"] == 2 and s["answer"] == 1 and all(m == 0xB0 for _, m in g.taken) and g.shown == [question]
        assert s["loaded_ms"] <= s["online_ms"] <= s["answered_ms"] <= s["done_ms"]
        # The scripts run it again in the same session: same answer, no question.
        assert g.start()["import_"] == 2 and len(g.shown) == 1 and [i for i, _ in g.taken] == imported + EXTRAS
    scenario("import", imports, online=online, buttons=[1])

    def imports_without(lost):
        return lambda g, s: goes_on(g, s, NOT_FOUND, [i for i in imported if i not in lost] + EXTRAS)

    for i in imported:
        scenario(f"online record {i} refused", import_fails(0xffffffff), online=online, buttons=[1], refuse=[i], waits=60)
    def not_offered(g, s, answer=0, result=0x400):
        there = dict(split(g.online))
        goes_on(g, s, NOT_FOUND, [i for i in EXTRAS if i in KIND2 or NAMES[i] in there])
        assert s["import_"] == result and s["answer"] == answer and s["online"] == 2 and not g.shown, s
    for i in (13, 16, 59):
        scenario(f"online record {i} too large", lambda g, s, i=i: not_offered(g, s, result=0x100 + i), online=online_save(larger=i))
    scenario("online records replaced meanwhile", import_fails(0x200), online=online, buttons=[1], waits=60, reload_during_import=True)
    # Not whole: nothing is handed over.
    cut = online_save(skip=[i for i in all_ if i > 16])
    scenario("online save cut after the cars", import_fails(0x300 + 33, []), online=cut, buttons=[1], waits=60)
    for i in NEEDED:
        if i != 16:
            scenario(f"online record {i} missing", import_fails(0x300 + i, []), online=online_save(skip=(i,)), buttons=[1], waits=60)
    scenario("online records nobody needs missing", imports_without([0, 58]), online=online_save(skip=(0, 58)), buttons=[1])

    # An online save that broke off and goes on with zeros: the last record of its list ends in 128 of them or more.
    # Driver and styles behind it do not make it whole.
    def broken_at(i, stays):
        """From this byte of that record on it is zeros."""
        save = online_save(change={16: body(16, 0xB0) + bytes([0xB0]) * 200}) if i == 16 else online  # more cars: it breaks behind their number
        at = save.index(NAMES[i].encode().ljust(8, b"\0")) + 8 + stays
        return save[:at] + bytes(len(save) - at)

    whole = size_of(59)
    for stays in (0, 1, whole - 129, whole - 128):
        scenario(f"broke off, {whole - stays} zeros", not_offered, online=broken_at(59, stays))
    for i in (16, 41, 58):  # in the cars, and with the parts that a career needs
        scenario(f"broke off in record {i}", not_offered, online=broken_at(i, 100))
    broken = broken_at(59, 60)
    scenario("broke off, no record behind it", not_offered, online=broken[:-64] + struct.pack("<I", 16) + b"BAD name" + bytes(80))
    for stays in (whole - 127, whole - 1, whole):
        scenario(f"whole, {whole - stays} zeros at its end", new_career(2, 1), online=broken_at(59, stays), buttons=[2])
    scenario("whole, zeros in the middle", new_career(2, 1), online=online_save(change={33: body(33, 0xB0)[:-150] + bytes(150)}), buttons=[2])
    for i in (16, 59):
        scenario(f"broke off in record {i}, import chosen before", import_fails(0x400, [], asked=False), online=broken_at(i, 100), import_users=[USER], waits=60)
    scenario("broke off, new career chosen before", new_career(0, 0), online=broken, users=[USER])
    scenario("broke off, save gone, go on", then(lambda g, s: not_offered(g, s, 5), 1), online=broken, had=[USER], buttons=[2])
    scenario("broke off, there is an offline save", loaded, offline=good, online=broken)

    # GT7 goes on in such a save, and its own writer puts what offline play changed behind the broken record.
    g = Game(image)
    assert [NAMES[i] for i in NAMES if i not in KIND2 and g.call(0x3402222, [i])[1]] == ["DRIVERIV", "STYLEIV"], "career.c and career_hook.c know these two"

    def record(name, data):
        return struct.pack("<I", len(data)) + name.encode().ljust(8, b"\0") + data

    def plays(g):
        """Driver and styles changed; the online save after that."""
        g.login()
        for i in (45, 51):
            g.now[i] = body(i, 0xC0)
            g.call(0x35ecacb, [i, g.bytes_(b"play".ljust(16, b"\0") + struct.pack("<QQ", 4, 15)), g.queue])
        return g.online

    def refused_again(how):
        def check(g, s):
            how(g, s)
            after = plays(g)
            names = [n for n, _ in split(after)]
            assert names[-2:] == ["DRIVERIV", "STYLEIV"] and names[-3] == NAMES[at], names
            for setup, expected in ((dict(buttons=[1]), not_offered), (dict(import_users=[USER], waits=60), import_fails(0x400, [], asked=False))):
                again = Game(image, online=after, **setup)
                expected(again, again.start())
        return check
    for at in (16, 41, 44):  # in the cars; the last part that a career needs; behind it
        scenario(f"broke off in record {at}, played on", refused_again(not_offered), online=broken_at(at, 100), buttons=[1])
    at = 41
    # What a start without the career check leaves is the same.
    scenario("broke off, played on by another version", refused_again(lambda g, s: None), online=broken_at(41, 60), image=unchecked)

    def offered(g, s):
        there = dict(split(g.online))
        goes_on(g, s, NOT_FOUND, [i for i in EXTRAS if i in KIND2 or NAMES[i] in there])
        assert not s["import_"] and s["answer"] == 2 and g.shown == [question], s
    # With more cars than the made-up ones: the emulated GT7 then takes records as they are, zeros too.
    needed = online_save(skip=[i for i in all_ if i > 41], change={16: b"\xD0" * 4 + b"\0\4" + b"\xD0" * 1994})[:-64]
    ends = needed[:-128] + bytes(128)  # in the middle of STGDBK
    driver, styles, other = (record(n, b"\xD1" * 4 + b"\0\1" + b"\xD1" * 54) for n in ("DRIVERIV", "STYLEIV", "UCWLIV"))
    cut_driver, cut_styles, cut_other = (record(n, b"\xD1" + bytes(150)) for n in ("DRIVERIV", "STYLEIV", "UCWLIV"))
    for title, save, refused in (
            ("driver only behind it", ends + driver, True),
            ("both, the other way round", ends + styles + driver, True),
            ("in the styles", needed + driver + cut_styles, True),
            ("in the styles, driver behind them", needed + cut_styles + driver, True),
            ("127 zeros in front of them", needed[:-128] + b"\1" + bytes(127) + driver + styles, False),
            ("127 bytes, all zeros", needed + record("UCWLIV", bytes(127)) + driver + styles, False),
            ("whole styles and driver", needed + driver + styles, False),
            ("a record that goes on behind them", ends + driver + styles + other, False),
            ("another name", ends + record("STYLEIVX", b"\xD1" * 60), False),
            ("zeros in the driver, a record behind it", needed + cut_driver + other, False)):
        scenario(f"broke off or not: {title}", not_offered if refused else offered, online=save + bytes(64), buttons=[2])
    # A record that is longer than the rest of the file is none, and nothing behind the file is looked at.
    full = needed + cut_other
    scenario("the last record fills the file", not_offered, online=full, room=len(full))
    scenario("the last record is longer than the file", offered, online=needed + struct.pack("<I", 152) + cut_other[4:], room=len(full), buttons=[2])

    # Written by a newer GT7, whatever part of it: this one would read it wrong. Never handed over, not offered.
    def newer_save(i, more=1, **setup):
        return online_save(change={i: body(i, 0xB0, more)}, **setup)

    def not_offered_newer(i, answer=0, extras=EXTRAS):
        def check(g, s):
            goes_on(g, s, NOT_FOUND, extras)
            assert s["import_"] == 0x100 + i and s["answer"] == answer and s["online"] == (2 if extras else 4) and not g.shown, s
        return check
    def newer(i):
        return dict(online=online, newer_files=[i]) if i in KIND2 else dict(online=newer_save(i))
    for i in imported:
        scenario(f"newer record {i}", not_offered_newer(i, extras=[] if i in EXTRAS else EXTRAS), **newer(i))
        scenario(f"newer record {i}, import chosen before", import_fails(0x100 + i, [], asked=False), import_users=[USER], waits=60, **newer(i))
        if OWN[NAMES[i]] > 1 and i not in KIND2:
            scenario(f"older record {i}", imports, online=newer_save(i, -1), buttons=[1])
    scenario("newer by far", not_offered_newer(14), online=newer_save(14, 0x100))
    scenario("newer, new career chosen before", new_career(0, 0), online=newer_save(14), users=[USER])
    scenario("newer, save gone, go on", then(not_offered_newer(14, 5), 1), online=newer_save(14), had=[USER], buttons=[2])
    scenario("newer, there is an offline save", loaded, offline=good, online=newer_save(14))
    scenario("newer and not complete, import chosen before", import_fails(0x100 + 14, [], asked=False), online=newer_save(14, skip=(33,)), import_users=[USER], waits=60)
    scenario("newer, no cars", new_career(0, 0), online=newer_save(14, skip=(16,)))
    scenario("newer and broke off", not_offered_newer(14), online=(lambda b: b[:b.index(b"UCWLIV") + 8] + bytes(size_of(59) + 64))(newer_save(14)))
    scenario("newer and too large", lambda g, s: not_offered(g, s, result=0x100 + 14), online=newer_save(14, larger=16))

    def newer_extras(check):
        """None of driver, styles and liveries goes in, and GT7 writes nothing over them."""
        def both(g, s):
            check(g, s)
            assert s["online"] == 4 and not g.error_dialogs
            nothing_kept_back(g, g.online)
        return both
    for i in EXTRAS:
        scenario(f"offline save, newer {NAMES[i]}", newer_extras(lambda g, s: goes_on(g, s, 1, kept)), offline=good, **newer(i))
        scenario(f"new career chosen before, newer {NAMES[i]}", newer_extras(lambda g, s: goes_on(g, s, NOT_FOUND, [])), users=[USER], **newer(i))

    # Chosen on the page before the start: no question, and never a new career by accident.
    def without_question(g, s):
        goes_on(g, s, NOT_FOUND, imported + EXTRAS)
        assert s["import_"] == 2 and s["answer"] == 1 and not g.shown and all(m == 0xB0 for _, m in g.taken)
        assert g.start()["import_"] == 2 and not g.shown
    scenario("import chosen before", without_question, online=online, import_users=[USER])
    scenario("import chosen before, others too", without_question, online=online, users=[5, 6], import_users=[7, USER])
    scenario("import chosen by another", new_career(2, 1), online=online, users=[5], import_users=[USER + 1], buttons=[2])
    scenario("new career chosen, import by another", new_career(0, 0), online=online, users=[USER], import_users=[USER + 1])
    scenario("import chosen before, there is an offline save", loaded, offline=good, online=online, import_users=[USER])
    scenario("import chosen before, no career", import_fails(0x300 + 16, [], asked=False), online=online_save(skip=(16,)), import_users=[USER], waits=60)
    scenario("import chosen before, too large", import_fails(0x100 + 16, [], asked=False), online=online_save(larger=16), import_users=[USER], waits=60)
    scenario("import chosen before, refused", import_fails(0xffffffff, asked=False), online=online, import_users=[USER], refuse=[16], waits=60)
    scenario("import chosen before, online save unreadable", import_fails(0x300 + 10, [], asked=False), online=online, import_users=[USER], sdmem_fails=1000, waits=60)
    damaged("import chosen before, damaged offline save", 0xe706003b, offline=offline_save(skip=(59,)), import_users=[USER])

    # The online save on the console: whatever happens at the start, the game's own code for it may later
    # change the records of driver and styles and the livery and driver file, from what was in them, and
    # nothing else. "Whatever" includes the login thread, before, after and in the middle of the load.
    def content(save):
        """The records; driver and styles without the zeros up to the size that the game reads."""
        return [(n, b.rstrip(b"\0") if n in ("DRIVERIV", "STYLEIV") else b) for n, b in split(save)]

    def online_kept(title, online, listed=(), image=image, thread="after", garage=None, stopped=False, extras=True, second=False, always=False, **setup):
        nonlocal done
        if not (always or mine()):
            return
        title = f"{title}, login thread {thread}"
        g = Game(image, online=online, thread=thread if thread in THREAD else None, **setup)
        before = split(online)
        own = split_offline(setup["offline"])[51][1] if setup.get("offline") and not stopped and image is not unchecked else None
        if own:  # from now on the online save holds the styles of the offline cars
            online = b"".join(struct.pack("<I", len(b)) + n.encode().ljust(8, b"\0") + b for n, b in ((n, own if n == "STYLEIV" else b) for n, b in before))
        had = {**{i: dict(before).get(NAMES[i]) for i in (45, 51)}, **{i: body(i, 0xB0) for i in KIND2}}
        if thread == "before":
            g.login()
        g.start()
        assert g.stopped == stopped, f"{title}: {g.shown}"
        assert not g.thread, f"{title}: did not get its turn"
        if thread == "after":
            g.now[45], driver = b"\xD0" + bytes(300), g.now[45]
            g.login()
            assert g.now[45][0] == 0xD0, f"{title}: the thread put the online records over what was played"
            g.now[45] = driver
        assert not g.stays, f"{title}: the thread stays"
        assert listed is None or g.listed() == list(listed), f"{title}: still in the list: {g.listed()}"
        assert g.copies or stopped or not extras, f"{title}: no livery or driver file was loaded"
        assert listed != () or not g.copies & g.live, f"{title}: copies of livery or driver file stay in memory"
        assert not garage or g.now[16] == garage, f"{title}: other cars in memory"
        if second:  # a thread that decided to pack everything it has
            g.call(0x82f7f0, [0, 1])
            g.call(0x832e20, [g.object])
        else:
            g.play()
        writes = extras and not stopped
        assert g.own == ({i: had[i] for i in KIND2} if writes else {}), f"{title}: livery or driver file {[(i, len(d)) for i, d in g.own.items()]}"
        assert content(g.online) == content(online), f"{title}: {sum(a != b for a, b in zip(content(online), content(g.online)))} of {len(before)} online records changed"
        new = {"DRIVERIV": b"\xD1" + bytes(300), "STYLEIV": b"\xD2" + bytes(20)}  # longer, and shorter
        g.now[45], g.now[51] = new.values()
        for i in NAMES:  # as if the game had not looked at the filter
            g.call(0x35ecacb, [i, g.bytes_(b"play".ljust(16, b"\0") + struct.pack("<QQ", 4, 15)), g.queue])
        after = split(g.online)
        assert after == [(n, new.get(n, b) if writes else b) for n, b in before], f"{title}: {[n for (n, x), (_, y) in zip(before, after) if x != y]} changed"
        assert not any(g.online[sum(12 + len(b) for _, b in after):])
        done += 1

    def every_way(online, short=False):
        cars = dict(split(online))["GARAGE"]
        for title, setup in {
            "new career": dict(buttons=[2], garage=fresh(16)),
            "import": dict(buttons=[1], garage=cars),
            "new career chosen before": dict(users=[USER]),
            "import chosen before": dict(import_users=[USER], garage=cars),
            "question not shown": dict(dialog_error=0x80b80003 - (1 << 32)),
            "import refused": dict(buttons=[1], refuse=[33], waits=60, listed=None, stopped=True),
            "offline save": dict(offline=good, garage=body(16, 0xA0)),
            "offline save refused": dict(offline=offline_save(skip=(59,)), waits=60, listed=[], stopped=True),
            "online save has no livery file": dict(files=NO_FILES, listed=[], extras=False),
            "check off, no offline save": dict(image=unchecked, listed=EXTRAS),
            "check off, offline save": dict(image=unchecked, offline=good, listed=EXTRAS),
        }.items():
            if short and setup.get("offline"):
                continue
            for thread in ("before", "after"):
                online_kept(title, online, thread=thread, **setup)
            if title in ("import", "import chosen before", "new career", "offline save"):
                for thread in THREAD:
                    if thread != "while the question is open" or "buttons" in setup:
                        # With an offline save the second look at the clock comes when all is done.
                        online_kept(title, online, thread=thread, **setup)
    played = played_online(online)
    every_way(played)
    every_way(online)  # one that an offline start has made
    for thread in ("before", "right after they were read", "before the game takes them", "after"):
        online_kept("broke off", broken, thread=thread, garage=fresh(16))
    # Each answer that GT7's server could give, at each moment.
    for answer in range(1, 6):
        for thread in ("before", *THREAD, "after"):
            for save in (played, online):
                online_kept(f"server answers {answer}", save, thread=thread, network=answer, buttons=[2])
                if thread not in ("while the question is open", "right after they were read"):
                    online_kept(f"check off, server answers {answer}", save, thread=thread, network=answer, image=unchecked, listed=EXTRAS)
    # The account of the online save is signed in; the thread wants everything written.
    account = QUEUE[0x5c:0x5c + 40]
    for setup in (dict(buttons=[1]), dict(buttons=[2]), dict(offline=good), dict(image=unchecked, listed=EXTRAS)):
        for thread in ("before", "before the game takes them", "after"):
            online_kept("signed in", played, thread=thread, account=account, **setup)
        online_kept("second wall", played, second=True, **setup)

    def noticed(title, image, *scenario, **setup):
        """The scenario fails in a game without that patch."""
        try:
            online_kept(title, *scenario, image=image, always=True, **setup)
        except AssertionError as e:
            if os.environ.get("SHOW"):
                print(title, "->", e)
            return
        raise SystemExit(f"nothing failed {title}")
    during = "while the question is open"
    for off in (False, True):
        ways = dict(listed=EXTRAS) if off else dict(buttons=[2])
        if not mine():
            continue
        noticed("without 0x82e18d", without_patch(0x82e18d, not off), online, thread="before the game takes them", offline=good, **ways)
        noticed("without 0x832527", without_patch(0x832527, not off), played, account=account, **ways)
        noticed("without 0x82f8cd", without_patch(0x82f8cd, not off), played, second=True, **ways)
    # The check's own code lies where the thread's question was, so these two only without it.
    noticed("without 0x82e14c", without_patch(0x82e14c, False), played, network=1, listed=EXTRAS)
    noticed("without 0x61e92f", without_patch(0x61e92f, False), played, listed=EXTRAS)
    # An import that found less than was read is not a good one, even in a game where the thread may empty the list.
    for thread in (during, "right after they were read", "before the game takes them"):
        g = Game(without_patch(0x82e18d), online=played, thread=thread, waits=60, **(dict(buttons=[1]) if thread == during else dict(import_users=[USER])))
        s = g.start()
        assert g.stopped and s["import_"] in (0x200, 0x30a) and not s["saving"] and not g.save(), (thread, hex(s["import_"]))
        done += 1
    print(f"career hook: {done} starts emulated, all as expected")
    for path in sys.argv[2:]:
        save = Path(path).read_bytes()
        if save[24:31] == b"BRCRPLY":
            if not mine():
                continue
            records = split_offline(save)
            g = Game(image, offline=save, online=online, real_offline=True)
            s = g.start()
            taken = [i for i, (flag, _) in records.items() if flag != -1]
            assert not g.stopped and s["load"] == 1 and g.save() == 1, (path, hex(s["load"]))
            assert [i for i, _ in g.taken] == taken + BESIDE and set(records) == set(NAMES)
            assert all(g.now[i] == records[i][1] for i in taken if i not in BESIDE)
            print(f"offline save with {len(records)} records from {path}: read completely")
            continue
        records = split(save)
        every_way(save[:sum(12 + len(b) for _, b in records)] + bytes(0x1000), short=True)
        print(f"online save with {len(records)} records from {path}: kept in every way")


if __name__ == "__main__":
    main()
