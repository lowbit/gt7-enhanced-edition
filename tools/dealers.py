#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""The prices of the used and legend car dealers in Offline Mode.

The cars, colours, mileage and order are those of the community's offline patch: a JSON text,
packed with zlib, in patches/offline_mode.S. data/dealers.json holds the price of each car: the
last one players paid online, from the day by day list of ddm999/gt7info.

    python3 tools/dealers.py                     puts the prices into the patch and writes docs/dealers.md
    python3 tools/dealers.py --check             changes nothing, checks all of it (part of make test)
    python3 tools/dealers.py --renew <gt7info>   first takes newer prices from a clone of ddm999/gt7info

GT7 writes the list to /data/gt7offline/shop_catalog_1710.json once and then reads that file; where it
cannot reach /data it unpacks the list in memory. After a change of the list, add the checksum of the one
before (printed here) to the earlier ones in src/dealers.c, or players keep it, and put in the new one as
the present one. Run tools/clean_sites.py after a change, too.
"""
import csv
import hashlib
import json
import re
import sys
import zlib
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
PATCH, DATA, DOC = ROOT / "patches/offline_mode.S", ROOT / "data/dealers.json", ROOT / "docs/dealers.md"
LIST, LIST_END = 0x59e4ce0, 0x59e7b40  # after it comes the event hook (src/event_hook.h)
SECTION = 0x400
# The code that unpacks and writes the list has its sizes in it: address of the number, what is added to the size.
UNPACKED = {0x430e767: 1, 0x430e790: 0, 0x430e7d0: 0, 0x430ee62: 0, 0x430eeba: 0}
PACKED = 0x430ee57
# Everything but the prices, as it was in GT7Patcher 0.41.
CARS_SHA256 = "aa93e8d3a8b1fb796d90cc958d4175af22df5c5eccad328b21699ddc76e8d32c"
DEALERS = {"used": "used_car_dealer", "legend": "legend_car_dealer"}
HEAD = re.compile(r'\.section \.patch\.(\d{4})\.([0-9a-f]{8}),"a",@progbits')


def read_patch(text):
    """{address: (line, place in it, value)} of every byte."""
    found, address = {}, None
    for number, line in enumerate(text.split("\n")):
        if head := HEAD.fullmatch(line):
            address = int(head[2], 16)
        elif line.startswith(".byte "):
            for place, value in enumerate(line[6:].split(", ")):
                found[address] = number, place, int(value, 16)
                address += 1
    return found


def size_bytes(size):
    return size.to_bytes(3, "little")


def unpack(at):
    """The list as GT7 unpacks it, with the sizes in the code checked."""
    packed = bytes(at.get(a, (0, 0, 0))[2] for a in range(LIST, LIST_END))
    stream = zlib.decompressobj()
    text = stream.decompress(packed)
    size = len(packed) - len(stream.unused_data)
    assert stream.eof and not any(packed[size:])
    read = lambda a, n: bytes(at[a + i][2] for i in range(n))
    assert read(PACKED, 2) == size_bytes(size)[:2], "packed size"
    for address, more in UNPACKED.items():
        assert read(address, 3) == size_bytes(len(text) + more), f"size at {address:#x}"
    return text


def pack(text, at, new):
    lines = text.split("\n")
    # Of the ways zlib has, this one is the smallest for this text.
    way = zlib.compressobj(9, zlib.DEFLATED, 15, 9, zlib.Z_FILTERED)
    packed = way.compress(new) + way.flush()
    assert len(packed) <= LIST_END - LIST, f"{len(packed) - (LIST_END - LIST)} bytes too long"
    numbers = {PACKED: size_bytes(len(packed))[:2]} | {a: size_bytes(len(new) + more) for a, more in UNPACKED.items()}
    for address, value in numbers.items():
        for i, byte in enumerate(value):
            number, place, _ = at[address + i]
            values = lines[number][6:].split(", ")
            values[place] = f"0x{byte:02x}"
            lines[number] = ".byte " + ", ".join(values)
    heads = [(i, int(h[1]), int(h[2], 16)) for i, line in enumerate(lines) if (h := HEAD.fullmatch(line))]
    old = [h for h in heads if LIST <= h[2] < LIST_END]
    first, number = old[0][0], old[0][1]
    last = old[-1][0] + 1
    while last < len(lines) and lines[last].startswith(".byte"):
        last += 1
    sections = []
    for start in range(0, len(packed), SECTION):
        part = packed[start:start + SECTION]
        sections += [""] * bool(start) + [f'.section .patch.{number:04d}.{LIST + start:08x},"a",@progbits']
        sections += [".byte " + ", ".join(f"0x{b:02x}" for b in part[i:i + 16]) for i in range(0, len(part), 16)]
        number += 1
    return "\n".join(lines[:first] + sections + lines[last:])


def cars_of(shops):
    return [(kind, car) for kind, key in DEALERS.items() for car in shops[key]["online_car_shop"]["cars"]]


def written(shops):
    return json.dumps(shops, separators=(",", ":")).encode()


def renew(data, folder):
    for kind in DEALERS:
        paid = {}
        for path in sorted((Path(folder) / "_data" / kind).glob("[0-9][0-9]-[0-9][0-9]-[0-9][0-9].csv")):
            with open(path, encoding="utf-8") as file:
                for row in csv.DictReader(file):
                    paid.setdefault(int(row["id"]), []).append((int(row["cr"]), "20" + path.stem))
        for car in data:
            if car["dealer"] == kind and car["id"] in paid:
                car["price"], car["seen"] = paid[car["id"]][-1]
                car["lowest"] = min(price for price, _ in paid[car["id"]])
    lines = ",\n".join("  " + json.dumps(car, ensure_ascii=False) for car in data)
    DATA.write_bytes(f"[\n{lines}\n]\n".encode())


def document(data):
    dearer = sorted(data, key=lambda car: car["was"] - car["price"])
    total = lambda kind, key: f'{sum(car[key] for car in data if car["dealer"] == kind):,}'
    count = lambda kind: sum(car["dealer"] == kind for car in data)
    full = lambda car: car["name"] if car["name"].startswith(car["maker"]) else f'{car["maker"]} {car["name"]}'
    rows = [f'| {full(car)} | {car["was"]:,} | {car["price"]:,} |'
            for kind, n in (("legend", 12), ("used", 12))
            for car in [c for c in dearer if c["dealer"] == kind][:n]]
    lower = sum(car["price"] < car["was"] for car in data)
    return "\n".join([
        "# Prices at the car dealers", "",
        "Generated by `tools/dealers.py` from `data/dealers.json`, which has every car.", "",
        "Offline Mode brings its own list for the used and the legend car dealer, because the online one comes from the "
        "servers. The list of the community's offline patch was cheaper than the game, on purpose, to save grinding. In "
        "this edition each car costs what players last paid for it online, up to "
        f'{max(car["seen"] for car in data)}, from the day by day list of [ddm999/gt7info](https://github.com/ddm999/gt7info).', "",
        "- The cars, their colours, their mileage, the order and the hourly rotation are unchanged.",
        "- A used car has one price in the list, whichever of its colours and mileages is on offer.",
        f"- {lower} of {len(data)} cars cost less than in the old list, all others the same or more.",
        "- Brand Central has the game's own prices, and needs no invitations.",
        "- A `/data/gt7offline/shop_catalog_1710.json` with the old prices is replaced at the next start of GT7. One that "
        "you changed yourself is kept. Delete it to get this list.",
        "- GT7 can write and read that file only with ShadowMountPlus 1.7 beta 4 or newer, loaded before GT7. Without it the "
        "dealers have the same list, from memory, and a list you changed is copied to GT7's own folder at each start.", "",
        "| Dealer | Cars | All together, old list | All together, now |", "|---|---|---|---|",
        f'| Legend cars | {count("legend")} | {total("legend", "was")} | {total("legend", "price")} |',
        f'| Used cars | {count("used")} | {total("used", "was")} | {total("used", "price")} |', "",
        "The largest differences, 12 legend cars and 12 used cars:", "",
        "| Car | Old list | Now |", "|---|---|---|", *rows, ""])


def main():
    text = PATCH.read_text(encoding="ascii")
    at = read_patch(text)
    old = unpack(at)
    shops, data = json.loads(old), json.loads(DATA.read_text(encoding="utf-8"))
    if sys.argv[1:2] == ["--renew"]:
        renew(data, sys.argv[2])
    price = {(car["dealer"], car["car"]): car for car in data}
    assert written(shops) == old and len(price) == len(data) == len(cars_of(shops)) == 226
    for kind, car in cars_of(shops):
        entry = price[kind, car["car_parameter"]["car_label"]]
        assert type(entry["price"]) is int and 0 < entry["lowest"] <= entry["price"] <= 20_000_000, entry
        car["price"] = entry["price"]
    new = written(shops)
    for _, car in cars_of(shops):
        car["price"] = 0
    assert hashlib.sha256(written(shops)).hexdigest() == CARS_SHA256, "more than the prices has changed"
    if "--check" in sys.argv:
        assert new == old, "the patch has other prices than data/dealers.json"
        assert DOC.read_text(encoding="utf-8") == document(data), "docs/dealers.md is old"
        print(f"dealers: {len(data)} cars, the same as before, none below its lowest price online")
        return
    DOC.write_bytes(document(data).encode())
    if new != old:
        value = 0xcbf29ce484222325
        for byte in old:
            value = (value ^ byte) * 0x100000001b3 & 0xffffffffffffffff
        text = pack(text, at, new)
        assert unpack(read_patch(text)) == new
        PATCH.write_bytes(text.encode("ascii"))
        print(f"the list before: {{{len(old)}, 0x{value:016x}}}")


if __name__ == "__main__":
    main()
