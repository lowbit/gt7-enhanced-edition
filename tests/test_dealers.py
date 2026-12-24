# SPDX-License-Identifier: GPL-3.0-only
"""The dealers' list before GT7 starts (src/dealers.c, built as build/test_dealers) and the prices in the patch.

The old list is made from the one in the patch and the old prices in data/dealers.json. That it is byte for
byte the one GT7Patcher wrote shows in its checksum, which src/dealers.c has.
"""
import json
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "tools"))
import dealers  # noqa: E402

FILE = ROOT / "build/dealers/shop_catalog_1710.json"
ASIDE = Path(str(FILE) + ".invalid")
OLD, BROKEN = "Dealers: list with the old prices deleted, GT7 writes the new one", "Dealers: broken list moved to .invalid, GT7 writes a new one"


def lists():
    new = dealers.unpack(dealers.read_patch(dealers.PATCH.read_text(encoding="ascii")))
    shops, was = json.loads(new), {(c["dealer"], c["car"]): c["was"] for c in json.loads(dealers.DATA.read_text(encoding="utf-8"))}
    for kind, car in dealers.cars_of(shops):
        car["price"] = was[kind, car["car_parameter"]["car_label"]]
    return new, dealers.written(shops)


def prepare(content, *refuse):
    """(what it says, the file after it, the file it was moved to)"""
    ASIDE.unlink(missing_ok=True)
    FILE.unlink(missing_ok=True)
    if content is not None:
        FILE.write_bytes(content)
    said = subprocess.run([ROOT / "build/test_dealers", *refuse], cwd=ROOT, capture_output=True, text=True, check=True).stdout.strip()
    return said, FILE.read_bytes() if FILE.exists() else None, ASIDE.read_bytes() if ASIDE.exists() else None


def main():
    FILE.parent.mkdir(parents=True, exist_ok=True)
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
        assert "cannot be read" in subprocess.run([ROOT / "build/test_dealers"], cwd=ROOT, capture_output=True, text=True, check=True).stdout and FILE.is_dir()
    finally:
        FILE.rmdir()
    print("dealers: old list replaced, own list kept, broken one moved aside")


if __name__ == "__main__":
    main()
