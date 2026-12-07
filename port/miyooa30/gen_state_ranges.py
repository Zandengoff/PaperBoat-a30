#!/usr/bin/env python3
"""Condense a GNU ld map into state_ranges.bin for PaperBoat's save states.

The game's mutable state lives in ordinary .data/.bss sections, interleaved with
libultraship/SDL/ImGui. This walks the map, keeps the sections that come from the
decomp game objects (Paperboat.dir/src/, excluding src/port/ which is engine-side
port code), merges adjacent ranges and writes a compact table:

    'PBSR' | u32 version | u32 build_hash | u32 count | count*(u32 addr,u32 size)

Usage: gen_state_ranges.py <map> <out.bin>
"""
import re
import struct
import sys

IN = re.compile(r'^\s+0x([0-9a-fA-F]+)\s+0x([0-9a-fA-F]+)\s+(\S+)\s*$')
WANT = ('.data', '.bss')
EXCLUDE = ('/src/port/', 'src/port/')

def main():
    if len(sys.argv) != 3:
        print(__doc__)
        return 2
    mappath, outpath = sys.argv[1], sys.argv[2]
    sect = None
    sections = []
    ranges = []
    with open(mappath, errors='replace') as f:
        for line in f:
            if line.startswith('.'):
                sect = line.split()[0]
                continue
            if sect not in WANT:
                continue
            m = IN.match(line)
            if not m:
                continue
            addr, size, path = int(m.group(1), 16), int(m.group(2), 16), m.group(3)
            if size == 0:
                continue
            if 'Paperboat.dir/src/' not in path:
                continue
            if any(x in path for x in EXCLUDE):
                continue
            sections.append((addr, size))
            ranges.append((addr, addr + size))
    ranges.sort()
    merged = []
    for a, b in ranges:
        if merged and a <= merged[-1][1]:
            merged[-1][1] = max(merged[-1][1], b)
        else:
            merged.append([a, b])
    # FNV-1a over the *unmerged* sections, so any rebuild that moves a symbol
    # (even inside a merged range) changes the build hash and rejects stale
    # save states instead of restoring bytes at the wrong offset.
    h = 2166136261
    sections.sort()
    for a, sz in sections:
        for v in (a, sz):
            h = ((h ^ (v & 0xFFFFFFFF)) * 16777619) & 0xFFFFFFFF
    with open(outpath, 'wb') as f:
        f.write(b'PBSR')
        f.write(struct.pack('<III', 1, h, len(merged)))
        for a, b in merged:
            f.write(struct.pack('<II', a, b - a))
    total = sum(b - a for a, b in merged)
    print(f"state_ranges: {len(merged)} ranges, {total/1048576:.2f} MiB, hash {h:08x} -> {outpath}")
    return 0

if __name__ == '__main__':
    sys.exit(main())
