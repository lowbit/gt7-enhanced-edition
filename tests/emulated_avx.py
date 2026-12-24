# SPDX-License-Identifier: GPL-3.0-only
"""AVX for the emulated CPU of career_hook_emu.py and dealers_emu.py.

The emulator has none. The game's code there moves, clears, fills, widens and picks with it, nothing else."""
import re

import unicorn.x86_const as X86
from capstone import CS_ARCH_X86, CS_MODE_64, Cs
from capstone.x86 import X86_OP_MEM
from unicorn import UC_HOOK_CODE, UC_HOOK_INSN_INVALID

BASE = 0x400000
REGS = {name: getattr(X86, "UC_X86_REG_" + name.upper())
        for name in "rax rbx rcx rdx rsi rdi rbp rsp r8 r9 r10 r11 r12 r13 r14 r15".split()}


class Avx:
    clears = {}  # for step()

    def start_avx(self, u, image):
        self.u, self.image, self.upper, self.error = u, image, [bytes(16)] * 16, None
        self.md = Cs(CS_ARCH_X86, CS_MODE_64)
        self.md.detail = True
        u.hook_add(UC_HOOK_INSN_INVALID, self.vector)

    def instruction(self, at):
        return next(self.md.disasm(self.image[at - BASE:at - BASE + 16], at), None)

    def vector(self, u, data):
        at = u.reg_read(X86.UC_X86_REG_RIP)
        i = self.instruction(at)
        if not i or not self.avx(i):
            self.error = f"instruction {i} at {at - BASE:#x}"
            return False
        u.reg_write(X86.UC_X86_REG_RIP, at + i.size)
        return True

    def step(self, u, address, size, data):
        """AVX on 128 bit registers runs by itself, but without clearing the upper half."""
        if address not in self.clears:
            i = self.instruction(address)
            name = i.op_str.split(",")[0] if i and i.mnemonic[0] == "v" else ""
            self.clears[address] = int(name[3:]) if re.fullmatch(r"xmm\d+", name) else -1
        if self.clears[address] >= 0:
            self.upper[self.clears[address]] = bytes(16)

    def step_only(self, u, first, end):
        """step() at the instructions of this code that need it, which leaves the rest at full speed."""
        at = first
        while at < end:
            i = self.instruction(BASE + at)
            if i and i.mnemonic[0] == "v" and i.op_str.startswith("xmm"):
                u.hook_add(UC_HOOK_CODE, self.step, None, BASE + at, BASE + at)
            at += i.size if i else 1

    def avx(self, i):
        u = self.u

        def where(o):
            at = o.mem.disp + (i.address + i.size if i.reg_name(o.mem.base) == "rip" else u.reg_read(REGS[i.reg_name(o.mem.base)]))
            return at + (u.reg_read(REGS[i.reg_name(o.mem.index)]) * o.mem.scale if o.mem.index else 0)

        def get(o):
            if o.type == X86_OP_MEM:
                return bytes(u.mem_read(where(o), o.size))
            name = i.reg_name(o.reg)
            if name[1:3] != "mm":
                return u.reg_read(getattr(X86, "UC_X86_REG_" + name.upper())).to_bytes(o.size, "little")
            low = u.reg_read(X86.UC_X86_REG_XMM0 + int(name[3:])).to_bytes(16, "little")
            return (low + self.upper[int(name[3:])])[:o.size]

        def put(o, value):
            if o.type == X86_OP_MEM:
                u.mem_write(where(o), value[:o.size])
                return
            name = i.reg_name(o.reg)
            if name[1:3] != "mm":
                u.reg_write(REGS["r" + name[1:] if name[0] == "e" else name], int.from_bytes(value[:o.size], "little"))
                return
            value = value.ljust(32, b"\0")  # AVX clears the rest of the register
            u.reg_write(X86.UC_X86_REG_XMM0 + int(name[3:]), int.from_bytes(value[:16], "little"))
            self.upper[int(name[3:])] = value[16:32]
        o, name = i.operands, i.mnemonic
        if name == "vzeroupper":
            self.upper = [bytes(16)] * 16
        elif name in ("vmovups", "vmovaps", "vmovdqu", "vmovdqa", "vmovupd", "vmovapd"):
            put(o[0], get(o[1]))
        elif name in ("vmovq", "vmovd", "vmovsd", "vmovss") and len(o) == 2:
            put(o[0], get(o[1])[:4 if name[-1] in "ds" and name != "vmovsd" else 8].ljust(o[0].size, b"\0"))
        elif name in ("vxorps", "vpxor", "vxorpd"):
            put(o[0], bytes(x ^ y for x, y in zip(get(o[1]), get(o[2]))))
        elif name == "vpslldq":
            put(o[0], (bytes(o[2].imm) + get(o[1]))[:16])
        elif name in ("vblendps", "vpblendd"):
            x, y = get(o[1]), get(o[2])
            put(o[0], b"".join((y if o[3].imm >> k & 1 else x)[4 * k:4 * k + 4] for k in range(len(x) // 4)))
        elif name in ("vpmovsxbq", "vpmovsxwq"):
            n, x = "bw".index(name[-2]) + 1, get(o[1])
            put(o[0], b"".join(int.from_bytes(x[k * n:k * n + n], "little", signed=True).to_bytes(8, "little", signed=True) for k in range(o[0].size // 8)))
        elif name == "vperm2i128":
            halves = get(o[1]) + get(o[2])
            put(o[0], b"".join(bytes(16) if c & 8 else halves[16 * (c & 3):16 * (c & 3) + 16] for c in (o[3].imm & 15, o[3].imm >> 4)))
        elif name == "vpblendvb":
            put(o[0], bytes(y if m >> 7 else x for x, y, m in zip(get(o[1]), get(o[2]), get(o[3]))))
        elif name == "vextracti128":
            put(o[0], get(o[1])[16 * (o[2].imm & 1):][:16])
        else:
            return False
        return True
