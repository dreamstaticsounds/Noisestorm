#!/usr/bin/env python3
"""Convert MPC .xpl presets between the two install layouts, both ways.

The MPC records where a plugin lived when a preset was saved, and matches presets back
to plugins by that description -- so a preset written against one layout is invisible to
the other.  Two things differ between them:

  ORIGINAL (classic layout, e.g. Open MPC)             SDK (Akai's MPC Plugin SDK)
  <root>/Synths/<Folder>/<name>.so                    <root>/VST2 Plugins/<Folder>/VST/<name>-arm64.so
  <state>   FxBk-wrapped "1/2/3\\tkey=value" chunk     <state64>  FxBk-wrapped "MPCP" chunk, std base64

This rewrites both -- the <PLUGIN file> path/binary and the state itself -- in either
direction, and is deliberately not tied to one plugin:

  * folder and .so names are read from the preset and rebuilt for the target layout, so any
    plugin works; nothing about Noisestorm is hardcoded;
  * BOTH sides keep the FxBk wrapper every preset file needs: the host strips it before
    effSetChunk (the framework's loader wants bare MPCP at byte 0 -- that unwrapping is the
    host's job, not the file's).  Device-verified 2026-11-18: <state64> + std + FxBk loads;
    <state64> + std + bare MPCP silently loads nothing; <state> + juce + FxBk loads;
    juce encoding inside <state64> fails with "unable to load";
  * text -> MPCP keeps the chunk's own keys and writes plain values with norm = -1.  The SDK
    loader falls back to the plain value whenever norm is unusable (mpc_plugin.h,
    internalLoadState), so values are exact without needing the plugin's parameter table;
  * MPCP -> text reads the plain values the chunk already carries, and re-wraps the result
    in the same FxBk header the MPC itself writes (CcnK/FBCh + fxID + fxVersion), so the
    original layout gets a file shaped exactly like its own presets;
  * --extra-keys names keys that belong in the SDK's extra state rather than its parameter
    list (Noisestorm keeps its loaded noisetable file names there);
  * --fill-missing appends every parameter a partial chunk does not carry (momentary
    buttons and DST steppers classic chunks never had; x/y/mix_old in pre-1.1.0 presets)
    at its default, because the SDK loader leaves missing ids at whatever the previously
    loaded patch held (mpc_plugin.h: "leaves missing ones alone");
  * state in a format this tool does not know (a plugin's own JSON / custom text / binary
    chunk) is passed through byte for byte -- only the path is converted, and the report
    says so.  Presets from any plugin are accepted, not just this one.

Usage:
    python3 sdk/tools/xpl_convert.py --to sdk      [--fill-missing] [--arch arm64|arm32] [--out DIR] <preset>...
    python3 sdk/tools/xpl_convert.py --to original                             [--out DIR] <preset>...

Inputs may be .xpl files or folders to walk.  Nothing is modified unless --out points at
the input; the default writes beside each source with a suffix.

Exit 0 = every file converted (or already in the target layout), 1 = some failed.
"""
import argparse
import base64
import json
import os
import re
import struct
import sys

SDK_PARENT = "VST2 Plugins"       # where the SDK build installs
ORIG_PARENT = "Synths"            # where the classic build installs
ARCHES = ("arm64", "arm32")
STATE_ELEMENT = {"sdk": "state64", "original": "state"}
FX_VERSION = 1000                 # fallback when no header and no parseable version exist
# parameter table for --fill-missing (sdk/tools -> sdk -> <repo>/vst/params.json)
PARAMS_JSON = os.path.join(os.path.dirname(os.path.abspath(__file__)),
                           "..", "..", "vst", "params.json")

# JUCE's base64 variant: "." first, then the usual alphabet.
JUCE = ".ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/"
JUCE_REV = {c: i for i, c in enumerate(JUCE)}


# --------------------------------------------------------------------------- base64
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


