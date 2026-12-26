#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""tools/read_report.py with made-up reports."""
import pathlib
import sys

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent.parent / "tools"))
from read_report import Program, judge, old_patch_blocks  # noqa: E402

program = Program()
old = old_patch_blocks(program)
START = """GT7 Enhanced Edition report 1
Version: 1.0.0
Firmware: {firmware}
Game: PPSA01317 01.710.000
GT7 is running: no

Last start: {stage} (1 since the payload was loaded)
{places}
Turned on: offline_mode
"""
FITS = "Places: 760 checked, 760 fit, 0 do not fit\n- Offline Mode: 760 of 760 fit"
MISFIT = "Reason: Offline Mode does not fit: the game files were changed before\nPlaces: 760 checked, 752 fit, 8 do not fit\n- Offline Mode: 632 of 640 fit, not: 0x8ce14c 0x8ce18d\n- Display units: 5 of 5 fit"


def say(text):
    return "\n".join(judge(text, program))


def with_program(blocks, count=program.count):
    lines = [f"  program: {count} blocks, {len(blocks)} differ from the clean game"]
    listed = [f"{b:03x}:{b * 7919 & 0xffffffff:08x}" for b in sorted(blocks)]
    lines += ["  " + " ".join(listed[i:min(i + 8, 120)]) for i in range(0, min(len(listed), 120), 8)]
    if len(listed) > 120:
        lines.append("  map: " + "".join(f"{sum(8 >> bit for bit in range(4) if i + bit in blocks):x}" for i in range(0, count, 4)))
    files = "\n\nGame files:\neboot.bin: not known, 110576035 bytes, SHA-256 " + "a" * 64 + "\n" + "\n".join(lines) + "\nk9.psp: clean, 4135904 bytes, SHA-256 " + "b" * 64
    return START.format(firmware="13.00", stage="patch write failed", places=MISFIT) + files


assert program.count == 1491 and len(old) == 26 and None not in old
assert program.address(0) == 0 and program.at(program.address(1490)) == 1490 and program.at(0x3f10000) == 1009
good = say(START.format(firmware="13.40", stage="saved patches applied", places=FITS))
assert "not tested by us" in good and "All 760 places fit" in good and "Everything went in" in good
assert "not in the payload's tables" in say(START.format(firmware="14.22, not in the tables", stage="not GT7", places="Places: 0 checked, 0 fit, 0 do not fit"))
bad = say(START.format(firmware="13.00", stage="patch write failed", places=MISFIT))
assert "8 of 760 places do not fit, in: Offline Mode\n" in bad and "after eboot.bin was chosen" in bad and "not tested" not in bad
assert "What is there" not in bad  # 1.0.0 does not say it
FOUND = "Places: 705 checked, 692 fit, 13 do not fit\n%s- Offline Mode: 687 of 700 fit, not: 0x8ce14c=e9000102030405ff 0x8ce18d=b001 0x3 ..."
STAGE = "closed: places of GT7 do not fit"
old_patch = say(START.format(firmware="13.00", stage=STAGE, places=FOUND % "Patched already: 38 of those that fit\n"))
assert "0x8ce14c=e9000102030405ff 0x8ce18d=b001\n" in old_patch and "38 places hold" in old_patch and "in: Offline Mode\n" in old_patch
unknown = say(START.format(firmware="13.00", stage=STAGE, places=FOUND % "Patched already: 1 of those that fit\n"))
assert "No place holds a known offline patch" in unknown and "No place holds" in say(START.format(firmware="13.00", stage=STAGE, places=FOUND % ""))
assert "only packed or signed in another way" in say(with_program(set()))
original = with_program(program.original).replace("eboot.bin: not known", "eboot.bin: original copy")
assert "eboot.bin: original copy" in say(original) and "An original copy" in say(original) and "unknown patch" not in say(original)
assert "An original copy" not in say(with_program(program.original | {700})) and "An original copy" not in say(with_program(program.original - {0}))
assert "same blocks as the known offline-patched copy" in say(with_program(old))
assert "with more on top: 2 more" in say(with_program(old | {700, 701})) and "0x2bc0000 new" in say(with_program(old | {700, 701}))
assert "unknown patch: 2 blocks, 1 of them" in say(with_program({min(old), 700}))
assert "another build" in say(with_program(set(range(program.count))))
half = set(range(0, 600, 3))
assert "unknown patch: 200 blocks" in say(with_program(half))
assert "made by another version" in say(with_program({1}, 1400))
assert "damaged" in say(with_program({5, 6}).replace("2 differ", "3 differ"))
assert "k9.psp: clean" in say(with_program(old))
different = with_program(set()).replace("program: 1491 blocks, 0 differ from the clean game", "program: laid out differently, parts 0+1000")
assert "another version of GT7" in say(different)
quoted = "Hi, here it is\r\n```\r\n" + "\r\n".join("> " + line for line in with_program(old).split("\n")) + "\r\n```\r\nthanks"
assert "same blocks as the known" in say(quoted)
report = START.format(firmware="9.60", stage="saved patches applied", places=FITS)
more = report.replace("GT7 is running: no\n", "GT7 is running: no\nHook: in, locked, callback found 1 times, pointer 1 times\neboot.bin in a backports folder: clean, internal drive\n").replace("Places:", "Address: 0x400000\nPlaces:")
assert "Launch hook: in, locked" in say(more) and "at 0x400000, as on every" in say(more) and "clean, internal drive." in say(more)
assert "Nothing goes into GT7 because of it" in say(more.replace("clean, internal", "changed, internal")) and "not the usual place" in say(more.replace("0x400000", "0x119d8000"))
# A clean one is a danger below 13.00, and also when the firmware is not known.
for firmware, below in (("9.60", True), ("10.20", True), ("12.70", True), ("", True), ("13.00", False), ("13.60", False), ("14.10", False)):
    text = say(more.replace("Firmware: 9.60\n", f"Firmware: {firmware}\n" if firmware else ""))
    assert ("WARNING: below 13.00" in text) == below and "GT7 because of it" not in text, firmware
