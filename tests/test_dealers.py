# SPDX-License-Identifier: GPL-3.0-only
"""The dealers' list before and after GT7 starts (src/dealers.c, built as build/test_dealers) and the prices in the patch.

The old list is made from the one in the patch and the old prices in data/dealers.json. That it is byte for
byte the one GT7Patcher wrote shows in its checksum, which src/dealers.c has.
"""
import json
import shutil
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "tools"))
import dealers  # noqa: E402

FILE = ROOT / "build/dealers/shop_catalog_1710.json"
ASIDE = Path(str(FILE) + ".invalid")
OLD, BROKEN = "Dealers: list with the old prices deleted, GT7 has the new one", "Dealers: broken list moved to .invalid, GT7 has its own"
SANDBOX = ROOT / "build/dealers/sandbox"
GAME = SANDBOX / "PPSA01317_000"
COPY = GAME / "download0/shop_catalog_1710.json"


def lists():
    new = dealers.unpack(dealers.read_patch(dealers.PATCH.read_text(encoding="ascii")))
    shops, was = json.loads(new), {(c["dealer"], c["car"]): c["was"] for c in json.loads(dealers.DATA.read_text(encoding="utf-8"))}
    for kind, car in dealers.cars_of(shops):
        car["price"] = was[kind, car["car_parameter"]["car_label"]]
    return new, dealers.written(shops)


def start(*how):
    return subprocess.run([ROOT / "build/test_dealers", *how], cwd=ROOT, capture_output=True, text=True, check=True, timeout=60).stdout.splitlines()


def prepare(content, *refuse):
    """(what it says, the file after it, the file it was moved to)"""
    ASIDE.unlink(missing_ok=True)
    FILE.unlink(missing_ok=True)
    if content is not None:
        FILE.write_bytes(content)
    said = start(*refuse)[:-1]
    assert len(said) < 2
    return said[0] if said else "nothing", FILE.read_bytes() if FILE.exists() else None, ASIDE.read_bytes() if ASIDE.exists() else None


def folders(*names):
    shutil.rmtree(SANDBOX, ignore_errors=True)
    for name in names:
        (SANDBOX / name).mkdir(parents=True)


