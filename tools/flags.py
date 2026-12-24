#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Build web/flags.png, one picture with the flag of every country in data/countries.json.

    uv run --no-project --with pillow --with resvg-py python tools/flags.py <flags/4x3 folder of the flag-icons package>

The list is in the order of the saved setting: new countries go to its end. Its codes must be ones the game knows."""
import io
import json
import sys
from pathlib import Path

import resvg_py
from PIL import Image

ROOT = Path(__file__).resolve().parents[1]
WIDTH, HEIGHT, COLUMNS = 80, 60, 8  # web/js/settings.js and web/style.css know these


def main():
    codes = [code for code, _ in json.loads((ROOT / "data/countries.json").read_text(encoding="utf-8"))]
    sheet = Image.new("RGB", (COLUMNS * WIDTH, -(-len(codes) // COLUMNS) * HEIGHT))
    for i, code in enumerate(codes):
        svg = (Path(sys.argv[1]) / f"{code.lower()}.svg").read_text(encoding="utf-8")
        flag = Image.open(io.BytesIO(bytes(resvg_py.svg_to_bytes(svg_string=svg, width=WIDTH * 4)))).convert("RGB")
        sheet.paste(flag.resize((WIDTH, HEIGHT), Image.LANCZOS), (i % COLUMNS * WIDTH, i // COLUMNS * HEIGHT))
    out = ROOT / "web/flags.png"
    sheet.quantize(128, Image.Quantize.MEDIANCUT, dither=Image.Dither.NONE).save(out, optimize=True)
    print(len(codes), "flags,", out.stat().st_size, "bytes")


if __name__ == "__main__":
    main()
