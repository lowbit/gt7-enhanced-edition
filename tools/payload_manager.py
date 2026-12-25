#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""The two files that make a release a source for PS5 Payload Manager: payloads.json and icons.json.

    python3 tools/payload_manager.py <gt7-ee.elf> <output folder>

Every release carries both. Payload Manager gets them at an address that never changes:
https://github.com/lowbit/gt7-enhanced-edition/releases/latest/download/payloads.json

The format is in CUSTOM_REPOSITORIES.md of itsPLK/ps5-payload-manager. The id must stay the same: Payload Manager
keeps a payload in its place, and in the autoload list, by source address and id.
"""
import base64
import hashlib
import json
import os
import re
import sys
from datetime import datetime, timezone
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
REPO = os.environ.get("GITHUB_REPOSITORY", "lowbit/gt7-enhanced-edition")
ID, NAME, FILE = "gt7-ee", "GT7 Enhanced Edition", "gt7-ee.elf"
ICON_LIMIT = 12288  # characters Payload Manager takes for one icon


def main():
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    elf, out = Path(sys.argv[1]).read_bytes(), Path(sys.argv[2])
    if elf[:4] != b"\x7fELF":
        sys.exit(f"{sys.argv[1]} is not an ELF file")
    tag = "v" + re.search(r'^#define VERSION "(.+)"$', (ROOT / "src/main.c").read_text("utf-8"), re.M)[1]
    icon = "data:image/png;base64," + base64.b64encode((ROOT / "assets/payload-manager.png").read_bytes()).decode()
    if len(icon) > ICON_LIMIT:
        sys.exit(f"The icon has {len(icon)} characters, Payload Manager takes {ICON_LIMIT}")
    payload = {
        "id": ID,
        "name": NAME,
        "filename": FILE,
        "url": f"https://github.com/{REPO}/releases/download/{tag}/{FILE}",
        "version": tag,
        "last_update": datetime.now(timezone.utc).strftime("%Y-%m-%d"),
        "checksum": hashlib.sha256(elf).hexdigest(),
        "category": "Games",
        "author": REPO.split("/")[0],
        "description": "Gran Turismo 7 offline, with your online career. For PPSA01317 and PPSA01316, version 01.710.000. "
                       "Load it before you start the game, never together with GT7Patcher.",
        "details_url": f"https://raw.githubusercontent.com/{REPO}/{tag}/README.md",
        "source": f"https://github.com/{REPO}",
        "icon_key": ID,
    }
    out.mkdir(parents=True, exist_ok=True)
    for name, data in ("payloads.json", {"name": NAME, "icons_url": "icons.json", "payloads": [payload]}), ("icons.json", {"icons": {ID: icon}}):
        (out / name).write_text(json.dumps(data, indent=2) + "\n", "utf-8", newline="\n")
    print(json.dumps(payload, indent=2))


if __name__ == "__main__":
    main()