def seconds(new, old):
    """What is seen of the running GT7, and a list of the player that it cannot read itself."""
    own = old.replace(b'"price":173800', b'"price":173801', 1)
    at, data = "PPSA01317_000/download0", "PPSA01317_000/data/gt7-ee"
    memory, reaches = "5 Dealers: GT7 has no /data, its list comes from memory", "1 Dealers: GT7 reaches /data"
    given = "5 Dealers: GT7 has no /data, the list of the player was given to it"
    not_given = "20 Dealers: GT7 has no /data, and the list of the player could not be given to it lost"
    no_way = "GT7 has no /data, could not be given to it, so it has the usual one"
    size = f"file {len(own)} bytes"
    assert len(new) == 183983
    # Without ShadowMountPlus and with it, the usual list or none: nothing is written anywhere.
    for content in (None, new):
        FILE.unlink(missing_ok=True)
        if content:
            FILE.write_bytes(content)
        there = "file 183983 bytes" if content else "no file"
        folders(at)
        assert start("40") == [memory, f"usual list, GT7 has no /data, from memory, {there}"] and not list(COPY.parent.iterdir())
        folders(at, data)
        assert start("40") == [reaches, f"usual list, GT7 reaches /data, {there}"] and not list(COPY.parent.iterdir())
        assert start() == [f"usual list, not known yet if GT7 reaches /data, {there}"]
    # A folder that ShadowMountPlus made and left empty is no /data.
    folders(at, "PPSA01317_000/data")
    assert start("9")[0] == memory
    FILE.write_bytes(own)
    # The player's list: GT7 reads it itself.
    folders(at, data)
    assert start("40") == [reaches, f"list changed by the player, GT7 reaches /data, {size}"] and not COPY.exists()
    # Or it gets a copy, the same one again, a newer one, and none any more.
    folders(at, "PPSA01317_x", "PPSA01317_003.old/download0", "PPSA01316_004/download0", "PPSA01317", "CUSA00001_000/download0")
    assert start("4") == [f"list changed by the player, not known yet if GT7 reaches /data, {size}"] and not COPY.exists()
    assert start("40") == [given, f"list changed by the player, GT7 has no /data, given to it, {size}"] and COPY.read_bytes() == own
    before = COPY.stat().st_ino
    assert start("40")[0] == given and COPY.stat().st_ino == before
    FILE.write_bytes(own + b"\n")
    assert start("40")[0] == given and COPY.read_bytes() == own + b"\n" and [p.name for p in COPY.parent.iterdir()] == [COPY.name]
    assert start("40", "off") == [f"Offline Mode was off at the last start, file {len(own) + 1} bytes"] and COPY.exists()
    FILE.write_bytes(own)
    # A write may take only a part. And a start in the middle has its own five seconds.
    assert start("40", "pieces")[0] == given and COPY.read_bytes() == own
    COPY.unlink()
    assert start("40", "again")[0] == given.replace("5", "10", 1) and COPY.read_bytes() == own
    for gone in (None, new, old, own[:-1]):
        COPY.write_bytes(own)
        FILE.unlink(missing_ok=True)
        if gone:
            FILE.write_bytes(gone)
        assert start("40")[-2] == memory and not COPY.exists(), gone and len(gone)
    ASIDE.unlink()
    # GT7's folder has the highest number, and may come late.
    FILE.write_bytes(own)
    folders(at, "PPSA01317_002/download0")
    assert start("40")[0] == given and not COPY.exists() and (SANDBOX / "PPSA01317_002/download0" / COPY.name).read_bytes() == own
    folders()
    assert start("40") == ["20 Dealers: the folder of the running GT7 was not found", f"list changed by the player, not known if GT7 reaches /data, {size}"]
    # It cannot be given: the player hears of it once, and nothing half done stays.
    folders("PPSA01317_000")
    assert start("40") == [not_given, f"list changed by the player, {no_way}, {size}"]
    folders(at)
    assert start("40", "refuse")[0] == not_given and not COPY.exists()
    # The disk is full: an older copy goes, too, or GT7 would have neither this list nor the usual one.
    folders(at)
    for older in (None, new):
        if older:
            COPY.write_bytes(older)
        assert start("40", "full")[0] == not_given and not list(COPY.parent.iterdir())
    # Nothing is mounted there: GT7 would not see the copy.
    assert start("40", "unmounted")[0] == not_given and not list(COPY.parent.iterdir())
    # One that the payload cannot read, here a folder and one that is too large, is not the usual list.
    for unreadable in (None, bytes((4 << 20) + 1)):
        FILE.unlink(missing_ok=True)
        FILE.write_bytes(unreadable) if unreadable else FILE.mkdir()
        COPY.write_bytes(own)
        there = f"file {len(unreadable)} bytes" if unreadable else "no file"
        assert start("40")[1:] == [not_given, f"list that the payload cannot read, {no_way}, {there}"] and not COPY.exists()
        if not unreadable:
            FILE.rmdir()
    shutil.rmtree(SANDBOX)
    FILE.unlink()


def main():
    shutil.rmtree(FILE.parent, ignore_errors=True)
    assert start()[-1] == "usual list, not known yet if GT7 reaches /data, no folder"
    FILE.parent.mkdir(parents=True)
    new, old = lists()
    assert len(old) == 183925 and old != new
    assert prepare(old) == (OLD, None, None)
    # The new one, no file, and what a player made of either: untouched.
    for own in (new, old.replace(b'"price":173800', b'"price":173801', 1), old + b"\n", b"\xef\xbb\xbf" + json.dumps(json.loads(old), indent=1).encode(),
                b"{}", b'{"a":"}{\\"","b":[]}'):
        assert own != old and prepare(own) == ("nothing", own, None), own[:40]
    assert prepare(None) == ("nothing", None, None)
    # Cut off while it was written, or full of zeros after a power cut: kept beside, GT7 writes a new one.
    for whole in (new, old):
        for size in (0, 1, 2, *range(3, len(whole), 4999), len(whole) - 2, len(whole) - 1):
            for cut in (whole[:size], whole[:size] + bytes(len(whole) - size)):
                assert prepare(cut) == (BROKEN, None, cut), size
    assert prepare(b"}{}") == (BROKEN, None, b"}{}")
    # The PS5 refuses: nothing is half done, and the log says it.
    said, file, aside = prepare(old, "refuse")
    assert "cannot be deleted" in said and file == old and aside is None
    said, file, aside = prepare(old[:-1], "refuse")
    assert "cannot be moved" in said and file == old[:-1] and aside is None
    # Too large to be a list: left alone, and no start waits for it.
    huge = bytes((4 << 20) + 1)
    assert prepare(huge) == ("Dealers: the list cannot be read", huge, None)
    FILE.unlink()
    FILE.mkdir()
    try:
        assert "cannot be read" in start()[0] and FILE.is_dir()
    finally:
        FILE.rmdir()
    seconds(new, old)
    print("dealers: old list replaced, own list kept and given to GT7, broken one moved aside")


if __name__ == "__main__":
    main()
