#!/usr/bin/env python3
"""Package an A30 build into a release zip.

The archive uses the A30PORTS layout: the launcher sits next to a game folder
of the same name.  For this build that is ``Paper Mario.sh`` plus a
``Paper Mario`` folder containing the stripped binary, the save-state range
table, the port's o2r and the ROM version map.

The ROM itself is never packaged.

Contents:
    Paper Mario.sh
    Paper Mario/paperboat
    Paper Mario/state_ranges.bin
    Paper Mario/paperboat.o2r
    Paper Mario/config.yml
    BUILD.txt

Usage: package.py <builddir> <out.zip> [launcher]
"""
import hashlib
import os
import sys
import time
import zipfile

GAME_DIR = "Paper Mario"
LAUNCHER_NAME = "Paper Mario.sh"


def main():
    if len(sys.argv) < 3:
        print(__doc__)
        return 2
    build, out = sys.argv[1], sys.argv[2]
    launcher = sys.argv[3] if len(sys.argv) > 3 else None

    binary = os.path.join(build, "paperboat.stripped")
    if not os.path.exists(binary):
        binary = os.path.join(build, "paperboat")

    here = os.path.dirname(os.path.abspath(__file__))
    entries = [
        (f"{GAME_DIR}/paperboat", binary),
        (f"{GAME_DIR}/state_ranges.bin", os.path.join(build, "state_ranges.bin")),
        (f"{GAME_DIR}/paperboat.o2r", os.path.join(build, "paperboat.o2r")),
        # Accept both the standard US dump and the alternate dump used by the
        # handheld test unit (same build, different header bytes).
        (f"{GAME_DIR}/config.yml", os.path.join(here, "rom-config.yml")),
    ]
    if launcher:
        entries.append((LAUNCHER_NAME, launcher))

    missing = [name for name, path in entries if not os.path.exists(path)]
    if missing:
        print("missing files: " + ", ".join(missing), file=sys.stderr)
        return 1

    md5 = hashlib.md5(open(binary, "rb").read()).hexdigest()
    size = os.path.getsize(binary)
    with zipfile.ZipFile(out, "w", zipfile.ZIP_DEFLATED) as z:
        for name, path in entries:
            z.write(path, name)
        z.writestr(
            "BUILD.txt",
            f"Paper Mario A30 build\nbinary md5 {md5}\nbinary size {size}\n"
            f"packed {time.strftime('%Y-%m-%d %H:%M')}\n",
        )
    print(f"packaged {out} ({os.path.getsize(out)} bytes, binary md5 {md5})")
    return 0


if __name__ == "__main__":
    sys.exit(main())
