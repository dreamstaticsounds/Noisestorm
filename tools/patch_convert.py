#!/usr/bin/env python3
"""Noisestorm patch converter -- a standalone batch tool, NOT part of the plugin.

    python3 tools/patch_convert.py [--out DIR] [--dry-run] [--report FILE] PATH [PATH ...]

Every saved patch Noisestorm and its predecessors ever wrote, back to the FIRST Noisetables
release, is a tab-separated `key=value` chunk behind a one-token header (`1`, `2` or `3`), so
this reads them all, works out which build wrote each one, and rewrites it as a current
(1.1.0) patch.  PATH may be a folder (walked) or a single file.

Accepted inputs
  .xpl          MPC's <pluginstate> XML; the chunk lives in <state> as JUCE's base64-encoded
                FXB (CcnK/FBCh).  The FXB wrapper is kept as it was found, only its chunk and
                chunk-size field change -- but the XML's <PLUGIN> element is RETARGETED at the
                plugin that is installed now (see "Retargeting" below).
  .fxb          the bare FXB blob.
  chunk files   a file whose whole content is the chunk itself (starts with `1<TAB>`,
                `2<TAB>` or `3<TAB>`), whatever its extension.

Retargeting (.xpl only)
  An .xpl names the binary it belongs to in `<PLUGIN file="...">`, and MPC matches the preset
  against the INSTALLED plugin by that path -- it is the same string the plugin list carries
  (the framework's own tools/xpl.py writes it from the plugin list's `file=`). Several 1.0.0
  builds shipped as `noisetables.so` and later ones as `noisestorm.so`, so a preset saved by
  an early build names a binary that is no longer there, and MPC refuses it with "This state
  file is not for Noisestorm" -- however perfect the state inside is. So every .xpl written
  here also gets its `<PLUGIN>` element pointed at today's folder and binary:
  `.../<vendor> - VST - <name>/<so>` from `vst/vst.json`, with the install root (which device
  and which Synths folder it lives on) kept as it was found, plus `version=` set to the
  version the state was just written as. If the presets came from a different device or a
  different install root, give `--install-dir "/nvme/Synths/Dream Static Sounds - VST -
  Noisestorm"` and that whole path is used instead. `fileTime`/`infoUpdateTime` are left
  alone: they are the device's own mtimes of the old .so and MPC does not compare them (the
  framework's shipped Default preset writes both as 0).

Version detection (the reported "made by") is structural -- it reads the patch's own key set:

  Noisetables 1.0.0   `wt_pos` and no `flt_mode`/`lfo1_rate`: the single-layer wavetable
                      oscillator (attack/decay/sustain/release/fold/stretch/volume).
  Noisetables 2.0.0   `mx<layer><src><dest>` four-digit matrix keys: three layers, one filter,
                      four LFOs, a 5x10 matrix, no FX/EQ/master strip.
  Noisestorm 1.0.0    15-slot `mxs15` or `mxd15` -- the development builds before the release
                      (15 slots, drop-down destinations).
  Noisestorm 1.0.0    `dist_mix` / `lfoN_delay`, or neither of the above: the released 1.0.0.
  Noisestorm 1.1.0    `x` / `y` / `mix_old`: already current, nothing to do.

What gets rewritten
  * legacy key names  `pos sel cut res cut2 res2 chan` -> `wt_pos wt_sel flt_cut flt_res
                      flt_cut2 flt_res2 ch` (what 1.0's restore_state() calls legacy_key()).
  * Noisetables flat names -> Noisestorm's:
        attack/decay/sustain/release -> e_att/e_dec/e_sus/e_rel   (per layer, l2_/l3_ kept)
        fold                          -> fold_l AND fold_r
        stretch                       -> str_l AND str_r
        volume                        -> mix_vol1/mix_vol2/mix_vol3 (by layer)
        file=<path>                   -> wave=<basename>
  * Noisetables 2.0's matrix: one `mx<layer><src><dest>` cell per connection becomes a
    `mxsN`/`mxdN`/`mxaN` slot.  A layer can have had 50 cells and only 8 slots exist now, so
    they are kept strongest-first and the rest are reported as dropped.
  * Noisetables 2.0's LFO sync division had 13 options (no bars); 1.0 added four bar settings
    at the front, so `lfoN_div` moves up by 4.  Every Noisestorm build already shares today's
    order, so nothing else needs it.
  * development builds' 15 matrix slots -> the 8 that exist now (9..15 reported as dropped).
  * every value is clamped to today's range, and the result is a COMPLETE 1.1.0 patch: all
    372 savable keys are written, filled from today's defaults wherever the source said
    nothing, so the output looks exactly like a patch this version saved.

Only Python's standard library.  It touches nothing but --out; the inputs are never modified
unless --out points at them."""
import argparse
import json
import os
import re
import struct
import sys
from xml.sax.saxutils import escape

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
PARAMS_JSON = os.path.join(ROOT, "vst", "params.json")
VST_JSON = os.path.join(ROOT, "vst", "vst.json")