# ----------------------------------------------------------------------- state format
def find_chunk(blob):
    """(start, length, size_at) of the engine chunk; size_at -1 when the blob is bare.
    Returns None when the payload is in a format this tool does not know: that is not an
    error, it is plugin-specific state (JSON, custom text, binary...) passed through."""
    if blob[:1] in (b"1", b"2", b"3") and (len(blob) < 2 or blob[1:2] == b"\t"):
        nul = blob.find(b"\0")
        if nul > 0:
            return 0, nul + 1, -1
    # inside an FxBk wrapper the MPC stores a big-endian length just before the chunk,
    # for either chunk flavour (classic text or MPCP)
    def wrapped(magic_check, at):
        size_at = at - 4
        if size_at >= 4 and struct.unpack(">I", blob[size_at:size_at + 4])[0] == len(blob) - at:
            return at, len(blob) - at, size_at
        return None

    for m in re.finditer(rb"[123]\t", blob):
        nul = blob.find(b"\0", m.start())
        if nul < 0 or not all(32 <= c < 127 or c == 9 for c in blob[m.start():nul]):
            continue
        r = wrapped(None, m.start())
        if r:
            return r
    hits = [m.start() for m in re.finditer(rb"MPCP", blob)]
    for at in hits:
        r = wrapped(None, at)
        if r:
            return r
    if hits:                                   # plausible but no matching length field
        at = hits[0]
        return at, len(blob) - at, (at - 4 if at >= 4 else -1)
    return None                                # plugin-specific chunk: opaque to us


def parse_text_chunk(raw):
    text = raw.decode("utf-8", "replace").rstrip("\0")
    if not text or text[0] not in "123" or (len(text) > 1 and text[1] != "\t"):
        raise ValueError("not a classic engine chunk (no 1/2/3<TAB> header)")
    kv = {}
    for tok in text.split("\t")[1:]:
        if "=" in tok:
            k, _, v = tok.partition("=")
            kv[k] = v
    return text.split("\t", 1)[0], kv


def build_text_chunk(header, kv, order):
    seen, parts = set(), [header or "3"]
    for k in list(order) + list(kv):
        if k in kv and k not in seen:
            seen.add(k)
            parts.append("%s=%s" % (k, kv[k]))
    return ("\t".join(parts)).encode("utf-8") + b"\0"


def parse_mpcp(raw):
    if raw[:4] != b"MPCP":
        raise ValueError("not an MPCP chunk")
    if len(raw) < 12:
        raise ValueError("truncated MPCP header")
    ver, n = struct.unpack_from("<II", raw, 4)
    pos, entries = 12, []
    for _ in range(n):
        if pos >= len(raw):
            raise ValueError("truncated MPCP entry")
        idlen = raw[pos]
        pos += 1
        if pos + idlen + 8 > len(raw):
            raise ValueError("truncated MPCP entry")
        pid = raw[pos:pos + idlen].decode("utf-8", "replace")
        pos += idlen
        plain, _norm = struct.unpack_from("<ff", raw, pos)
        pos += 8
        entries.append((pid, plain))
    extra = b""
    if pos + 4 <= len(raw):
        elen = struct.unpack_from("<I", raw, pos)[0]
        pos += 4
        extra = raw[pos:pos + elen]
    return ver, entries, extra


def build_mpcp(entries, extra):
    """norm = -1 on purpose: internalLoadState() falls back to set(plain) whenever norm is
    outside 0..1, so the value lands exactly without needing the plugin's parameter table."""
    out = bytearray(b"MPCP")
    out += struct.pack("<I", 2)
    out += struct.pack("<I", len(entries))
    for pid, plain in entries:
        b = pid.encode("utf-8")[:255]
        out += bytes([len(b)]) + b + struct.pack("<ff", float(plain), -1.0)
    out += struct.pack("<I", len(extra))
    out += extra
    return bytes(out)


_DEFAULTS = None                  # params.json is small; read it once per run


