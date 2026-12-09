#!/usr/bin/env python3
"""Generate src/Programs.h: the shipped presets as SDK built-in programs.

The MPC lists built-in programs in the plugin's PRESET menu (vendor SDK
docs/presets.md "Built-in programs (recommended)") -- the same effect as the
wrapper's vst.json "presets" mechanism used by MPC ESQ-1, via the SDK's own
addProgram().  Programs carry plain parameter values in parameter order, and
the noisetable selector (wt_sel/l2_wt_sel/l3_wt_sel) IS a parameter whose
set_key() calls apply_sel(), so switching a program switches the layer
tables too -- the extra wave/wave2/wave3 state is derived from the selector
on save, so nothing goes out of sync.

Inputs:  src/Params.h (parameter order = index) and Presets/*.xpl (the
         shipped library, already trimmed to -6 dBFS).  The preset file
         names carry an order key plus their category ("02 Cinematic ·
         Cloud Skipper.xpl") so the Sounds page's file browser lists them
         in this menu's order instead of one alphabetical pile;
         split_stem() reads both back and GROUPS owns the ordering.
Output:  src/Programs.h (generated -- committed, like Params.h; this script
         is re-run by build-sdk.sh whenever either input changes).

Usage:   python3 tools/gen_programs.py        (from the repository root or sdk/)
"""
import glob
import os
import re
import struct
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
PROJ = os.path.normpath(os.path.join(HERE, os.pardir, "plugins", "Noisestorm"))
PARAMS_H = os.path.join(PROJ, "src", "Params.h")
PRESETS = os.path.join(PROJ, "Presets")
OUT = os.path.join(PROJ, "src", "Programs.h")
sys.path.insert(0, HERE)
import xpl_convert as X  # noqa: E402

# Menu grouping.  Two styles, selected by --style:
#   dot (default)     "Cinematic · Cloud Skipper" -- the grouped flat list (the slash
#                        experiment failed on device: the MPC showed literal "Group/Name")
#   slash             "Cinematic/Cloud Skipper"   -- kept for a future retry
#   plain             "Cloud Skipper"             -- names only
# Programs are emitted in group order either way.  The preset FILES carry a two-digit
# order key plus the grouping ("02 <Group> · <Name>.xpl"), so the Sounds page's file
# browser -- which sorts on filenames alone -- lists them in THIS table's order too,
# Init first, instead of one alphabetical pile; split_stem() reads both back, and this
# table stays the ordering source (edit it to regroup, then renumber the files).
# Names here are the display names already shortened to the 24-char VST2 program
# budget (the key never reaches a menu; files and PRESET menu show the same string).
GROUPS = [
    ("Cinematic", ["Cloud Skipper", "Night Fog", "Weightless", "Tuned to a Dead Channel",
                   "Rumble Transition", "Reverse Swell", "Downshifter", "Cathedral Drone",
                   "Rhythmic Thunder", "Live Wire", "Rise from the Dead 1"]),
    ("Pads",      ["Aluminum Pad 1", "Aluminum Pad 2",
                   "Aurora Pad", "Glass Clouds", "Ice Cavern", "Noisepad 1", "Plasma Pad",
                   "12 Quarters"]),
    ("Bass",      ["Noisebass 1", "Noisebass 2", "Noisebass 3", "Death Run",
                   "Sandworm 1", "Sandworm 2", "Sandworm 3", "Sandworm 4",
                   "Noise Drop"]),
    ("Pluck",     ["Bellsibub", "Chimes 1", "Chimes 2",
                   "Rusty Nails 1", "Rusty Nails 2",
                   "Rusty Piano 1", "Rusty Piano 2", "Rusty Piano 3"]),
    ("Rhythmic",  ["Battle March", "Skynet 1", "Skynet 2",
                   "Undead Fax 1", "Undead Fax 2", "Smash it Down",
                   "Noise and Hold 1", "Factory Floor", "Slow Chpr 1", "Slow Chpr 2"]),
    ("Riser",     ["Electric Riser - 4 Bars", "Tension Riser", "White Noise Riser - 8 Bars"]),
    ("FX",        ["Electric Slide", "Dustbowl", "Rainstorm"]),
    ("Texture",   ["Dust Motes"]),
    ("Init",      ["Init"]),
]

SEP = " \u00b7 "                       # the filename/menu category separator
ORDER_RE = re.compile(r"^\d{2} ")      # the Sounds page's sort key: "01 Init", "02 Cinematic · ..."


def split_stem(stem):
    """'01 Init' or '02 <Group> · <Name>' -> (group, name) for a preset file stem.

    The two-digit prefix orders the Sounds page's file browser into the PRESET menu's
    sequence (Init first, then the GROUPS table) instead of one alphabetical pile --
    filenames are all that browser sorts on.  It is stripped before the category is
    parsed, so no menu ever shows it.
    """
    m = ORDER_RE.match(stem)
    if m and (stem[m.end():] == "Init" or SEP in stem[m.end():]):
        stem = stem[m.end():]
    if stem == "Init":
        return "Init", "Init"
    if SEP not in stem:
        sys.exit("gen_programs: Presets/%s.xpl has no %r category prefix" % (stem, SEP.strip()))
    group, name = stem.split(SEP, 1)
    return group, name