# ---------------------------------------------------------------- JUCE's base64 variant
# MemoryBlock::toBase64Encoding: "<length>." + 6-bit groups, least-significant bit first,
# over ".ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/".
B64T = ".ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/"


def b64enc(b):
    out = []
    for i in range((len(b) * 8 + 5) // 6):
        start, res, sofar, nb, byte, off = i * 6, 0, 0, 6, (i * 6) >> 3, (i * 6) & 7
        while nb > 0 and byte < len(b):
            t = min(nb, 8 - off)
            res |= ((b[byte] & ((0xff >> (8 - t)) << off)) >> off) << sofar
            sofar += t
            nb -= t
            byte += 1
            off = 0
        out.append(B64T[res])
    return "%d.%s" % (len(b), "".join(out))


def b64dec(s):
    n, _, body = s.partition(".")
    n = int(n)
    out, acc, bits, bi = bytearray(n), 0, 0, 0
    for ch in body:
        acc |= B64T.index(ch) << bits
        bits += 6
        while bits >= 8 and bi < n:
            out[bi] = acc & 0xFF
            acc >>= 8
            bits -= 8
            bi += 1
    return bytes(out)


# ------------------------------------------------------- what every older build called it
# src/engine.c legacy_key()'s table: names the pre-1.0 builds saved and 1.0 reads back.
LEGACY = {"pos": "wt_pos", "sel": "wt_sel", "cut": "flt_cut", "res": "flt_res",
          "cut2": "flt_cut2", "res2": "flt_res2", "chan": "ch"}

# Noisetables 1.x/2.x called these one thing per layer; Noisestorm split or renamed them.
FLAT = {"attack": "e_att", "decay": "e_dec", "sustain": "e_sus", "release": "e_rel"}
# the single-sided ones became a pair each: the value is written to both.
PAIR = {"fold": ("fold_l", "fold_r"), "stretch": ("str_l", "str_r")}
# layer 1 has no prefix but its mixer fader does, so `volume` cannot use the prefix rule.
VOLUME = {"": "mix_vol1", "l2_": "mix_vol2", "l3_": "mix_vol3"}

# Noisetables 2.0's matrix: DSTS = Position, Fold, Stretch, Attack, Decay, Sustain, Release,
# Volume, Cutoff, Resonance (from Noisestorm V1.md, which read them out of 2.0's build) ->
# today's 68-destination list (tools/gen_params.py DSTS), by index.
NT2_DST = [0, 1, 3, 9, 10, 11, 12, 64, 21, 22]
# SRCS = LFO 1..4 + Amp Env -> today's LFO 1..4 + ENV 1 (also the pad's X/Y at 7/8).
NT2_SRC = [0, 1, 2, 3, 4]
# 2.0's 13 sync divisions, with 1.0's four bar settings added at the FRONT since.
NT2_DIV_SHIFT = 4
NSLOT_NOW = 8


def prefix_of(k):
    if k.startswith("l2_"):
        return "l2_", k[3:]
    if k.startswith("l3_"):
        return "l3_", k[3:]
    return "", k


# ------------------------------------------------------------------------ version detection
def detect(kv):
    """The build a patch came from, from its key set alone (see the module docstring)."""
    keys = set(kv)
    if "mix_old" in keys or ("x" in keys and "y" in keys):
        return CURRENT, "already current"
    if any(re.fullmatch(r"mx[1-3][1-5]\d\d", k) for k in keys):
        return "Noisetables 2.0.0", "convert"
    if "mxs15" in keys or "mxd15" in keys or "mxa15" in keys:
        return "Noisestorm 1.0.0 (15-slot matrix)", "convert"
    # Anything with a matrix, a mixer or an LFO is Noisestorm.  This has to be tested BEFORE
    # the Noisetables 1.0 rule below, which only asks for wt_pos and the ABSENCE of those --
    # a development build's matrix keys are the only thing that tells it apart from 1.0.
    if keys & {"mxs1", "mxd1", "mxa1", "mix_vol1", "mix_pan1", "layer", "flt_mode",
               "flt_mode2", "lfo1_rate", "mono", "master_vol", "dist_drive"}:
        if "dist_mix" in keys or "lfo1_delay" in keys:
            return "Noisestorm 1.0.0", "convert"
        return "Noisestorm 1.0.0 (pre-release)", "convert"
    if "wt_pos" in keys:
        return "Noisetables 1.0.0", "convert"
    return "unknown", "convert"


# ------------------------------------------------------------------------------- conversion
def convert(kv, version, params):
    """(ordered dict of the current key set, [notes]) -- kv is the source chunk, parsed."""
    out, notes = {}, []
    nt2 = version.startswith("Noisetables 2.0")
    nt1 = version.startswith("Noisetables 1.0")
    flat = nt1 or nt2

    def put(k, v):
        v = str(v)
        if k in out:
            return                      # a name the source gave twice: the first (newer) wins
        out[k] = v

    # 1. the matrix, before anything else can claim those keys
    if nt2:
        cells = {}
        for k, v in kv.items():
            m = re.fullmatch(r"mx([1-3])([1-5])(\d\d)", k)
            if not m:
                continue
            amt = int(v)
            if amt:
                cells[(int(m.group(1)), int(m.group(2)), int(m.group(3)))] = amt
        for lay in (1, 2, 3):
            pre = "" if lay == 1 else "l2_" if lay == 2 else "l3_"
            rows = [(s, d, a) for (l, s, d), a in cells.items() if l == lay]
            rows.sort(key=lambda r: (-abs(r[2]), r[0], r[1]))     # strongest first
            keep, drop = rows[:NSLOT_NOW], rows[NSLOT_NOW:]
            for n, (s, d, a) in enumerate(keep, start=1):
                put("%smxs%d" % (pre, n), NT2_SRC[s - 1])
                put("%smxd%d" % (pre, n), NT2_DST[d - 1])
                put("%smxa%d" % (pre, n), a)
            if drop:
                notes.append("%s: %d of Noisetables 2.0's %d matrix cells had nowhere to go "
                             "(only %d slots exist now); kept the %d strongest"
                             % (pre or "layer 1", len(drop), len(rows), NSLOT_NOW, len(keep)))
        notes.append("Noisetables 2.0's 5x10 matrix became %d slots per layer; its 10 "
                     "destinations were mapped to today's list" % NSLOT_NOW)

    # 2. everything else, newest name winning over the legacy one
    legacy_pass = []
    for k, v in kv.items():
        if re.fullmatch(r"mx[1-3][1-5]\d\d", k):
            continue
        pre, base = prefix_of(k)
        if flat:
            if base == "volume":
                put(VOLUME[pre], v); continue
            if base in PAIR:
                for tgt in PAIR[base]:
                    put(pre + tgt, v)
                continue
            if base in FLAT:
                put(pre + FLAT[base], v); continue
            if base in ("wt_name", "wavetables"):
                notes.append("dropped %s: the noisetable is picked by `wave` now" % k)
                continue
            if base == "file":                      # Noisetables 1.0 saved a full path
                if v and "wave" not in kv:
                    name = v.replace("\\", "/").rsplit("/", 1)[-1]
                    put("wave", name)
                    notes.append("file=%s -> wave=%s" % (v, name))
                else:
                    notes.append("dropped %s: the noisetable is already picked by `wave`" % k)
                continue
        if base in LEGACY:
            legacy_pass.append((pre + LEGACY[base], v, k))
            continue
        put(k, v)
    for tgt, v, src in legacy_pass:
        if tgt in out:
            notes.append("kept %s, ignored the older %s" % (tgt, src))
            continue
        put(tgt, v)

    # 3. 1.0's four bar divisions went to the front of the sync division list
    if nt2:
        for k in list(out):
            if re.fullmatch(r"lfo[1-4]_div", k):
                out[k] = min(int(out[k]) + NT2_DIV_SHIFT, 16)
        notes.append("lfoN_div moved up by %d: 1.0 added the four bar settings in front of "
                     "2.0's 13 divisions" % NT2_DIV_SHIFT)

    # 4. development builds had 15 matrix slots
    dropped = [k for k in out if re.fullmatch(r"(l2_|l3_)?mx[sda](\d+)", k)
               and int(re.fullmatch(r"(l2_|l3_)?mx[sda](\d+)", k).group(2)) > NSLOT_NOW]
    for k in dropped:
        del out[k]
    if dropped:
        notes.append("dropped %d matrix key(s) past slot %d (15-slot development builds): %s"
                     % (len(dropped), NSLOT_NOW, ", ".join(sorted(dropped)[:6]) +
                        ("..." if len(dropped) > 6 else "")))

    # 5. keep the noisetable names (engine keys, not parameters)
    for k in ("wave", "wave2", "wave3"):
        if k in kv:
            put(k, kv[k])

    # 6. fill in everything the source never had, from today's defaults, and clamp
    for key, spec in params:
        if key in out:
            v = clamp(key, out[key], spec)
            if str(v) != str(out[key]):
                notes.append("%s: %s -> %s (today's range)" % (key, out[key], v))
            out[key] = v
        else:
            out[key] = default_of(spec)
    for k in [k for k in out if k not in params_by_key and k not in ("wave", "wave2", "wave3")]:
        notes.append("dropped %r: not a parameter of %s" % (k, CURRENT))
        del out[k]
    return out, notes


def clamp(key, v, spec):
    try:
        f = float(v)
    except (TypeError, ValueError):
        return default_of(spec)
    if spec.get("options"):
        n = len(spec["options"])
        return str(min(max(int(round(f)), 0), n - 1))
    lo, hi = spec.get("min", 0), spec.get("max", 100)
    f = min(max(f, lo), hi)
    return str(int(round(f))) if spec.get("display") == "int" else ("%.6g" % f)


def default_of(spec):
    d = spec.get("default", 0)
    if spec.get("options") and isinstance(d, str):
        opts = [str(o).lower() for o in spec["options"]]
        d = opts.index(d.lower()) if d.lower() in opts else 0
    if spec.get("display") == "int" or spec.get("options"):
        return str(int(d))
    return "%.6g" % float(d)


def emit(kv, order):
    parts = ["3"]
    for key in order:
        if key in kv:
            parts.append("%s=%s" % (key, kv[key]))
    for k in ("wave", "wave2", "wave3"):            # engine keys, outside the parameter list
        if k in kv:
            parts.append("%s=%s" % (k, kv[k]))
    return ("\t".join(parts)).encode("utf-8") + b"\0"


# ------------------------------------------------------------------------------- file I/O
PATCH_EXT = (".xpl", ".fxb", ".chunk")


def parse_chunk(raw):
    """(header token, {key: value}) of a bare engine chunk."""
    text = raw.decode("utf-8", "replace").rstrip("\0")
    if not text or text[0] not in "123" or (len(text) > 1 and text[1] != "\t"):
        raise ValueError("not a Noisestorm chunk (no 1/2/3<TAB> header)")
    kv = {}
    for tok in text.split("\t")[1:]:
        if "=" in tok:
            k, _, v = tok.partition("=")
            kv[k] = v
    return text.split("\t", 1)[0], kv


def find_fxb_chunk(blob):
    """(chunk start, chunk length incl. its NUL, size-field offset) inside an FXB blob."""
    for m in re.finditer(rb"[123]\t", blob):
        nul = blob.find(b"\0", m.start())
        if nul < 0 or not all(32 <= c < 127 or c == 9 for c in blob[m.start():nul]):
            continue
        start, length = m.start(), nul + 1 - m.start()
        size_at = start - 4
        if size_at >= 4 and struct.unpack(">I", blob[size_at:size_at + 4])[0] == length:
            return start, length, size_at
    raise ValueError("no engine chunk inside the FXB")


def state_of(text):
    m = re.search(r"<state>(.*?)</state>", text, re.S)
    if not m:
        raise ValueError("no <state> in the .xpl")
    return m


def read_patch(path):
    """('xpl'|'fxb'|'chunk', payload) -- payload is the XML text for an .xpl, bytes otherwise."""
    with open(path, "rb") as f:
        raw = f.read()
    if b"<state>" in raw:
        text = raw.decode("utf-8", "replace")
        state_of(text)                    # raises for an .xpl with no state
        return "xpl", text
    if raw[:4] == b"CcnK":
        return "fxb", raw
    parse_chunk(raw)                      # raises for anything that is not a bare chunk
    return "chunk", raw


def extract_chunk(kind, payload):
    if kind == "chunk":
        return payload
    blob = b64dec(state_of(payload).group(1).strip()) if kind == "xpl" else payload
    start, length, _ = find_fxb_chunk(blob)
    return blob[start:start + length]


def xml_attr(s):
    return escape(s, {'"': "&quot;"})


def retarget(text):
    """Point an .xpl's <PLUGIN> element at the plugin installed NOW -> (text, [what changed]).
    See the module docstring, "Retargeting": MPC matches a preset against the installed binary
    by this path, so an early 1.0.0 preset naming `noisetables.so` is refused with "This state
    file is not for Noisestorm" no matter what its state says."""
    m = re.search(r"<PLUGIN\b[^>]*?/>", text, re.S)
    if not m:
        return text, ["no <PLUGIN> element"]
    el, new, notes = m.group(0), m.group(0), []
    fm = re.search(r'\bfile="([^"]*)"', el)
    if fm:
        old = fm.group(1)
        if INSTALL_DIR:
            want = INSTALL_DIR.rstrip("/") + "/" + PLUGIN_SO
        else:
            parts = old.replace("\\", "/").split("/")
            root = "/".join(parts[:-2]) if len(parts) >= 2 else ""   # keep the device's root
            want = (root + "/" if root else "") + PLUGIN_FOLDER + "/" + PLUGIN_SO
        if want != old:
            new = new.replace(fm.group(0), 'file="%s"' % xml_attr(want), 1)
            notes.append("<PLUGIN file> %s -> %s" % (old, want))
    vm = re.search(r'\bversion="([^"]*)"', el)
    if vm and vm.group(1) != PLUGIN_VERSION:
        new = new.replace(vm.group(0), 'version="%s"' % xml_attr(PLUGIN_VERSION), 1)
        notes.append("<PLUGIN version> %s -> %s" % (vm.group(1), PLUGIN_VERSION))
    if new == el:
        return text, notes
    return text[:m.start()] + new + text[m.end():], notes


def write_patch(path, kind, payload, chunk):
    os.makedirs(os.path.dirname(path) or ".", exist_ok=True)
    if kind == "xpl":
        m = state_of(payload)
        blob = b64dec(m.group(1).strip())
        start, length, size_at = find_fxb_chunk(blob)
        new = blob[:size_at] + struct.pack(">I", len(chunk)) + chunk + blob[start + length:]
        out = payload[:m.start(1)] + b64enc(new) + payload[m.end(1):]
        with open(path, "w", encoding="utf-8") as f:
            f.write(out)
    elif kind == "fxb":
        start, length, size_at = find_fxb_chunk(payload)
        with open(path, "wb") as f:
            f.write(payload[:size_at] + struct.pack(">I", len(chunk)) + chunk
                    + payload[start + length:])
    else:
        with open(path, "wb") as f:
            f.write(chunk.rstrip(b"\0"))     # a bare chunk file carries no trailing NUL


# ----------------------------------------------------------------------------------- main
params = []
params_by_key = {}
CURRENT = ""                # the current plugin's name + version, from vst/vst.json
PLUGIN_SO = ""              # its .so, PLUGIN_FOLDER the folder it installs into
PLUGIN_FOLDER = ""
PLUGIN_VERSION = ""         # "...0": the version an output <state> is written as
INSTALL_DIR = ""            # --install-dir: the plugin folder ON THE DEVICE (else: keep the
                            # preset's own)


def load_params():
    global params, params_by_key, CURRENT, PLUGIN_SO, PLUGIN_FOLDER, PLUGIN_VERSION
    for f in (PARAMS_JSON, VST_JSON):
        if not os.path.isfile(f):
            sys.exit("patch_convert: %s not found (run it from the repository)" % f)
    for p in json.load(open(PARAMS_JSON))["params"]:
        if p.get("momentary") or p.get("step_of") or p.get("display") == "string":
            continue                      # never part of a saved patch (see tools/preset_probe.c)
        params.append((p["key"], p))
        params_by_key[p["key"]] = p
    v = json.load(open(VST_JSON))
    n = int(v.get("version", 1000))
    ver = "%d.%d.%d" % (n // 1000, n % 1000 // 100, n % 100)
    CURRENT = "%s %s" % (v.get("name", "Noisestorm"), ver)
    PLUGIN_SO = v["so"]
    PLUGIN_FOLDER = "%s - VST - %s" % (v.get("vendor", ""), v.get("name", ""))
    PLUGIN_VERSION = ver + ".0"


def gather(paths):
    """[(path, recognized)] -- a folder is walked; only the three patch extensions and
    extension-less files are looked at, so a folder's README is never even opened."""
    files = []
    for p in paths:
        if os.path.isdir(p):
            for dirpath, _, names in os.walk(p):
                for n in sorted(names):
                    if n.lower().endswith(PATCH_EXT) or "." not in n:
                        files.append(os.path.join(dirpath, n))
        elif os.path.isfile(p):
            files.append(p)
        else:
            sys.exit("patch_convert: no such file or folder: %s" % p)
    return files


def main():
    global INSTALL_DIR
    ap = argparse.ArgumentParser(description="batch-convert old Noisestorm/Noisetables patches "
                                             "to the current format")
    ap.add_argument("paths", nargs="+", help=".xpl files, chunk files, or folders to walk")
    ap.add_argument("--out", default="converted",
                    help="output folder, mirroring the inputs' names (default: ./converted)")
    ap.add_argument("--dry-run", action="store_true", help="report only, write nothing")
    ap.add_argument("--install-dir", default="",
                    help="the plugin folder ON THE DEVICE, e.g. '/nvme/Synths/Dream Static "
                         "Sounds - VST - Noisestorm'; replaces whatever the preset recorded "
                         "for <PLUGIN file>. Default: keep the preset's own folder and only "
                         "fix its .so name")
    ap.add_argument("--report", help="also write the report to this file")
    a = ap.parse_args()

    load_params()
    INSTALL_DIR = a.install_dir or ""
    files = gather(a.paths)
    base = next((p for p in a.paths if os.path.isdir(p)), None)
    lines = ["# Noisestorm patch conversion report", "",
             "written as **%s** (%d savable keys in every output patch)" % (CURRENT, len(params)),
             "", "| file | made by | result |", "|---|---|---|"]
    counts, wrote, skipped = {}, 0, 0

    def dest_of(path):
        rel = os.path.relpath(path, base) if base else os.path.basename(path)
        if rel.startswith(".."):
            rel = os.path.basename(path)
        return os.path.join(a.out, rel)

    for path in files:
        try:
            kind, payload = read_patch(path)
            chunk = extract_chunk(kind, payload)
            _header, kv = parse_chunk(chunk)
        except ValueError as e:
            if path.lower().endswith(PATCH_EXT):
                lines.append("| `%s` | - | skipped: %s |" % (path, e))
            else:
                skipped += 1
            continue
        version, action = detect(kv)
        counts[version] = counts.get(version, 0) + 1
        notes, new_chunk = [], chunk
        if action != "already current":
            new_kv, notes = convert(kv, version, params)
            new_chunk = emit(new_kv, [k for k, _ in params])
            if len(new_chunk) > 8192:
                lines.append("| `%s` | %s | NOT written: %d bytes, the plugin's chunk buffer is "
                             "8192 |" % (path, version, len(new_chunk)))
                continue
        if kind == "xpl":                 # MPC has to be able to find the plugin in it
            payload, xnotes = retarget(payload)
            notes += xnotes
        if new_chunk == chunk and not notes:
            lines.append("| `%s` | %s | already current, untouched |" % (path, version))
            continue
        dest = dest_of(path)
        if not a.dry_run:
            if os.path.abspath(dest) == os.path.abspath(path):
                sys.exit("patch_convert: refusing to overwrite %s (point --out somewhere else)"
                         % path)
            write_patch(dest, kind, payload, new_chunk)
            wrote += 1
        detail = " -- " + "; ".join(notes) if notes else ""
        if action == "already current":
            lines.append("| `%s` | %s | state already current; retargeted%s |"
                         % (path, version, detail))
        else:
            lines.append("| `%s` | %s | converted%s |" % (path, version, detail or " (rewritten)"))

    summary = ["", "%d file(s) read: %s%s"
               % (len(files) - skipped,
                  ", ".join("%s x%d" % (k, v) for k, v in sorted(counts.items())) or "none",
                  "; %d not a patch" % skipped if skipped else "")]
    summary.append("dry run: nothing written" if a.dry_run else
                   "wrote %d file(s) under %s" % (wrote, os.path.abspath(a.out)))
    report = "\n".join(lines + summary) + "\n"
    sys.stdout.write(report)
    if a.report:
        with open(a.report, "w", encoding="utf-8") as f:
            f.write(report)


if __name__ == "__main__":
    main()