def param_defaults():
    """{id: default plain} for every real parameter (params.json minus string displays)."""
    global _DEFAULTS
    if _DEFAULTS is None:
        try:
            with open(PARAMS_JSON, encoding="utf-8") as f:
                params = json.load(f)["params"]
        except (OSError, ValueError, KeyError) as e:
            raise ValueError("cannot read the parameter table %s: %s" % (PARAMS_JSON, e))
        table = {}
        for p in params:
            if p.get("display") == "string":
                continue                    # names live in the extra state, not as params
            d = p.get("default", 0)
            if isinstance(d, str):          # options-string default -> its index
                opts = [str(o).lower() for o in p.get("options", [])]
                d = opts.index(d.lower()) if d.lower() in opts else 0
            table[p["key"]] = float(d)
        _DEFAULTS = table
    return _DEFAULTS


def fill_mpcp(payload, extra_keys=()):
    """Append every parameter id the chunk does not carry, at its default.

    internalLoadState() leaves missing ids at whatever the previously loaded patch held
    ("leaves missing ones alone"), so a partial chunk -- classic presets never saved the
    momentary buttons or DST steppers, and pre-1.1.0 ones had no x/y/mix_old -- silently
    inherits those values.  Filling them makes the load deterministic.  Ids the chunk
    carries that params.json does not know are rejected unless the caller named them as
    extra-state keys (wave/wave2/wave3), because that means the table and the plugin
    disagree.  Returns (payload, number appended)."""
    _ver, entries, extra = parse_mpcp(payload)
    have = {pid for pid, _ in entries}
    defaults = param_defaults()
    stray = [k for k in have if k not in defaults and k not in extra_keys]
    if stray:
        raise ValueError("chunk carries ids params.json does not know "
                         "(name them with --extra-keys?): %s" % ", ".join(sorted(stray)[:6]))
    missing = [k for k in defaults if k not in have]
    if not missing:
        return payload, 0
    return build_mpcp(entries + [(k, defaults[k]) for k in missing], extra), len(missing)


def fxbk_header(uid_hex, chunk_len, template=None, fx_version=FX_VERSION):
    """The 156-byte FxBk prefix the MPC writes (CcnK/FBCh + fxID + fxVersion), then the
    big-endian chunk length.  Reused verbatim from a source preset when it has one;
    otherwise the caller supplies the fxVersion recovered from the preset's version string."""
    hdr = bytearray(156)
    hdr[0:4] = b"CcnK"
    hdr[8:12] = b"FBCh"
    struct.pack_into(">I", hdr, 12, 1)
    if template and len(template) >= 24:
        hdr[4:8] = template[4:8]
        hdr[16:24] = template[16:24]              # fxID + fxVersion as the MPC wrote them
    else:
        try:
            hdr[16:20] = bytes.fromhex(uid_hex) if len(uid_hex) == 8 else struct.pack(">I", int(uid_hex))
        except ValueError:
            hdr[16:20] = b"????"
        struct.pack_into(">I", hdr, 20, fx_version)
    if template and len(template) >= 156:
        hdr[24:156] = template[24:156]
    struct.pack_into(">I", hdr, 24, 1)             # numPrograms: every device-written header has 1
    return bytes(hdr) + struct.pack(">I", chunk_len)


ILLEGAL_FOLDER_CHARS = '"#@,;:<>*^|?\\/'  # what the folder builders strip


def plugin_folder_name(text):
    """The <Manufacturer> - VST - <Name> folder convention build.py and legacy_convert.py
    both create, rebuilt from the plugin's own attributes; None when they are missing."""
    m = re.search(r"<PLUGIN\b[^>]*?/>", text, re.S)
    if not m:
        return None
    mfr = re.search(r'\bmanufacturer="([^"]*)"', m.group(0))
    name = re.search(r'\bname="([^"]*)"', m.group(0))
    if not mfr or not name or not mfr.group(1) or not name.group(1):
        return None
    def strip(v):
        return "".join(c for c in v if c not in ILLEGAL_FOLDER_CHARS)
    return (strip(mfr.group(1)) + " - VST - " + strip(name.group(1))).strip()


