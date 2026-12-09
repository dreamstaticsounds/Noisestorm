#!/usr/bin/env python3
"""Mirror the stock noisetables into user-data/noisetables, pre-truncated to what the engine
can actually use.

    python3 tools/sync_noisetables.py [--check]

Source  <repo>/../Noisetable files/     (the maintained stock set)
Dest    <repo>/user-data/noisetables/   (what build.sh ships with --extra user-data/noisetables:noisetables)

The engine reads at most WT_MAX_BYTES (512 KB, src/engine.c) of a file into its wavetable and
marks the rest "truncated", so everything past the first 512 KB never reaches the DSP.  Shipping
the full files would put ~19 MB in every zip for bytes that change nothing: each file is copied
cut to 512 KB instead, which plays identically.  Files already at or under that size are copied
byte for byte.

Deletions (a file in Dest that the source no longer has) are reported and removed, so Dest is a
faithful mirror; --check only reports and exits non-zero when anything would change."""
import os
import sys

HERE = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SRC = os.path.normpath(os.path.join(HERE, "..", "Noisetable files"))
DST = os.path.join(HERE, "user-data", "noisetables")
LIMIT = 512 * 1024            # src/engine.c WT_MAX_BYTES


def main():
    check = "--check" in sys.argv
    if not os.path.isdir(SRC):
        sys.exit("sync_noisetables: no such source folder: %s" % SRC)
    os.makedirs(DST, exist_ok=True)
    changed, kept = [], 0
    want = set()
    for name in sorted(os.listdir(SRC)):
        sp = os.path.join(SRC, name)
        if not os.path.isfile(sp):
            continue
        want.add(name)
        dp = os.path.join(DST, name)
        with open(sp, "rb") as f:
            data = f.read(LIMIT)
        if os.path.isfile(dp):
            with open(dp, "rb") as f:
                if f.read() == data:
                    kept += 1
                    continue
        changed.append("%s%s" % (name, "" if os.path.getsize(sp) <= LIMIT else
                                 "  (%d -> %d bytes)" % (os.path.getsize(sp), len(data))))
        if not check:
            with open(dp, "wb") as f:
                f.write(data)
    gone = sorted(set(os.listdir(DST)) - want)
    if gone and not check:
        for name in gone:
            os.remove(os.path.join(DST, name))

    total = sum(os.path.getsize(os.path.join(DST, n)) for n in os.listdir(DST)
                if os.path.isfile(os.path.join(DST, n)))
    print("sync_noisetables: %s -> %s" % (SRC, DST))
    print("  %d up to date, %d %s, %d %s" % (kept, len(changed), "changed" if check else "written",
                                             len(gone), "to remove" if check else "removed"))
    for line in changed:
        print("    " + line)
    for name in gone:
        print("    - " + name)
    print("  shipped size: %.1f MB (the engine only ever reads the first 512 KB of a file)"
          % (total / (1024.0 * 1024.0)))
    if check and (changed or gone):
        sys.exit(1)


main()