slow = say(more.replace("clean, internal drive", "not known, a drive does not answer"))
assert "a drive does not answer. Nothing goes into" in slow and "WARNING" not in slow
assert "backports" not in say(more.replace("clean, internal drive", "none"))
others = "Other GT7 payloads: none; other payloads: 4\n"
assert "others: 4." not in say(more) and "none; other payloads: 4." in say(more + others) and "or was loaded under another name" in say(more + others)
named = say(more + others.replace("none", "GT7Patcher, gt7-server"))
assert "GT7Patcher, gt7-server; other payloads: 4. They change GT7 in memory" in named and "under another name" not in named
# An original copy is no changed one; one byte more and it is.
sold = START.format(firmware="13.60", stage="patch write failed", places="Places: 512 checked, 510 fit, 2 do not fit\n- Offline Mode: 510 of 512 fit, not: 0x834048=c1e105 0x55e4c8a=591335000013\n")
assert "nobody has changed this copy" in say(sold) and "1.0.1 or newer" in say(sold) and "known offline patch" not in say(sold)
for other in (sold.replace("c1e105", "c1e106"), sold.replace("2 do not", "3 do not")):
    assert "nobody has changed this copy" not in say(other) and "known offline patch" in say(other)
number = say(sold.replace("0x834048=c1e105 ", "").replace("2 do not", "1 do not").replace("Places:", "SDK version in GT7: 12.00, 091341000012, the code is an original copy's\nPlaces:").replace("591335000013", "091341000012"))
assert "Only the SDK version does not fit" in number and "SDK version in GT7: 12.00, 091341000012, the code is" in number and "known offline patch" not in number
assert "an original copy as far" in say(START.format(firmware="13.60", stage="saved patches applied", places="SDK version in GT7: 13.00, 591335000013, the code is an original copy's\n" + FITS))
assert "Nothing goes into GT7 because of it" not in say(more.replace("clean, internal", "original copy, internal"))
# Firmware 14: a copy whose program the console keeps to itself.
KEPT = report.replace("Places:", "Code of GT7: {} places could be read{}\nPlaces:")
kept = say(KEPT.format("0 of 6", ", locked by the PS5 (disc or PS Store copy on firmware 14)"))
assert "LOCKED COPY" in kept and "that is new" not in kept and "4 of 6 places could be read: that is new" in say(KEPT.format("4 of 6", ", locked by the PS5"))
assert "no locked copy" in say(KEPT.format("6 of 6", "")) and "Only 5 of 6" in say(KEPT.format("5 of 6", "")) and "locked copy" not in say(report).lower()
# The dealers' list: how GT7 gets it, and what the file says.
FILE_SAYS = {"no folder": "never reached /data", "no file": "may not write there", "file 183983 bytes": "the fault is behind the list", "file 183925 bytes": "not the usual one", "file 2 bytes": "not the usual one"}
for how in ("usual list, GT7 reaches /data", "usual list, GT7 has no /data, from memory", "Offline Mode was off at the last start", "not looked at yet"):
    for file, means in FILE_SAYS.items():
        text = say(report + f"Dealers: {how}, {file}\n")
        assert f"Car dealers: {how}, {file}.\n" in text and ("older than 1.7 beta 4" in text) == ("no /data" in how), text
        assert [other for other in set(FILE_SAYS.values()) if other in text] == [means], text
text = say(report + "Dealers: list changed by the player, GT7 reaches /data, file 183983 bytes\n")
assert "not the usual one" in text and "behind" not in text
assert "Car dealers" not in say(report) and "older than 1.7 beta 4" in say(report + "Dealers: usual list, GT7 has no /data, from memory")
assert say("hello") == "This is not a report." and "newer form" in say("GT7 Enhanced Edition report 2\n")
print("read report: ok")