def describe_opaque(blob):
    """Best-effort label for an unrecognized payload, for the report line."""
    start = 0
    if len(blob) >= 160 and blob[:4] == b"CcnK" and \
            struct.unpack(">I", blob[156:160])[0] == len(blob) - 160:
        start = 160                          # FxBk: payload after the wrapper
    elif len(blob) >= 48 and blob[:4] == b"FxCk" and \
            struct.unpack(">I", blob[44:48])[0] == len(blob) - 48:
        start = 48                           # FxCk program file
    if start < len(blob) and blob[start:start + 1] in (b"{", b"["):
        return "plugin-specific JSON"
    head = blob[start:start + 64]
    text = len(head) >= 4 and all(c == 0 or c == 9 or 32 <= c < 127 for c in head)
    return "plugin-specific text" if text else "plugin-specific binary"


def fx_version_of(text):
    """The MPC derives the dotted PLUGIN version from the plugin's integer version digit
    for digit (1010 <-> "1.0.1.0", 1003 <-> "1.0.0.3"), so stripping the dots inverts it."""
    m = re.search(r"<PLUGIN\b[^>]*?/>", text, re.S)
    vm = re.search(r'\bversion="([^"]*)"', m.group(0)) if m else None
    digits = vm.group(1).replace(".", "") if vm else ""
    if digits.isdigit() and digits:
        return int(digits)
    return FX_VERSION


def split_extra(extra):
    kv = {}
    for tok in extra.decode("utf-8", "replace").split("\t"):
        if "=" in tok:
            k, _, v = tok.partition("=")
            kv[k] = v
    return kv


# ------------------------------------------------------------------------------ paths
def parse_plugin_path(path):
    parts = [p for p in path.replace("\\", "/").split("/") if p]
    if len(parts) < 2 or not parts[-1].endswith(".so"):
        raise ValueError("not a .so path: %r" % path)
    if len(parts) >= 4 and parts[-2] == "VST":
        # <root>/<parent>/<Folder>/VST/<so>  ->  root, parent, Folder, so
        return parts[:-4], parts[-4], parts[-3], parts[-1], "sdk"
    if len(parts) >= 3:
        # <root>/<parent>/<Folder>/<so>
        return parts[:-3], parts[-3], parts[-2], parts[-1], "original"
    raise ValueError("path too short to classify: %r" % path)


def strip_arch(so):
    for a in ARCHES:
        if so.endswith("-%s.so" % a):
            return so[:-len(a) - 4]
    return so[:-3] if so.endswith(".so") else so


def retarget(text, target, arch, sdk_parent, orig_parent, install_dir=None,
             arch_suffix=True, vst_subdir=True):
    m = re.search(r"<PLUGIN\b[^>]*?/>", text, re.S)
    if not m:
        raise ValueError("no <PLUGIN> element")
    fm = re.search(r'\bfile="([^"]*)"', m.group(0))
    if not fm:
        raise ValueError("<PLUGIN> has no file attribute")
    old = fm.group(1)
    rooted = old.replace("\\", "/").startswith("/")
    root, _parent, folder, so, _layout = parse_plugin_path(old)
    if len([p for p in old.replace("\\", "/").split("/") if p]) == 3:
        # no root and no room for parent/folder (a stale path like /media/<drive>/name.so):
        # rebuild the folder from the plugin's own attributes
        built = plugin_folder_name(text)
        if built:
            folder = built
    base = strip_arch(so)
    if target == "sdk":
        # build.py names binaries <slug>-arm64.so; legacy_convert output keeps the
        # package's original name, which is what a single-architecture import has
        new_so = ("%s-%s.so" % (base, arch)) if arch_suffix else ("%s.so" % base)
    else:
        new_so = "%s.so" % base
    vst_seg = target == "sdk" and vst_subdir

    if install_dir:
        # The install folder says where the plugin lives on the device, and it COMPOSES
        # with derivation instead of replacing it: whatever is missing (parent, plugin
        # folder) is filled in, and everything already present -- a VST2 Plugins level,
        # the plugin folder, an extra VST/ subfolder -- is kept exactly as typed.  So
        # "/media/<drive>", "/media/<drive>/VST2 Plugins" and the full plugin folder all
        # reach the same shape.
        rooted_dir = install_dir.replace("\\", "/").startswith("/")
        hay = install_dir.replace("\\", "/")
        if not hay.endswith("/"):
            hay += "/"
        parts = [p for p in install_dir.replace("\\", "/").split("/") if p]
        parent = sdk_parent if target == "sdk" else orig_parent
        if ("/" + folder + "/") not in hay:          # does not reach the plugin folder yet
            if parent and ("/" + parent + "/") not in hay:
                parts.append(parent)
            parts.append(folder)
        new = ("/" if rooted_dir else "") + "/".join(parts + [new_so])
    else:
        parent = sdk_parent if target == "sdk" else orig_parent
        tail = [parent, folder]
        if vst_seg:
            tail.append("VST")
        tail.append(new_so)
        new = ("/" if rooted else "") + "/".join(list(root) + tail)

    if new == old:
        return text, old, new, False
    # fm was matched against the element, so splice within the element, then put it back
    element = m.group(0)[:fm.start(1)] + new + m.group(0)[fm.end(1):]
    return text[:m.start()] + element + text[m.end():], old, new, True


