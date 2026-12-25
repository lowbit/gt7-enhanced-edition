#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Reads the finished payload and stops the build when

- the payload does not begin in src/start.c;
- that or the SDK's start and end code (everything around main) reaches another
  function of ours, or one of the console's that the SDK binds only later. The
  payload would jump to address 0 before main. So there are no constructors and
  destructors;
- our code calls an SDK function that uses the kernel access, itself or inside,
  or the SDK's loader, or ptrace, beside src/kernel_access.c.

check_kernel_calls.py <payload.elf> <its linker map>          needs binutils
"""
import re
import subprocess
import sys
from bisect import bisect_right

OWNER, START = "kernel_access.o", "start.o"
PIPE = {"kernel_copyin", "kernel_copyout"}  # everything else of kernel_* and mdbg_* goes through these
ALONE = re.compile(r"_*dl(open|sym|close|addr|error)$|__rtld_|ptrace$")


def run(*command):
    return subprocess.check_output(command, text=True).splitlines()


class Payload:
    def __init__(self, elf, linker_map):
        self.sections, self.text, self.data, self.ours, self.pointers, self.imports = {}, [], [], [], {}, {}
        for line in run("readelf", "-SW", elf):
            m = re.match(r"\s*\[ *\d+\] (\S+)\s+\S+\s+([0-9a-f]+) [0-9a-f]+ ([0-9a-f]+)", line)
            if m:
                self.sections[m[1]] = (int(m[2], 16), int(m[2], 16) + int(m[3], 16))
        self.entry = next(int(line.split()[-1], 16) for line in run("readelf", "-hW", elf) if "Entry point" in line)
        names = {}
        for line in run("readelf", "-sW", elf):
            m = re.match(r"\s*\d+: ([0-9a-f]+)\s+\S+ (\w+)\s+\w+\s+\w+\s+(\d+) (\S+)", line)
            if m and (m[2] == "FUNC" or m[2] in ("NOTYPE", "OBJECT") and int(m[1], 16) not in names):
                names[int(m[1], 16)] = m[4]
        self.names = names
        start, end = self.sections[".text"]
        self.text = sorted(a for a in names if start <= a < end)
        self.data = sorted(a for a in names if a >= end)
        for line in run("readelf", "-rW", elf):
            m = re.match(r"([0-9a-f]+)\s+[0-9a-f]+ R_X86_64_(\w+)\s+(.*)", line)
            if not m:
                continue
            if m[2] == "RELATIVE":
                self.pointers[int(m[1], 16)] = int(m[3], 16)
            else:
                self.imports[int(m[1], 16)] = m[3].split()[1]
        # Which object each piece of code comes from
        with open(linker_map, encoding="utf-8") as f:
            for line in f:
                m = re.match(r"\s*([0-9a-f]+)\s+[0-9a-f]+\s+([0-9a-f]+)\s+\d+\s+(\S+):\(\.text", line)
                if m and int(m[2], 16):
                    self.ours.append((int(m[1], 16), int(m[2], 16), m[3]))
        self.edges = {f: set() for f in self.text}
        self.used = {f: set() for f in self.text}  # imports
        here = None
        for line in run("objdump", "-d", "--no-show-raw-insn", elf):
            m = re.match(r"\s*([0-9a-f]+):\s+(.*)", line)
            if not m:
                continue
            here = self.function(int(m[1], 16))
            target = re.search(r"# ([0-9a-f]+)|\s([0-9a-f]+) <", m[2])
            if target:
                self.refer(here, int(target[1] or target[2], 16))

    def function(self, address):
        return self.text[bisect_right(self.text, address) - 1]

    def refer(self, here, target):
        start, end = self.sections[".text"]
        if start <= target < end:
            if self.function(target) != here:
                self.edges[here].add(self.function(target))
        elif target in self.imports:
            self.used[here].add(self.imports[target])
        else:  # data: every function whose address is kept there, up to the next name
            section, end_of_section = next(((s, b) for s, (a, b) in self.sections.items() if a <= target < b), ("", 0))
            i = bisect_right(self.data, target)
            last = min([end_of_section] + self.data[i:i + 1])
            if section == ".got":
                last = target + 8
            for place in range(target, last, 8):
                pointer = self.pointers.get(place, -1)
                if start <= pointer < end:
                    self.edges[here].add(self.function(pointer))

    def object(self, function):
        """The object file of ours, or None for the SDK."""
        for start, size, name in self.ours:
            if start <= function < start + size:
                return re.split(r"[/\\]", name)[-1] if name.startswith("build/") else None
        sys.exit(f"{self.names[function]}: not in the linker map")

    def named(self, name):
        found = [f for f in self.text if self.names[f] == name]
        if len(found) != 1:
            sys.exit(f"check_kernel_calls.py: {name} is there {len(found)} times")
        return found[0]

    def reach(self, roots, without=()):
        """Every function that can run from there, with the one that led to it."""
        came = {f: None for f in roots}
        queue = list(roots)
        while queue:
            f = queue.pop()
            for g in self.edges[f]:
                if g not in came and g not in without:
                    came[g] = f
                    queue.append(g)
        return came

    def way(self, came, f):
        way = []
        while f is not None:
            way.append(self.names[f])
            f = came[f]
        return " > ".join(reversed(way))


def main():
    p = Payload(*sys.argv[1:3])
    bad = []
    entry, payload_main = p.named("payload_start"), p.named("main")
    if p.entry != entry or p.object(entry) != START:
        bad.append(f"the payload begins at {p.entry:#x}, not in {START}")
    around = p.reach([entry], {payload_main})
    # The check is blind when the SDK's start code no longer looks as expected.
    if not {p.named("__kernel_init"), p.named("__rtld_init")} <= set(around) or \
            not any(payload_main in p.edges[f] for f in around):
        bad.append("start code: __kernel_init, __rtld_init or main not found from payload_start")
    for f in around:
        if p.object(f) not in (None, START):
            bad.append(f"before main: {p.way(around, f)} is code of {p.object(f)}")
        bad += [f"before main: {p.way(around, f)} uses {name}, which is not bound yet" for name in sorted(p.used[f])]

    kernel = {p.named(name) for name in PIPE}
    alone = {f for f in p.text if not p.object(f) and (ALONE.match(p.names[f]) or kernel & set(p.reach([f])))}
    for f in p.text:
        if p.object(f) and p.object(f) != OWNER:
            bad += [f"{p.object(f)}: {p.names[f]} calls {p.names[g]} without the lock (see KERNEL_CALLS in the Makefile)"
                    for g in sorted(p.edges[f] & alone) if (f, p.names[g]) != (entry, "_start")]
    if bad:
        sys.exit("\n".join(bad))


main()
