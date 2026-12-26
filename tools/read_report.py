#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Says what a report from the page (Help, Report a problem) means.

    python3 tools/read_report.py [report.txt]        without a file: from stdin

Compares it with data/clean_blocks.json, data/clean_sites.json and the places that data/cleaner.json corrects.
"""
import json
import re
import sys
from pathlib import Path

import dealers

ROOT = Path(__file__).resolve().parent.parent
BASE = 0x400000
# Where the clean eboot.bin of 01.710.000 keeps the parts of data/clean_blocks.json, in their order.
FILE_PARTS = 0x202f0, 0x3f37560, 0x50a01d0, 0x5610850
TESTED = {"13.00"}
# What an original copy holds at two places of Offline Mode (original_copy in src/config.c). 1.0.0 and the test versions before 1.1.0-test6 refused it.
AS_SOLD = {"0x834048=c1e105", "0x55e4c8a=591335000013"}


def load(name):
    return json.loads((ROOT / "data" / name).read_text(encoding="utf-8"))


class Program:
    """The clean program in numbered blocks, as the page counts them."""

    def __init__(self):
        clean = load("clean_blocks.json")
        self.original = set(clean["original"])
        self.block, self.parts, self.count = clean["block"], [], 0
        assert len(FILE_PARTS) == len(clean["segments"])
        for part, offset in zip(clean["segments"], FILE_PARTS):
            self.parts.append((part["address"], part["size"], offset, self.count))
            self.count += -(-part["size"] // self.block)

    def address(self, block):
        return next(a + (block - first) * self.block for a, _, _, first in reversed(self.parts) if first <= block)

    def at(self, address):
        return next((first + (address - a) // self.block for a, size, _, first in self.parts if a <= address < a + size), None)

    def at_offset(self, offset):
        return next((first + (offset - o) // self.block for _, size, o, first in self.parts if o <= offset < o + size), None)


def old_patch_blocks(program):
    """The blocks in which the known offline-patched eboot.bin differs."""
    eboot = next(f for f in load("cleaner.json")["files"] if f["path"] == "eboot.bin")
    found = {program.at_offset(at + i) for at, data in eboot["inputs"][0]["records"] for i in range(len(data) // 2)}
    return found - {None}


def differing(lines, count):
    """Block numbers from the lines under "program:"."""
    found = set()
    for line in lines:
        if line.startswith("  map: "):
            for i, digit in enumerate(line[7:].strip()):
                found |= {i * 4 + bit for bit in range(4) if int(digit, 16) & 8 >> bit}
        elif re.fullmatch(r"  ([0-9a-f]{3}:[0-9a-f]{8} ?)+", line):
            found |= {int(pair[:3], 16) for pair in line.split()}
        else:
            break
    return {block for block in found if block < count}


def judge_program(lines, program):
    """lines: from "  program:" on."""
    head = lines[0].strip()
    counts = re.fullmatch(r"program: (\d+) blocks, (\d+) differ from the clean game", head)
    if not counts:
        if "laid out differently" in head:
            return ["The program is laid out differently: another version of GT7, not 01.710.000."]
        return [f"The program could not be compared ({head[9:]})."]
    if int(counts[1]) != program.count:
        return [f"The report counts {counts[1]} blocks, data/clean_blocks.json has {program.count}: it was made by another version."]
    found = differing(lines[1:], program.count)
    if len(found) != int(counts[2]):
        return [f"The report is damaged: it says {counts[2]} blocks and lists {len(found)}."]
    if not found:
        return ["The program is the clean one, only packed or signed in another way. The payload works with it."]
    if found == program.original:
        return ["An original copy, from disc or store: it differs only where the clean copy was made for older firmware. The payload works with it."]
    old, ours = old_patch_blocks(program), {program.at(int(a, 16) - BASE) for a, _, _ in load("clean_sites.json")}
    out = []
    if found == old:
        out.append("Changed in the same blocks as the known offline-patched copy: most likely the same patch, signed in another way. "
                   "Get the file and add its size and SHA-256 to data/cleaner.json (build_cleaner.py).")
    elif len(found) > program.count // 2:
        out.append("Most of the program differs: another build of GT7, or a damaged file.")
    elif found >= old:
        out.append(f"The known offline patch with more on top: {len(found - old)} more blocks. Clean blocks for these are needed in data/cleaner.json.")
    else:
        out.append(f"Changed by an unknown patch: {len(found)} blocks, {len(found & old)} of them as in the known offline patch.")
    out.append(f"{len(found & ours)} of the changed blocks hold places that this payload patches.")
    listed = [f"{program.address(b):#x}{'' if b in old else ' new'}{' ours' if b in ours else ''}" for b in sorted(found)]
    out.append("Blocks (address in the program): " + ", ".join(listed[:60]) + (f", {len(listed) - 60} more" if len(listed) > 60 else ""))
    return out


def judge_dealers(line):
    """line: the list, how GT7 gets it at the last start, and the file as it is now."""
    out = [f"Car dealers: {line}."]
    if "no /data" in line:
        out.append("GT7 cannot read or write the file: ShadowMountPlus was not loaded before GT7, is older than 1.7 beta 4, or its mount failed.")
    file = re.search(r", (no folder|no file|file (\d+) bytes)$", line)
    if not file:
        return out
    if file[1] == "no folder":
        out.append("No /data/gt7offline: GT7 never reached /data, or it has not asked for the list yet, which it does when the career has loaded.")
    elif file[1] == "no file":
        out.append("The folder is there and no file in it: GT7 may not write there, the disk is full, the file was deleted, or GT7 has not asked for the list yet.")
    elif int(file[2]) == len(dealers.unpack(dealers.read_patch(dealers.PATCH.read_text(encoding="ascii")))) and "changed by the player" not in line:
        out.append("The file has the size of the one GT7 writes itself, so at some start GT7 had the list. If a dealer was empty then, the fault is behind the list.")
    else:
        out.append("The file is not the usual one: changed by the player or from elsewhere. If a dealer is empty, delete it.")
    return out


def judge(text, program):
    lines = [line.rstrip() for line in text.replace("\r", "").split("\n")]
    # A quote or a code block of an issue around it.
    lines = [re.sub(r"^> ?", "", line) for line in lines]
    start = next((i for i, line in enumerate(lines) if line.strip().startswith("GT7 Enhanced Edition report ")), None)
    if start is None:
        return ["This is not a report."]
    lines, out = lines[start:], []
    if lines[0].strip() != "GT7 Enhanced Edition report 1":
        return ["The report has a newer form than this tool knows."]

    def value(name):
        return next((line[len(name) + 2:] for line in lines if line.startswith(name + ": ")), "")

    out.append(f"Version {value('Version')}, firmware {value('Firmware') or 'not given'}, game {value('Game')}")
    firmware = value("Firmware")
    if firmware and "not in the tables" in firmware:
        out.append("This firmware is not in the payload's tables.")
    elif firmware and firmware not in TESTED:
        out.append("This firmware is in the tables but was not tested by us.")
    if value("Hook"):
        out.append("Launch hook: " + value("Hook"))
    overlay = value("eboot.bin in a backports folder")
    if overlay and overlay not in ("none", "not looked for yet"):
        number = re.match(r"\d+\.\d+", firmware)
        below = not number or float(number[0]) < 13
        out.append(f"eboot.bin in a backports folder: {overlay}." + ("" if overlay.startswith(("clean", "original copy")) else " Nothing goes into GT7 because of it."))
        if below and not overlay.startswith("not known"):
            out.append("WARNING: below 13.00 a PS5 switched itself off at every start with an eboot.bin there, a clean one. It has to be in the game itself. "
                       "From 1.1.0-test3 on nothing goes into GT7 then. Older versions let a clean one through: GT7 must not be started with them before it is moved.")
    others = value("Other GT7 payloads")
    if others:
        out.append(f"Other GT7 payloads: {others}." + ("" if others.startswith(("none", "not known")) else " They change GT7 in memory: it has to be tried without them, after a restart."))
        if others.startswith("none"):
            out.append("Only payloads that run now and have one of the known names are seen: one that ended, or was loaded under another name, is among the others or not there.")
    base = value("Address")
    if base:
        out.append(f"GT7 was loaded at {base}" + (", as on every console so far." if int(base, 16) == BASE else ": not the usual place. Race Display, More wheel offsets and Flag stay out there."))
    code = re.match(r"(\d+) of (\d+) places could be read(.*)", value("Code of GT7"))
    if code and code[3]:
        out.append("LOCKED COPY: the PS5 does not hand out the program of this GT7, as with a disc or PS Store copy on firmware 14. Nothing was compared or written, and GT7 was not closed. "
                   "Cleaning does not help, only a dump of the game does." + ("" if code[1] == "0" else f" But {code[1]} of {code[2]} places could be read: that is new, look closer."))
    elif code:
        out.append("The program of GT7 can be read there: no locked copy." if code[1] == code[2] else f"Only {code[1]} of {code[2]} places of the program could be read, the others with an error.")
    stage = next((line[12:] for line in lines if line.startswith("Last start: ")), "")
    out.append("Last start: " + stage + (f" Reason: {value('Reason')}." if value("Reason") else ""))
    if value("Dealers"):
        out += judge_dealers(value("Dealers"))
    sold = False
    sdk = value("SDK version in GT7")
    if sdk:
        out.append(f"SDK version in GT7: {sdk}.")
    original = "original copy" in sdk
    places = re.match(r"(\d+) checked, (\d+) fit, (\d+) do not fit(.*)", value("Places"))
    if places and places[1] == "0":
        out.append("GT7 was not started, or it was refused before its places were compared.")
    elif places and places[3] == "0" and not places[4]:
        out.append(f"All {places[1]} places fit: {'an original' if original else 'a clean'} copy as far as the payload looks.")
        if stage.startswith("saved patches applied"):
            out.append("Everything went in: this firmware and this copy work up to there.")
    elif places:
        names = [line[2:].split(":")[0] for line in lines if re.match(r"- .*: \d+ of \d+ fit, not:", line)]
        out.append(f"{places[3]} of {places[1]} places do not fit, in: {', '.join(names)}{places[4]}")
        found = [place for line in lines if re.match(r"- .*, not:", line) for place in re.findall(r"0x[0-9a-f]+=[0-9a-f]+", line)]
        if found:
            out.append("What is there: " + " ".join(found))
            # The place of the system's version number counts as patched in the game as it was sold.
            patched = int((value("Patched already") or "0").split()[0])
            sold = set(found) <= AS_SOLD and len(found) == int(places[3])
            if sold:
                out.append("Only the two places in which the game as it was sold differs from the known clean files: nobody has changed this copy, and there is nothing to clean. 1.0.1 or newer takes it.")
            elif len(found) == 1 and int(places[3]) == 1 and found[0].startswith("0x55e4c8a="):
                out.append("Only the SDK version does not fit. With an original copy: look at the number, it is another one than src/config.c lets through.")
            else:
                out.append(f"{patched} places hold GT7 EE's own patch already: an offline patch of the same origin, in the files or from another payload. Clean by the file cleaner's word: then a payload."
                           if patched > 1 else "No place holds a known offline patch: another payload, or a copy that is not known.")
    files = False
    for i, line in enumerate(lines):
        named = re.fullmatch(r"(\S+): (clean|original copy|known, can be cleaned|known, not supported|not known), (\d+) bytes, SHA-256 ([0-9a-f]{64})", line)
        if named:
            files = True
            out.append(f"File {named[1]}: {named[2]}, {named[3]} bytes, {named[4]}")
        elif line.startswith("  program: "):
            out += ["  " + part for part in judge_program(lines[i:], program)]
    if not files and not sold and places and places[3] != "0":
        out.append("Ask for the report again after eboot.bin was chosen in the file cleaner.")
    return out


if __name__ == "__main__":
    report = Path(sys.argv[1]).read_text(encoding="utf-8") if len(sys.argv) > 1 else sys.stdin.read()
    print("\n".join(judge(report, Program())))