# ----------------------------------------------------------------------------- convert
def find_state(text):
    m64 = re.search(r"<state64>(.*?)</state64>", text, re.S)
    if m64:
        body = m64.group(1).strip()
        return "state64", ("juce" if "." in body[:16] else "std"), body, m64
    m = re.search(r"<state>(.*?)</state>", text, re.S)
    if m:
        body = m.group(1).strip()
        return "state", ("std" if "." not in body[:16] else "juce"), body, m
    raise ValueError("no <state> or <state64>")


def decode(body, kind):
    return juce_dec(body) if kind == "juce" else base64.b64decode(body)


def encode(data, kind):
    return juce_enc(data) if kind == "juce" else base64.b64encode(data).decode("ascii")


def _num(v):
    try:
        f = float(v)
    except ValueError:
        return 0.0
    return float(int(round(f))) if abs(f - round(f)) < 1e-6 else f


def _txt(plain):
    return "%d" % int(round(plain)) if abs(plain - round(plain)) < 1e-6 else "%g" % plain


def convert_one(path, target, arch, sdk_parent, orig_parent, install_dir, extra_keys,
                arch_suffix=True, vst_subdir=True, uid_override=None, fill_missing=False):
    # newline="" keeps the file's own line endings (device presets are CRLF)
    text = open(path, encoding="utf-8", errors="replace", newline="").read()
    _elem, enc, body, _m = find_state(text)
    blob = decode(body, enc)
    if blob[:4] == b"MPCP":                 # already an SDK chunk: no wrapper to locate
        start, length, size_at, header_blob = 0, len(blob), -1, None
    elif (blob[:4] == b"CcnK" and len(blob) >= 164 and blob[160:164] == b"MPCP"
          and struct.unpack(">I", blob[156:160])[0] == len(blob) - 160):
        # an FxBk-wrapped MPCP file (this tool's own SDK output): unwrap, and keep the
        # device-written header as the template so re-conversion preserves it exactly
        start, length, size_at, header_blob = 160, len(blob) - 160, 156, blob[:156]
    else:
        loc = find_chunk(blob)
        if loc is None:
            # plugin-specific chunk this tool cannot parse (JSON, custom text, binary...):
            # convert the path only and leave the state byte-for-byte alone
            text, old_p, new_p, moved = retarget(text, target, arch, sdk_parent,
                                                  orig_parent, install_dir,
                                                  arch_suffix, vst_subdir)
            return text, "opaque", "state kept as-is (%s)" % describe_opaque(blob), \
                old_p, new_p, moved
        start, length, size_at = loc
        header_blob = blob[:start] if start > 0 else None
    chunk = blob[start:start + length]

    if chunk[:4] == b"MPCP":
        fmt = "MPCP"
        _ver, entries, extra = parse_mpcp(chunk)
        kv = None
    else:
        hdr, kv = parse_text_chunk(chunk)
        fmt = "text(%s)" % hdr
        entries = None

    um = re.search(r'\buid="([0-9A-Fa-fx]+)"', text)
    uid_hex = uid_override or (um.group(1) if um else "")

    if target == "sdk":
        if fmt == "MPCP":
            payload, note = chunk, "state already MPCP"
        else:
            # extra keys leave the parameter list (the SDK loader would ignore them as
            # unknown ids) and go into the chunk's extra section instead
            extra_kv = [(k, kv[k]) for k in kv if k in extra_keys]
            order = [k for k in kv if k not in extra_keys]
            extra = "\t".join("%s=%s" % (k, v) for k, v in extra_kv).encode("utf-8")
            payload = build_mpcp([(k, _num(kv[k])) for k in order], extra)
            note = "text -> MPCP: %d params, %d extra bytes" % (len(order), len(extra))
        if fill_missing:
            payload, nfilled = fill_mpcp(payload, extra_keys)
            if nfilled:
                note += "; +%d missing ids at default" % nfilled
        # the FILE carries the FxBk wrapper -- the host strips it before effSetChunk
        # (device-verified 2026-11-18: bare MPCP in the file is a silent no-op)
        new_chunk = fxbk_header(uid_hex, len(payload), header_blob,
                                fx_version_of(text)) + payload
        new_elem, new_enc = STATE_ELEMENT["sdk"], "std"
    else:
        if fmt != "MPCP":
            payload, note = chunk, "state already classic"
        else:
            merged = split_extra(extra)
            order = [pid for pid, _ in entries]
            merged.update((pid, _txt(p)) for pid, p in entries)
            payload = build_text_chunk("3", merged, order)
            note = ("MPCP -> text: %d params, %d extra merged"
                    % (len(entries), len(split_extra(extra))))
        # the classic layout stores an FxBk-wrapped chunk, exactly as the MPC writes it
        new_chunk = fxbk_header(uid_hex, len(payload),
                                header_blob, fx_version_of(text)) + payload
        new_elem, new_enc = STATE_ELEMENT["original"], "juce"

    if uid_override:
        text, nsub = re.subn(r'\buid="[0-9A-Fa-fx]+"', 'uid="%s"' % uid_override, text, count=1)
        if nsub:
            note += "; uid -> %s" % uid_override
    text, old_p, new_p, moved = retarget(text, target, arch, sdk_parent, orig_parent,
                                         install_dir, arch_suffix, vst_subdir)
    enc_body = encode(new_chunk, new_enc)
    # removal keeps the file's own shape: the indent of the state line and the newline after
    # it, so a converted file is laid out exactly like one the MPC wrote
    text = re.sub(r"[ \t]*<state64>.*?</state64>\s*", "", text, flags=re.S)
    text = re.sub(r"[ \t]*<state>.*?</state>\s*", "", text, flags=re.S)
    nl = "\r\n" if "\r\n" in text else "\n"     # the file's own line ending
    pair = "  <%s>%s</%s>" % (new_elem, enc_body, new_elem)
    if re.search(r"</preset>", text):
        # every preset the MPC writes keeps the state as a direct child of <pluginstate>,
        # right after </preset> -- put it back exactly there
        text = text.replace("</preset>", "</preset>" + nl + pair, 1)
    else:
        text = text.replace("</pluginstate>", pair + nl + "</pluginstate>", 1)
    return text, fmt, note, old_p, new_p, moved


