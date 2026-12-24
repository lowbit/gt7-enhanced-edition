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
    files = "\n\nGame files, read in the browser:\neboot.bin: not known, 110576035 bytes, SHA-256 " + "a" * 64 + "\n" + "\n".join(lines) + "\nk9.psp: clean, 4135904 bytes, SHA-256 " + "b" * 64
    return START.format(firmware="13.00", stage="patch write failed", places=MISFIT) + files


assert program.count == 1491 and len(old) == 26 and None not in old
assert program.address(0) == 0 and program.at(program.address(1490)) == 1490 and program.at(0x3f10000) == 1009
good = say(START.format(firmware="13.40", stage="saved patches applied", places=FITS))
assert "not tested by us" in good and "All 760 places fit" in good and "Everything went in" in good
assert "not in the payload's tables" in say(START.format(firmware="14.22, not in the tables", stage="not GT7", places="Places: 0 checked, 0 fit, 0 do not fit"))
bad = say(START.format(firmware="13.00", stage="patch write failed", places=MISFIT))
assert "8 of 760 places do not fit, in: Offline Mode\n" in bad and "after eboot.bin was chosen" in bad and "not tested" not in bad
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