def param_order():
    """(key, default) in parameter-index order, from the generated Params.h."""
    src = open(PARAMS_H, encoding="utf-8").read()
    out = []
    for m in re.finditer(r'addParam\((\w+)\("([^"]+)",\s*"([^"]*)",\s*([^)]*)\)\)', src):
        kind, key, _name, rest = m.groups()
        args = [a.strip() for a in rest.split(",")]
        # intParam(key, name, min, max, def) / floatParam(key, name, min, max, def, ...)
        try:
            default = float(args[3])
        except (IndexError, ValueError):
            default = 0.0
        out.append((key, default))
    if not out:
        sys.exit("gen_programs: no addParam rows parsed from %s" % PARAMS_H)
    return out


def preset_values(path):
    """key -> plain value for one .xpl (state64/FxBk/MPCP, the shipped shape)."""
    t = open(path, encoding="utf-8").read()
    _el, enc, body, _ = X.find_state(t)
    raw = X.decode(body, enc)
    s, l, _ = X.find_chunk(raw)
    pay = raw[s:s+l]
    if pay[:4] != b"MPCP":
        sys.exit("gen_programs: %s is not an MPCP preset" % path)
    _, n = struct.unpack_from("<II", pay, 4)
    off, kv = 12, {}
    for _ in range(n):
        ln = pay[off]; off += 1
        key = pay[off:off+ln].decode(); off += ln
        plain, _norm = struct.unpack_from("<ff", pay, off); off += 8
        kv[key] = plain
    return kv


def fl(v):
    s = "%.9g" % v
    if "." not in s and "e" not in s:
        s += ".0"
    return s + "f"


def cstr(s):
    return '"' + s.replace("\\", "\\\\").replace('"', '\\"') + '"'


def menu_name(stem, style, group):
    if stem == "Init":
        return "Init"                      # listed first, without a category prefix
    if style == "slash":
        return "%s/%s" % (group, stem)
    if style == "dot":
        return "%s \u00b7 %s" % (group, stem)
    return stem


def main():
    style = "dot"
    args = sys.argv[1:]
    if args:
        if len(args) == 2 and args[0] == "--style" and args[1] in ("slash", "dot", "plain"):
            style = args[1]
        else:
            sys.exit("usage: gen_programs.py [--style slash|dot|plain]")

    order = param_order()
    files = sorted(glob.glob(os.path.join(PRESETS, "*.xpl")))
    if not files:
        sys.exit("gen_programs: no presets in %s" % PRESETS)
    stems = {os.path.basename(p)[:-4]: p for p in files}

    # Every file is "Init" or "<Group> · <Name>"; the prefix is what the Sounds menu
    # shows, and the GROUPS table below owns the ordering.
    parsed = {}                             # name -> (group, path)
    for stem in stems:
        group, name = split_stem(stem)
        if name in parsed:
            sys.exit("gen_programs: duplicate preset name %r" % name)
        parsed[name] = (group, stems[stem])

    # grouping: every GROUPS entry must exist, every preset gets a group (or "Other"),
    # and a file's own prefix must agree with the table
    group_of = {}
    for group, names in GROUPS:
        for n in names:
            if n in group_of:
                sys.exit("gen_programs: %r listed in two groups" % n)
            group_of[n] = group
    for name, (group, _path) in sorted(parsed.items()):
        if name not in group_of:
            print("  warning: ungrouped (going to Other): %s" % name)
        elif group_of[name] != group:
            sys.exit("gen_programs: %s.xpl is prefixed %r but GROUPS puts %r in %r"
                     % (name, group, name, group_of[name]))
    for n in sorted(group_of):
        if n not in parsed:
            sys.exit("gen_programs: GROUPS names %r which is not in Presets/" % n)

    ordered = []
    if "Init" in parsed:
        ordered.append(("Init", "Init"))    # very first entry, no category
    for group, names in GROUPS:
        for n in sorted(names):
            if n != "Init":
                ordered.append((group, n))
    for name in sorted(set(parsed) - set(group_of)):
        ordered.append(("Other", name))

    rows = []
    for group, name in ordered:
        kv = preset_values(parsed[name][1])
        vals, missing = [], 0
        for key, default in order:
            if key in kv:
                vals.append(fl(kv[key]))
            else:
                vals.append(fl(default))
                missing += 1
        if missing:
            print("  note: %s: %d params absent from the preset (defaulted)" % (name, missing))
        rows.append((menu_name(name, style, group), vals))

    with open(OUT, "w", encoding="utf-8") as f:
        f.write("// GENERATED by tools/gen_programs.py from Presets/*.xpl -- do not edit.\n")
        f.write("// Re-run: python3 sdk/tools/gen_programs.py (build-sdk.sh does it).\n")
        f.write("// Built-in programs: the MPC lists these in the plugin's PRESET menu\n")
        f.write("// (vendor SDK docs/presets.md); plain values in parameter order.\n")
        f.write("// Style: %s -- 'Group/Name' is the subfolder experiment; if the menu shows\n"
                "// literal slashes, regenerate with --style dot for a grouped flat list.\n" % style)
        f.write("#pragma once\n#include <vector>\n\nnamespace nsx {\n\n")
        f.write("struct ProgramDef { const char* name; std::vector<float> values; };\n\n")
        f.write("inline const std::vector<ProgramDef>& programDefs()\n{\n")
        f.write("    static const std::vector<ProgramDef> defs = {\n")
        for name, vals in rows:
            f.write("        { %s, { %s } },\n" % (cstr(name), ", ".join(vals)))
        f.write("    };\n    return defs;\n}\n\n} // namespace nsx\n")
    print("gen_programs: %d programs, %d groups, style=%s, %d parameters -> %s"
          % (len(rows), len({g for g, _ in ordered}), style, len(order), OUT))


if __name__ == "__main__":
    main()
