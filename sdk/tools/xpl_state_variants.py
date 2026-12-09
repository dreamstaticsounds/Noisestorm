#!/usr/bin/env python3
"""Repack an MPC .xpl state into single-variable variants (element/encoding/wrapper).

Reads the state from <state> or <state64> (JUCE or std base64, FxBk-wrapped or
bare MPCP -- auto-detected), then writes one output file per combination, leaving
everything else in the XML (PLUGIN block, version, preset, date) untouched:

  control  <state>    juce   as found       repacked copy (known-good baseline)
  F        <state64>  juce   FxBk-wrapped   element only
  G        <state64>  std    FxBk-wrapped   element + encoding
  H        <state64>  juce   bare MPCP      element + wrapper
  I        <state64>  std    bare MPCP      element + wrapper + encoding
                                                  (the shape XPL Convert emits)

Each output is verified to decode back to the same bytes it was built from.

Usage:
  python3 xpl_state_variants.py "Undead Fax Machine.xpl" outdir/
"""
import base64
import os
import re
import struct
import sys

# JUCE's base64 variant: "." first, then the usual alphabet (no "/" -- see
# xpl_convert.py; indices 63..64 map to '+' and '/', but encoding only uses 0..63).
JUCE = ".ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/"
JUCE_REV = {c: i for i, c in enumerate(JUCE)}


def juce_dec(s):
    n, _, body = s.partition(".")
    n = int(n)
    out, acc, bits, bi = bytearray(n), 0, 0, 0
    for ch in body:
        if ch not in JUCE_REV:
            raise ValueError("bad JUCE base64 character %r" % ch)
        acc |= JUCE_REV[ch] << bits
        bits += 6
        while bits >= 8 and bi < n:
            out[bi] = acc & 0xFF
            acc >>= 8
            bits -= 8
            bi += 1
    if bi != n:
        raise ValueError("short JUCE body: got %d of %d bytes" % (bi, n))
    return bytes(out)


def juce_enc(data):
    out, acc, bits = [], 0, 0
    for b in data:
        acc |= b << bits
        bits += 8
        while bits >= 6:
            out.append(JUCE[acc & 0x3F])
            acc >>= 6
            bits -= 6
    if bits:
        out.append(JUCE[acc & 0x3F])
    return "%d.%s" % (len(data), "".join(out))


def find_state(text):
    """(element name, encoding kind, body, match) of the state block."""
    for elem in ("state64", "state"):
        m = re.search(r"<%s>(.*?)</%s>" % (elem, elem), text, re.S)
        if m:
            body = m.group(1).strip()
            kind = "juce" if "." in body[:16] else "std"
            return elem, kind, body, m
    raise ValueError("no <state> or <state64> in the file")


def decode(body, kind):
    if kind == "juce":
        return juce_dec(body)
    raw = base64.b64decode(body, validate=True)
    return raw


def encode(data, kind):
    return juce_enc(data) if kind == "juce" else base64.b64encode(data).decode("ascii")


def split_fxbk(blob):
    """(full FxBk blob, bare chunk). Accepts bare MPCP too."""
    if blob[:4] != b"CcnK":
        if blob[:4] != b"MPCP":
            raise ValueError("neither CcnK nor MPCP at start of state blob")
        return blob, blob
    if len(blob) < 160 or blob[156:160] != struct.pack(">I", len(blob) - 160):
        # size field not the device's usual layout -- fall back to locating MPCP
        i = blob.find(b"MPCP")
        if i < 0:
            raise ValueError("FxBk blob without MPCP payload")
        return blob, blob[i:]
    return blob, blob[160:]


def build(text, elem, kind, chunk):
    body = encode(chunk, kind)
    m = find_state(text)[3]
    block = "<%s>%s</%s>" % (elem, body, elem)
    return text[:m.start()] + block + text[m.end():]


def verify(text, want_blob, want_chunk):
    _, kind, body, _ = find_state(text)
    blob = decode(body, kind)
    full, bare = split_fxbk(blob)
    if bare != want_chunk:
        raise AssertionError("bare chunk mismatch")
    if blob[:4] == b"CcnK" and full != want_blob:
        raise AssertionError("FxBk round-trip mismatch")


def main(argv):
    if len(argv) != 3:
        sys.stderr.write(__doc__)
        return 2
    src, outdir = argv[1], argv[2]
    # newline="" preserves the source's CRLF endings byte-for-byte
    with open(src, encoding="utf-8", errors="replace", newline="") as f:
        text = f.read()

    _, kind, body, _ = find_state(text)
    blob = decode(body, kind)
    full, bare = split_fxbk(blob)
    wrapped = full[:4] == b"CcnK"
    print("source: %s (%s, %s, %s)" % (
        os.path.basename(src), "FxBk-wrapped" if wrapped else "bare", kind,
        "%d-byte blob / %d-byte chunk" % (len(full), len(bare))))

    stem = os.path.splitext(os.path.basename(src))[0]
    variants = [
        ("control", "state",  kind,   full if wrapped else bare),
        ("F-element-only",    "state64", kind,  full if wrapped else bare),
        ("G-enc-std",         "state64", "std", full if wrapped else bare),
        ("H-bare",            "state64", kind,  bare),
        ("I-converted-shape", "state64", "std", bare),
    ]
    os.makedirs(outdir, exist_ok=True)
    for name, elem, enc, chunk in variants:
        out = build(text, elem, enc, chunk)
        verify(out, full, bare)
        path = os.path.join(outdir, "%s [%s].xpl" % (stem, name))
        with open(path, "w", encoding="utf-8", newline="") as f:
            f.write(out)
        print("  wrote %-28s <%s> %-4s %s" % (
            os.path.basename(path), elem, enc,
            "FxBk" if chunk[:4] == b"CcnK" else "bare"))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