def gather(paths):
    out = []
    for p in paths:
        if os.path.isdir(p):
            for root, _dirs, files in os.walk(p):
                out.extend(os.path.join(root, f) for f in sorted(files)
                           if f.lower().endswith(".xpl"))
        elif os.path.isfile(p):
            out.append(p)
        else:
            raise SystemExit("not found: %s" % p)
    return out


def main(argv=None):
    ap = argparse.ArgumentParser(
        description="convert .xpl presets between the classic (Synths/*.so) and SDK "
                    "(VST2 Plugins/<f>/VST/*-arm64.so) layouts, both ways")
    ap.add_argument("--to", choices=("sdk", "original"), required=True,
                    help="target layout: 'sdk' (VST2 Plugins + MPCP) or 'original' "
                         "(Synths + classic FxBk/text chunk)")
    ap.add_argument("--arch", choices=ARCHES, default="arm64",
                    help="binary name for the SDK layout (default arm64)")
    ap.add_argument("--no-arch-suffix", action="store_true",
                    help="SDK binary name stays <name>.so with no -arm64/-arm32, the way "
                         "legacy_convert.py output keeps the package's original name")
    ap.add_argument("--no-vst-subdir", action="store_true",
                    help="derived paths keep the SDK binary at the plugin folder root instead of "
                         "VST/<name>.so, matching legacy_convert.py output")
    ap.add_argument("--sdk-parent", default=SDK_PARENT,
                    help="folder the SDK build installs under (default %r)" % SDK_PARENT)
    ap.add_argument("--orig-parent", default=ORIG_PARENT,
                    help="folder the classic build installs under (default %r)" % ORIG_PARENT)
    ap.add_argument("--install-dir", help="where the plugin lives ON THE DEVICE (e.g. /media/<drive>): "
                                         "the parent and plugin folders are filled in when missing; a path "
                                         "that already names the plugin folder is used as typed")
    ap.add_argument("--extra-keys", default="wave,wave2,wave3",
                    help="comma-separated keys for the SDK's extra state "
                         "(default wave,wave2,wave3; empty for none)")
    ap.add_argument("--out", help="output folder (default: beside each source, with a suffix)")
    ap.add_argument("--suffix", help="filename suffix when --out is not given "
                                     "(default '-sdk' or '-orig')")
    ap.add_argument("--uid", help="override <PLUGIN uid> in the output (e.g. 4e735462 for "
                                  "NsTb); presets from the NsSd-era builds need this")
    ap.add_argument("--fill-missing", action="store_true",
                    help="SDK output: append every parameter id the chunk does not carry "
                         "(momentary buttons, DST steppers, x/y/mix_old in pre-1.1.0 presets) "
                         "at its default, so loading cannot inherit those values from the "
                         "previously loaded patch (needs <repo>/vst/params.json)")
    ap.add_argument("--dry-run", action="store_true", help="report only, write nothing")
    ap.add_argument("paths", nargs="+", help=".xpl files or folders")
    a = ap.parse_args(argv)

    extra_keys = {k.strip() for k in a.extra_keys.split(",") if k.strip()}
    files = gather(a.paths)
    if not files:
        raise SystemExit("no .xpl files found")
    suffix = a.suffix or ("-sdk" if a.to == "sdk" else "-orig")

    ok = failed = 0
    claimed = set()
    print("%-44s %-12s %s" % ("file", "state", "path"))
    print("-" * 108)
    for path in files:
        try:
            out_text, fmt, note, old_p, new_p, moved = convert_one(
                path, a.to, a.arch, a.sdk_parent, a.orig_parent, a.install_dir, extra_keys,
                not a.no_arch_suffix, not a.no_vst_subdir, a.uid, a.fill_missing)
        except (ValueError, struct.error, KeyError) as e:
            failed += 1
            print("%-44s FAILED: %s" % (os.path.basename(path)[:44], e))
            continue
        name = os.path.basename(path)
        if a.out:
            dest = os.path.join(a.out, name)
        else:
            dest = os.path.splitext(path)[0] + suffix + os.path.splitext(path)[1]
        # two presets with the same file name in different folders would overwrite each
        # other in a flat output folder -- refuse instead of losing one
        key = os.path.abspath(dest)
        if key in claimed:
            failed += 1
            print("%-44s FAILED: %s"
                  % (name[:44], "output name already used by another preset in this run"))
            continue
        claimed.add(key)
        ok += 1
        if not a.dry_run:
            os.makedirs(os.path.dirname(dest) or ".", exist_ok=True)
            with open(dest, "w", encoding="utf-8", newline="") as f:
                f.write(out_text)
        print("%-44s %-12s %s" % (name[:44], fmt, new_p))
        print("%-44s %-12s %s" % ("", "", note + ("" if moved else "  (path unchanged)")))
    print("-" * 108)
    print("%d converted, %d failed%s"
          % (ok, failed, "  (dry run, nothing written)" if a.dry_run else ""))
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
