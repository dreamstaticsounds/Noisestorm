#!/usr/bin/env python3
"""Rewrap .xpl state payloads in the FxBk wrapper the MPC's preset loader requires.

Device-verified loading matrix (Undead Fax Machine variant tests, 2026-11-18):

  <state>    juce  FxBk   loads        (the device's own shape)
  <state64>  std   FxBk   loads        (Akai docs/presets.md shape -- this tool's output)
  <state64>  juce  any    "unable to load"  (state64 decoder is standard base64)
  <state64>  std   bare   silent no-op (no CcnK -> loader bails; chunk never applied)

Converters that emit bare MPCP ("the SDK loader wants MPCP at byte 0") produce the
silent-no-op shape: the host strips FxBk before effSetChunk, so the FILE must wrap.

For every <state>/<state64> body that is a bare MPCP chunk, this rewrites it as
std-base64 FxBk: <device template header> + u32 chunk-len + MPCP.  The 156-byte
header is cloned from a device-written preset (default: Undead Fax Machine.xpl)
so fxID/fxVersion/progName match exactly what the MPC itself writes.  Every other
byte of the XML (PLUGIN block, CRLF endings, ...) is preserved; each output is
verified to decode back to the same MPCP payload.

Usage:
  python3 xpl_rewrap_fxbk.py "Presets dir" "out dir" [--template device.xpl]
  python3 xpl_rewrap_fxbk.py file.xpl "out dir"      (single file)
"""
import glob
import os
import re
import struct
import sys

import xpl_convert as xc

DEFAULT_TEMPLATE = os.path.join(
    os.path.dirname(os.path.abspath(__file__)),
    "..", "..", "..", "Noisestorm 1.1.0 Preset Fiasco", "Undead Fax Machine.xpl")


def device_header_template(path):
    """The 156-byte FxBk prefix of a device-written preset."""
    with open(path, encoding="utf-8", errors="replace", newline="") as f:
        text = f.read()
    _e, enc, body, _m = xc.find_state(text)
    blob = xc.decode(body, enc)
    if len(blob) < 160 or blob[:4] != b"CcnK":
        raise ValueError("template is not an FxBk-wrapped preset: %s" % path)
    if struct.unpack(">I", blob[156:160])[0] != len(blob) - 160:
        raise ValueError("template size field mismatch: %s" % path)
    return blob[:156]


def rewrap_file(path, outdir, template_hdr):
    with open(path, encoding="utf-8", errors="replace", newline="") as f:
        text = f.read()
    elem, enc, body, m = xc.find_state(text)
    blob = xc.decode(body, enc)

    if blob[:4] == b"CcnK":
        if struct.unpack(">I", blob[156:160])[0] != len(blob) - 160:
            raise ValueError("FxBk size field mismatch")
        return "skip (already FxBk-wrapped)"
    if blob[:4] != b"MPCP":
        raise ValueError("state is neither FxBk nor MPCP")

    um = re.search(r'\buid="([0-9A-Fa-fx]+)"', text)
    uid = um.group(1) if um else ""
    wrapped = xc.fxbk_header(uid, len(blob), template=template_hdr) + blob
    out = text[:m.start()] + "<state64>%s</state64>" % xc.encode(wrapped, "std") \
        + text[m.end():]

    # verify: output decodes to the identical header + payload, XML otherwise unchanged
    o_elem, o_enc, o_body, _om = xc.find_state(out)
    assert o_elem == "state64" and o_enc == "std", "output element/encoding changed"
    oblob = xc.decode(o_body, o_enc)
    assert oblob == wrapped, "round-trip mismatch"
    assert oblob[156:160] == struct.pack(">I", len(oblob) - 160), "size field bad"
    assert out[:m.start()] == text[:m.start()], "XML before state changed"
    assert out[len(out) - (len(text) - m.end()):] == text[m.end():], "XML after state changed"

    os.makedirs(outdir, exist_ok=True)
    dest = os.path.join(outdir, os.path.basename(path))
    with open(dest, "w", encoding="utf-8", newline="") as f:
        f.write(out)
    return "rewrapped -> %d-byte FxBk (%d-byte MPCP)" % (len(wrapped), len(blob))


def main(argv):
    args = [a for a in argv[1:] if not a.startswith("--")]
    template = DEFAULT_TEMPLATE
    if "--template" in argv:
        template = argv[argv.index("--template") + 1]
        args = [a for a in args if a != template]
    if len(args) != 2:
        sys.stderr.write(__doc__)
        return 2
    src, outdir = args

    tmpl = device_header_template(template)
    print("header template: %s (fxID %s, fxVersion %d)"
          % (os.path.basename(template), tmpl[16:20].decode("latin1"),
             struct.unpack(">I", tmpl[20:24])[0]))

    if os.path.isdir(src):
        paths = sorted(glob.glob(os.path.join(src, "*.xpl")))
    else:
        paths = [src]
    if not paths:
        print("no .xpl files found in %s" % src)
        return 1
    for p in paths:
        try:
            note = rewrap_file(p, outdir, tmpl)
        except Exception as e:                       # noqa: BLE001 - report and continue
            note = "ERROR: %s" % e
        print("  %-46s %s" % (os.path.basename(p), note))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
