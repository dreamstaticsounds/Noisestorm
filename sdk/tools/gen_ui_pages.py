#!/usr/bin/env python3
"""Generate plugins/Noisestorm/ui.json from engine/params.json.

The SDK's ui.json is what tools/gen_ui.py turns into the MPC's skin files: pages of up to
16 controls (the 4 x 4 Q-Link grid), referenced by PARAMETER NAME -- so the names are the
unique ones tools/gen_params.py produced, and every parameter here exists in Params.h.

Layout rules (docs/ui-guide.md): reading order, blocks of four (the Q-Link focus rectangle
encloses one block), page names <= 8 characters, <= 32 pages.  Noisestorm is three copies of
one instrument, so pages are "<layer> <section>" and MAIN is shared.

params.json is not ordered by section (the matrix steppers and the delay sit at the end), so
groups are collected with a stable sort.  `mxd<N>_prev`/`_next` are the original skin's
stepper tap-zones: the SDK has no such widget, so they stay parameters (state-compatible)
but stay off the screen.

Run from the fork root:  python3 tools/gen_ui_pages.py
"""
import json
import os
import sys
import os
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from param_names import unique_names

HERE = os.path.dirname(os.path.abspath(__file__))
FORK = os.path.dirname(HERE)
PARAMS = os.path.abspath(os.path.join(FORK, os.pardir, "vst", "params.json"))
OUT = os.path.join(FORK, "plugins", "Noisestorm", "ui.json")

SECTIONS = ["NOISE", "ENV", "FLT", "LFO", "MTX", "FX", "EQ"]
LAYER_OF = {"": "L1 ", "l2_": "L2 ", "l3_": "L3 "}


def split_layer(key):
    for pre in ("l2_", "l3_"):
        if key.startswith(pre):
            return pre, key[len(pre):]
    return "", key


def section_of(key):
    """(section, layer prefix) -- None section means MAIN (shared by every layer)."""
    pre, base = split_layer(key)
    if base in ("master_vol", "master_pan", "mix_old", "x", "y", "xy_reset", "layer") \
            or base.startswith("mix_"):
        return None, pre
    if base.endswith("_prev") or base.endswith("_next"):
        return None, pre            # stepper tap-zones: kept as parameters, never on screen
    if base.startswith(("wt_", "fold_", "sym_", "str_", "ssym_")) or base in ("port", "mono"):
        return "NOISE", pre
    if base in ("init", "copy", "paste"):
        return "NOISE", pre         # layer commands live with the layer's main page
    if base.startswith(("e_att", "e_dec", "e_sus", "e_rel", "e2_", "e3_")):
        return "ENV", pre
    if base.startswith(("flt_", "env2_")) or base == "ch":
        return "FLT", pre
    if base.startswith("lfo"):
        return "LFO", pre
    if base.startswith("mx"):
        return "MTX", pre
    if base.startswith("meq_"):
        return None, pre             # the MASTER EQ is shared, not per layer
    if base.startswith("eq_"):
        return "EQ", pre
    if base.startswith(("dist_", "crush", "ring", "psh_", "comb", "fshift", "shift",
                        "fm", "dly_", "d_", "width", "level", "pan")):
        return "FX", pre
    return "MISC", pre


def widget_for(q):
    key = q["key"]
    if "options" in q:
        return "switch" if len(q["options"]) <= 4 else "slider"
    _, base = split_layer(key)
    if base.startswith(("e_att", "e_dec", "e_sus", "e_rel")):
        return "fader"
    if base.startswith(("mix_vol", "mix_pan", "master_vol", "master_pan")) or base in ("level", "pan"):
        return "fader"
    return "knob"


def control(q):
    c = {"param": q["name"], "widget": widget_for(q)}
    if c["widget"] == "slider":
        c["overlay"] = "menu"
    if "min" in q and q["min"] < 0 < q["max"] and float(q.get("default", 0)) == 0:
        c["polarity"] = "bipolar"
    return c


def page_title(sec, pre, sub, total):
    if sec is None:
        return "MAIN" if sub <= 1 else "MAIN%d" % sub
    tail = sec if (total <= 1 or sub <= 1) else "%s%d" % (sec, sub)
    return (LAYER_OF[pre] + tail)[:8]


