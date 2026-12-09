#!/usr/bin/env python3
"""Raise the SDK framework's display-text limit from 32 to 96 characters.

Why
---
vst/vst.json sets "PARAM_TEXT_MAX": 96 for the original wrapper, because Noisestorm shows
status lines rather than short numbers:

    "48B.WAV - 256 frames"
    "DSS Synthdrums Watermark.xcf - 256 frames"      (41 chars)

Akai's SDK framework hard-codes the cap instead:

    const int kStr = 32;   // mpc_plugin.h, used by effGetParamDisplay
    copyString(str, kStr, p->displayText(index).c_str());

so under the SDK those readouts were cut at 31 characters -- the regression reported as
"several are truncated now".  96 matches the value the original has shipped with, which is
proven safe on the MPC (its wrapper writes up to PARAM_TEXT_MAX and full names display).

The plugin does not build the framework itself, so this edits the SDK in place.  Re-run it
after installing a new SDK drop:

    python3 sdk/tools/patch_sdk_display_limit.py

It is idempotent: a patched or already-matching file is left alone.  Exits 0 on success,
1 if the expected line could not be found (i.e. the SDK changed shape and needs a look).
"""
import os
import re
import sys

TARGET = 96
PATTERN = re.compile(r"(const int kStr = )(\d+)(;)")

# allow: .../mpc-plugin-builder-sdk-main/framework/mpc_plugin.h  (passed as argv[1])
# or a root containing framework/mpc_plugin.h
def locate(arg):
    if arg:
        p = os.path.join(os.path.abspath(arg), "framework", "mpc_plugin.h")
        if os.path.isfile(p):
            return p
        if os.path.basename(arg) == "mpc_plugin.h" and os.path.isfile(arg):
            return os.path.abspath(arg)
    here = os.path.dirname(os.path.abspath(__file__))
    for root in (os.path.join(os.path.dirname(here), os.pardir),
                 os.path.expanduser("~/Development/Akai MPC SDK 2026")):
        p = os.path.normpath(os.path.join(root, "framework", "mpc_plugin.h"))
        if os.path.isfile(p):
            return p
    return None


def patch(path):
    src = open(path, encoding="utf-8").read()
    m = PATTERN.search(src)
    if not m:
        print("patch_sdk_display_limit: no 'const int kStr = N;' in %s" % path, file=sys.stderr)
        return 1
    have = int(m.group(2))
    if have >= TARGET:
        print("patch_sdk_display_limit: kStr already %d (>= %d), nothing to do" % (have, TARGET))
        return 0
    out = PATTERN.sub(lambda mm: "%s%d%s" % (mm.group(1), TARGET, mm.group(3)), src, count=1)
    open(path, "w", encoding="utf-8").write(out)
    print("patch_sdk_display_limit: %d -> %d in %s" % (have, TARGET, path))
    print("  (raise of %s'defines' -> PARAM_TEXT_MAX; re-run this after an SDK update)"
          % os.path.join(os.path.dirname(os.path.dirname(path)), os.pardir, "vst", "vst.json"))
    return 0


if __name__ == "__main__":
    sys.exit(patch(locate(sys.argv[1] if len(sys.argv) > 1 else None)))