def main():
    params = [q for q in json.load(open(PARAMS, encoding="utf-8"))["params"]
              if q.get("display") != "string"]
    # the same unique display names Params.h declares (tools/param_names.py)
    for q, n in zip(params, unique_names(params)):
        q["name"] = n

    # stable grouping by (layer, section): params.json's file order is not section order
    def order_key(q):
        sec, pre = section_of(q["key"])
        if sec is None and not q["key"].endswith(("_prev", "_next")):
            layer = {"": 0, "l2_": 1, "l3_": 2}[pre]
            return (0, layer, -1)                     # MAIN first, per layer
        if sec is None:
            return (9, 0, 0)                          # tap-zones: never on a page
        layer = {"": 0, "l2_": 1, "l3_": 2}[pre]
        return (1, layer, SECTIONS.index(sec) if sec in SECTIONS else 99)

    visible = [q for q in params if not (q["key"].endswith("_prev") or q["key"].endswith("_next"))]
    visible.sort(key=order_key)                        # stable: section order, params order inside

    # Pack into pages of 16.  A section starts on a block-of-four boundary (padded with "empty"),
    # may continue across a page boundary (16 = four whole blocks), and is padded again when it
    # ends -- so no Q-Link block ever mixes two sections.
    raw_pages = []
    marks = []                                         # (page, section, layer prefix, sub, total)

    def new_page():
        raw_pages.append([])

    cur_sec, cur_pre = None, None
    first_of_section = None
    for q in visible:
        sec, pre = section_of(q["key"])
        if (sec, pre) != (cur_sec, cur_pre):
            if raw_pages and len(raw_pages[-1]) % 4:
                raw_pages[-1].extend(["empty"] * (4 - len(raw_pages[-1]) % 4))
            if not raw_pages:
                new_page()
            cur_sec, cur_pre = sec, pre
            first_of_section = len(raw_pages) - 1
        if len(raw_pages[-1]) >= 16:
            new_page()
        raw_pages[-1].append(q)
    if raw_pages and len(raw_pages[-1]) % 4:
        raw_pages[-1].extend(["empty"] * (4 - len(raw_pages[-1]) % 4))

    # which section ended up on which page (for naming)
    seen_sections = []
    for q in visible:
        sp = section_of(q["key"])
        if not seen_sections or seen_sections[-1] != sp:
            seen_sections.append(sp)
    # re-walk to attribute pages: track section transitions against page fills
    raw_pages, marks = [], []
    cur_sec, cur_pre = None, None
    section_pages = {}                                  # (sec, pre) -> [page indices]
    for q in visible:
        sec, pre = section_of(q["key"])
        if (sec, pre) != (cur_sec, cur_pre):
            if raw_pages and len(raw_pages[-1]) % 4:
                raw_pages[-1].extend(["empty"] * (4 - len(raw_pages[-1]) % 4))
            # A layer always starts on a fresh page, so L2/L3 controls are never found only on
            # a page named after the previous layer's section; and a section starts fresh once
            # the page is half full, so page names stay honest (the MPC has 32 pages and the
            # packed layout needs the slack, so small remainders still get shared).
            if raw_pages and ((pre != cur_pre) or len(raw_pages[-1]) >= 8):
                if len(raw_pages[-1]) > 0:
                    raw_pages.append([])
            if not raw_pages:
                raw_pages.append([])
            cur_sec, cur_pre = sec, pre
            section_pages.setdefault((sec, pre), [])
            if not section_pages[(sec, pre)] or section_pages[(sec, pre)][-1] != len(raw_pages) - 1:
                section_pages[(sec, pre)].append(len(raw_pages) - 1)
        if len(raw_pages[-1]) >= 16:
            raw_pages.append([])
            section_pages[(sec, pre)].append(len(raw_pages) - 1)
        raw_pages[-1].append(q)
    if raw_pages and len(raw_pages[-1]) % 4:
        raw_pages[-1].extend(["empty"] * (4 - len(raw_pages[-1]) % 4))

    if len(raw_pages) > 32:
        raise SystemExit("gen_ui_pages: %d pages exceeds the MPC's 32" % len(raw_pages))

    # A page is named by the section that STARTS on it (sections may share a page; a section
    # that fills a page continues onto the next, and those pages carry the same name + index).
    starts = []
    for chunk in raw_pages:
        first = next((c for c in chunk if isinstance(c, dict)), None)
        starts.append(section_of(first["key"]) if first else (None, ""))
    order_in_page = {}
    counts = {}
    for sp in starts:
        counts[sp] = counts.get(sp, 0) + 1
        order_in_page.setdefault(sp, []).append(sp)

    out_pages = []
    seen_sp = {}
    for i, chunk in enumerate(raw_pages):
        sp = starts[i]
        sub = seen_sp.get(sp, 0) + 1
        seen_sp[sp] = sub
        total = counts[sp]
        controls = [c if isinstance(c, str) else control(c) for c in chunk]
        out_pages.append({"name": page_title(sp[0], sp[1], sub, total), "controls": controls})

    seen = set()
    for pg in out_pages:
        if pg["name"] in seen:
            raise SystemExit("gen_ui_pages: duplicate page name %r" % pg["name"])
        seen.add(pg["name"])

    doc = {
        "kit": "violet",
        "pages": out_pages,
        "style": {"background": "ff0d0f12", "accent": "ff9a66d4", "text": "fff2f4f6", "muted": "ffa8b0ba"},
    }
    os.makedirs(os.path.dirname(OUT), exist_ok=True)
    json.dump(doc, open(OUT, "w", encoding="utf-8"), indent=2)

    ncontrols = sum(len(q["controls"]) for q in out_pages)
    unmapped = [q["key"] for q in params if q["key"].endswith(("_prev", "_next"))]
    print("gen_ui_pages: %d pages, %d controls -> %s" % (len(out_pages), ncontrols,
                                                         os.path.relpath(OUT, FORK)))
    print("            pages: " + ", ".join(q["name"] for q in out_pages))
    print("            off-screen (stepper tap-zones): %d" % len(unmapped))
    return 0


if __name__ == "__main__":
    sys.exit(main())
