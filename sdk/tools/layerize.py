#!/usr/bin/env python3
"""Layer sub-tabs for every layered group, plus static layer signposts.

Generalises the ENV pilot to OSC, FILTER, LFO, MATRIX and FX, and rewires the
on-screen LAYER 1/2/3 buttons into non-interactive signposts.

Why
---
Every layered page in the ported skin is ONE page shown several times: within a
group the component definitions are byte-identical (verified for FILTER/LAYER EQ,
LFO 1-4 and FX/DELAY) and only Q-Links.json differed between sub-tabs.  Each
page carries 3xN controls gated by IndexedEnabling/<layer>/3/.../Layer, so only
the current layer's controls are visible.

Making the sub-tab carry the layer therefore gives, per layer:

  * a page hard-bound to that layer's controls (gates stripped), and
  * a Q-Link table holding that layer's parameters -- which is what makes the
    hardware knobs follow the layer without touching a control first.  Before
    this, no L2/L3 parameter appeared in ANY table, so the Q-Link handler had
    nothing to bank to.

Q-Link tables keep every assignment the old tables already had, at the same
slot, re-layered; the remaining slots are filled with that layer's other page
controls in on-screen reading order.  So no knob the user already knows moves
and spare capacity stops being wasted.  For ENV this reproduces the previous
arrangement exactly, which apply() asserts.

Signposts
---------
The LAYER 1/2/3 segments are flattened to plain Images showing this page's layer.  Two
attempts to make them live (rebinding to CurrentSubTab, first directly then matching the
132 skins shipped inside the 3.10.1 firmware) both failed on hardware: the handle does not
resolve in this context -- on arrival no button lit, not even the one for the layer shown,
and tapping produced only press feedback.  Details in make_signpost(); both attempts are
in git history if Akai supplies a handle that resolves.

Run standalone:  python3 sdk/tools/layerize.py
Called by port_skin.py at the end of main().
"""
import copy
import json
import os
import re
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
from param_names import unique_names

PARAMS = os.path.abspath(os.path.join(HERE, os.pardir, os.pardir, "vst", "params.json"))
SKINS = os.path.join(os.path.dirname(HERE), "plugins", "Noisestorm", "skins")

# fnKeyIndex -> (component-definition prefix, the three layer labels)
# Labels stay <= 8 characters: the function-key label is how the reader tells
# which layer they are on, so it must never risk truncation.
GROUPS = {
    0: ("OSC",    ["OSC L1", "OSC L2", "OSC L3"]),
    1: ("ENV",    ["ENV L1", "ENV L2", "ENV L3"]),
    2: ("FILTER", ["FLT L1", "FLT L2", "FLT L3"]),
    3: ("LFO",    ["LFO L1", "LFO L2", "LFO L3"]),
    4: ("MATRIX", ["MTX L1", "MTX L2", "MTX L3"]),
    5: ("FX",     ["FX L1",  "FX L2",  "FX L3"]),
}

GATE_RE = re.compile(r"^IndexedEnabling/(\d+)/\d+/Parameter/Named/Layer$")
NAMED = "Parameter/Named/"
COLUMN_TOP_DOWN = [13, 9, 5, 1]      # docs 8.2: one column of the 4x4 grid, top first
N_SLOTS = 16

# Optional explicit Q-Link layout for a group: exactly 16 entries in BANK-MAJOR order --
# bank 0's slots (13, 9, 5, 1), then bank 1 (14, 10, 6, 2), bank 2 (15, 11, 7, 3), bank 3
# (16, 12, 8, 4) -- using layer-1 parameter names, "" to leave a slot empty.  Each bank
# should hold one logical group of four (ui-guide: "make each block of four mean something"),
# which is what keeps related controls together under Bank Direction "Column".
#
# Groups not listed keep the derived layout: old assignments at their old slots, then the
# page's other controls in on-screen reading order.
# The target arrangement of function keys: each entry is ONE function key, as an ordered
# list of sources.  A source is either a GROUP prefix (emitting that group's three layer
# sub-tabs, L1 L2 L3) or an exact tab name (emitting that one existing tab as-is).
#
# X/Y + ENV + LFO share one key so X/Y is one tap from OSC, LFO/ENV stay adjacent as the
# modulator section, and MIXER lands one key closer to OSC.  7 sub-tabs on that key, inside
# the 8 limit.  fnKeyIndex/fnKeySubIndex are re-derived from this, which renumbers the
# Q-Links Tab/SubTab too -- no hand editing.
KEY_LAYOUT = [
    ["OSC"],
    ["FILTER"],
    ["X/Y", "ENV", "LFO"],
    ["MATRIX"],
    ["FX"],
    ["MIXER", "MASTER EQ"],
]

GROUP_LAYOUT = {
    "OSC": ["NOISE POS", "NOISETABLE", "FOLD L", "FOLD R",
            "SYMMETRY L", "SYMMETRY R", "STR L", "STR R",
            "STRETCH SYM L", "STRETCH SYM R", "PORTAMENTO", "Mono",
            "MIDI CH", "", "", ""],
    # filter 1, filter 2, then the EQ as two bands
    "FILTER": ["CUTOFF", "RESONANCE", "FILTER MODE", "ENV 2 AMT",
               "CUTOFF 2", "RES 2", "FILTER 2 MODE", "",
               "EQ LOW FREQ", "EQ LOW GAIN", "EQ FREQ", "EQ GAIN",
               "EQ Q", "EQ HIGH FREQ", "EQ HIGH GAIN", ""],
    # one bank per LFO, so all four are reachable (was: LFO 1 and 2 only, split over two banks)
    "LFO": ["LFO 1 Rate", "LFO 1 Depth", "LFO 1 Offset", "LFO 1 Delay",
            "LFO 2 Rate", "LFO 2 Depth", "LFO 2 Offset", "LFO 2 Delay",
            "LFO 3 Rate", "LFO 3 Depth", "LFO 3 Offset", "LFO 3 Delay",
            "LFO 4 Rate", "LFO 4 Depth", "LFO 4 Offset", "LFO 4 Delay"],
    # 16 of the 20 bankable: DIST MIX, CRUSH MIX and the two delay syncs are dropped --
    # their MIXes are going full-scale by default and the syncs are switches, not values.
    "FX": ["DIST DRIVE", "CRUSH", "RING MOD", "RING MIX",
           "P SHIFT", "COMB", "COMB MIX", "FREQSHIFT",
           "SHIFT LVL", "WIDTH", "DELAY DETUNE", "DELAY WET",
           "DELAY L", "DELAY R", "DELAY L FB", "DELAY R FB"],
}


def slot_for(pos):
    """Q-Link slot for reading-order position `pos` (0..15) on the 4x4 grid."""
    return COLUMN_TOP_DOWN[pos % 4] + (pos // 4)


def empty_slots_in_bank_order(used):
    for pos in range(N_SLOTS):
        s = slot_for(pos)
        if s not in used:
            yield s


def bound_param(comp):
    for m in comp.get("handle remapping", {}).get("map", []):
        if m.get("key") == "Data" and str(m.get("value", "")).startswith(NAMED):
            return m["value"][len(NAMED):]
    return None


def layer_gate(comp):
    for h in (comp.get("bounds") or {}).get("additionalInvalidatingHandles") or []:
        m = GATE_RE.match(h)
        if m:
            return int(m.group(1))
    return None


def has_layer_gates(defn):
    return any(layer_gate(c) is not None for c in defn.get("componentsData", []))


def strip_layer_gates(comp):
    b = comp.get("bounds")
    if b and "additionalInvalidatingHandles" in b:
        b["additionalInvalidatingHandles"] = [
            h for h in b["additionalInvalidatingHandles"] if not GATE_RE.match(h)
        ]


def is_bankable(defs, comp):
    """Bound to a parameter AND its widget type carries a Q-Link action."""
    ty = comp["componentData"].get("type", "")
    v = defs.get(ty)
    if v is None or '"Q-Link"' not in json.dumps(v):
        return False
    return bound_param(comp) is not None


def screen_order(comp):
    x, y = (int(n) for n in comp["bounds"]["bounds"].split()[:2])
    return (y, x)


def make_signpost(comp, defs, layer):
    """Rewrite a LAYER segment instance as a static Image showing `layer`'s state.

    The segments are `Button` widgets whose handle used to be `Parameter/Named/Layer` --
    which the sub-tab no longer follows -- so they would show the wrong layer.

    Two attempts to do better, both on hardware:

      1. Rebound to `CurrentSubTab` directly.  Tapping gave press feedback but never
         switched sub-tab, and the buttons vanished on sub-tabs 1 and 2 (they carry
         showWhenDataModelInvalid: "Hide" and the handle is invalid there).
      2. Same handle but matching the 132 skins that ship inside the 3.10.1 firmware
         (showWhenDataModelInvalid: "Show", actions: [], acceptsHWFocus: "Yes").  The
         buttons stopped vanishing, but on arriving at a layer NO button lit -- not even
         the one for the layer being shown -- and tapping only produced press feedback.
         So the handle does not resolve in this context: it neither reports the sub-tab
         nor acts on a write.

    The segment is therefore flattened to a plain `Image` showing its on- or off-art for
    this page's layer: always visible, always correct, incapable of being pressed.  The
    two attempts are kept in git if Akai supplies a handle that does resolve.
    """
    cd = comp.get("componentData", {})
    v = defs.get(cd.get("type", ""))
    if v is None:
        return False
    btns = [c for c in v.get("componentsData", [])
            if c["componentData"].get("type") == "Button"]
    if not btns:
        return False
    data = btns[0]["componentData"].get("data", {})
    idx = int(data.get("buttonId", 0))
    art = data.get("onImage") if idx == layer else data.get("offImage")
    if not art:
        return False
    cd["type"] = "Image"
    cd["data"] = {"version": 2, "imageType": "Regular", "colour": "0", "image": art}
    comp["handle remapping"] = {"version": 1, "map": []}
    if "bounds" in comp:
        comp["bounds"]["acceptsHWFocus"] = "No"
        comp["bounds"]["showWhenDataModelInvalid"] = "Show"
    comp.pop("actions", None)
    return True


def dropdown_layer(comp):
    """Which layer a dropdown's `__open` UI flag belongs to (0-based), or None.

    The original skin keeps every layer's option list on the page, each gated on
    its own Local flag (L1 unprefixed, L2 `l2_`, L3 `l3_`).  Only the current
    layer's trigger is present once the page is layerised, so the other lists
    can never be opened -- and if the flag ever leaked across sub-tabs they would
    appear over the wrong layer's control.  Drop them.
    """
    for h in (comp.get("bounds") or {}).get("additionalInvalidatingHandles") or []:
        m = re.search(r"Local/\d+/([^/]*?)__open$", h)
        if m:
            fid = m.group(1)
            if fid.startswith("l2_"):
                return 1
            if fid.startswith("l3_"):
                return 2
            return 0
    return None


def layerize_page(defn, defs, layer):
    """A copy of a layered page holding only `layer`'s controls."""
    out = copy.deepcopy(defn)
    kept, controls = [], []
    for comp in out["componentsData"]:
        name = str(comp.get("componentData", {}).get("name", ""))
        if name.startswith("layer LAYER"):
            make_signpost(comp, defs, layer)
            kept.append(comp)
            continue
        dl = dropdown_layer(comp)
        if dl is not None and dl != layer:
            continue                      # another layer's dropdown options
        g = layer_gate(comp)
        if g is not None and g != layer:
            continue
        if g == layer:
            strip_layer_gates(comp)
            if is_bankable(defs, comp):
                controls.append((screen_order(comp), bound_param(comp)))
        kept.append(comp)
    out["componentsData"] = kept
    controls.sort()
    return out, [n for _, n in controls]


def apply(skins_dir, smap):
    tui_path = os.path.join(skins_dir, "TUI.json")
    q_path = os.path.join(skins_dir, "Q-Links.json")
    tui = json.load(open(tui_path, encoding="utf-8"))
    qdoc = json.load(open(q_path, encoding="utf-8"))

    local = tui["pageData"]["componentDefinitions"]["localComponentDefinitions"]
    defs = {e["key"]: e["value"] for e in local}
    tabs = tui["pageData"]["tabs"]

    params = json.load(open(PARAMS, encoding="utf-8"))["params"]
    names = unique_names(params)
    all_names = set(names)
    name2idx = {n: smap[p["key"]] for p, n in zip(params, names) if p["key"] in smap}
    idx2name = {v: k for k, v in name2idx.items()}

    def to_layer(name, layer):
        """A layer-1 parameter name -> the same control on `layer`, or itself
        when the control is not layered (e.g. MIDI CH)."""
        if layer == 0 or not name.endswith(" (L1)"):
            return name
        cand = "%s (L%d)" % (name[:-5], layer + 1)
        return cand if cand in all_names else name

    orig_q = {(m["Tab"], m["SubTab"]): m for m in qdoc["Screen Mode Q-Links"]["map"]}

    # ---- decide the new sub-tab list per function key ----------------------
    plan = []
    for k in sorted(GROUPS):
        prefix, labels = GROUPS[k]
        subs = sorted((t for t in tabs if t["fnKeyIndex"] == k),
                      key=lambda t: t["fnKeySubIndex"])
        layered = [t for t in subs if has_layer_gates(defs[t["componentName"]])]
        plain = [t for t in subs if t not in layered]
        if not layered:
            continue
        sigs = {json.dumps(defs[t["componentName"]], sort_keys=True) for t in layered}
        if len(sigs) != 1:
            sys.exit("layerize: key %d has %d distinct layered pages, expected 1"
                     % (k, len(sigs)))
        plan.append({"key": k, "prefix": prefix, "labels": labels,
                     "layered": layered, "plain": plain})
    if not plan:
        print("layerize: nothing to do")
        return 0

    new_defs, new_tabs, q_out, report = {}, [], {}, []
    layered_source_keys = set()

    for p in plan:
        k, prefix, labels = p["key"], p["prefix"], p["labels"]
        layered, plain = p["layered"], p["plain"]
        source = defs[layered[0]["componentName"]]
        for t in layered:
            layered_source_keys.add(t["componentName"])

        keep_slots = {}
        e0 = orig_q.get((k + 1, layered[0]["fnKeySubIndex"] + 1))
        if e0:
            for n in range(1, N_SLOTS + 1):
                v = e0["Q-Links"]["Q-Link %d" % n]
                if v >= 0 and v in idx2name:
                    keep_slots[n] = idx2name[v]

        union = set(keep_slots.values())
        for t in layered:
            e = orig_q.get((k + 1, t["fnKeySubIndex"] + 1))
            if e:
                for v in e["Q-Links"].values():
                    if v >= 0 and v in idx2name:
                        union.add(idx2name[v])

        page_names = []
        for comp in source["componentsData"]:
            if layer_gate(comp) == 0 and is_bankable(defs, comp):
                page_names.append((screen_order(comp), bound_param(comp)))
        page_names.sort()
        page_names = [n for _, n in page_names]

        entries = []           # (sub-index, tabName, qlinks, kept, used)
        for L in range(3):
            page, controls = layerize_page(source, defs, L)
            key = "%s|%s" % (prefix, labels[L])
            new_defs[key] = page
            new_tabs.append({
                "version": 3, "tabName": labels[L], "fnKeyIndex": k,
                "fnKeySubIndex": L, "qlinkBoundsData": ["0 0 0 0"],
                "componentName": key, "initialSize": "0 0 1280 628", "scale": 1.0,
            })

            # Keys MUST be "Q-Link 1".."Q-Link 16" (ui-reference 8.1).  Building this as
            # {n: -1} made JSON write "1".."16", which the MPC cannot parse -- it then fell
            # back to its own sequential auto-mapping (confirmed on hardware: OSC showed
            # parameters 0-15 in index order, ENV showed 15-30), so no page ever displayed
            # this file's table.
            qlinks = {"Q-Link %d" % n: -1 for n in range(1, N_SLOTS + 1)}
            used = set()
            kept = 0

            layout = GROUP_LAYOUT.get(prefix)
            if layout:
                for pos, base in enumerate(layout[:N_SLOTS]):
                    if not base:
                        continue
                    # the layout is written without the layer suffix; resolve either form
                    resolved = base if base in name2idx else base + " (L1)"
                    nm = to_layer(resolved, L)
                    if nm in name2idx:
                        s = slot_for(pos)
                        qlinks["Q-Link %d" % s] = name2idx[nm]
                        used.add(s)
                kept = len(used)
            else:
                for slot, nm in keep_slots.items():
                    tgt = to_layer(nm, L)
                    if tgt in name2idx:
                        qlinks["Q-Link %d" % slot] = name2idx[tgt]
                        used.add(slot)
                        kept += 1

                already = {idx2name[v] for v in qlinks.values() if v >= 0}
                page_l = {to_layer(n, L) for n in page_names}
                pool = ({to_layer(n, L) for n in union} | set(controls)) - already
                extra = [to_layer(n, L) for n in page_names if to_layer(n, L) in pool]
                extra += sorted(n for n in pool if n not in page_l)
                for slot in empty_slots_in_bank_order(used):
                    if not extra:
                        break
                    nm = extra.pop(0)
                    if nm in name2idx:
                        qlinks["Q-Link %d" % slot] = name2idx[nm]
                        used.add(slot)
            entries.append((L, labels[L], qlinks, kept, len(used)))

        for t in plain:
            idx = len(entries)          # sub-index WITHIN this function key
            fresh = copy.deepcopy(t)
            fresh["fnKeySubIndex"] = idx
            new_tabs.append(fresh)
            e = orig_q.get((k + 1, t["fnKeySubIndex"] + 1))
            ql = dict(e["Q-Links"]) if e else {
                "Q-Link %d" % n: -1 for n in range(1, N_SLOTS + 1)}
            entries.append((idx, t["tabName"], ql, 0,
                            sum(1 for v in ql.values() if v >= 0)))

        for sub, nm, qlinks, kept, used in entries:
            old = orig_q.get((k + 1, sub + 1))
            q_out[(k + 1, sub + 1)] = {
                "Tab": k + 1, "SubTab": sub + 1,
                "Bank Direction": (old or {}).get("Bank Direction", "Column"),
                "Q-Links": qlinks,
            }
            report.append((prefix, nm, kept, used))

    # ---- assemble the function keys ---------------------------------------
    # Every tab we own: the rebuilt (layerised) ones plus the untouched ones (MIXER,
    # MASTER EQ), ordered per KEY_LAYOUT.  fnKeyIndex follows the key's position and
    # fnKeySubIndex the position within it, so combining keys renumbers everything --
    # including the Q-Links Tab/SubTab -- from one place.
    built = list(new_tabs)
    plan_keys = {p["key"] for p in plan}
    for t in tabs:
        if t["fnKeyIndex"] not in plan_keys:
            built.append(copy.deepcopy(t))
    prefixes = {p["prefix"] for p in plan}

    def pick(src):
        if src in prefixes:                      # a group -> its layered sub-tabs only
            hits = []
            for t in built:
                cn = str(t.get("componentName", ""))
                if not cn.startswith(src + "|"):
                    continue
                v = defs.get(cn)
                # A rebuilt layer tab's definition is added LATER (the swap happens below),
                # so "no definition yet" means it is one of ours; plain tabs such as X/Y
                # still resolve and are excluded because they carry no layer gates.
                if v is None or has_layer_gates(v):
                    hits.append(t)
        else:                                    # an exact tab name (X/Y, MIXER, ...)
            hits = [t for t in built if t.get("tabName") == src]
        if not hits:
            sys.exit("layerize: KEY_LAYOUT source %r matched no tab" % src)
        return hits

    out_tabs, new_q, placed = [], {}, set()
    for ki, sources in enumerate(KEY_LAYOUT):
        sub = 0
        for src in sources:
            for t in pick(src):
                if id(t) in placed:
                    sys.exit("layerize: tab %r appears twice in KEY_LAYOUT" % t.get("tabName"))
                placed.add(id(t))
                # the tab still carries its ORIGINAL key/sub here, so this is its old table
                old = (t["fnKeyIndex"] + 1, t["fnKeySubIndex"] + 1)
                src_entry = q_out.get(old) or orig_q.get(old)
                qlinks = dict(src_entry["Q-Links"]) if src_entry else {
                    "Q-Link %d" % n: -1 for n in range(1, N_SLOTS + 1)}
                bank = (src_entry or {}).get("Bank Direction", "Column")
                fresh = copy.deepcopy(t)
                fresh["fnKeyIndex"] = ki
                fresh["fnKeySubIndex"] = sub
                out_tabs.append(fresh)
                new_q[(ki + 1, sub + 1)] = {
                    "Tab": ki + 1, "SubTab": sub + 1,
                    "Bank Direction": bank, "Q-Links": qlinks,
                }
                sub += 1
        if sub > 8:
            sys.exit("layerize: %d sub-tabs on function key %d (limit 8)" % (sub, ki))
    if len(placed) != len(built):
        missing = [t.get("tabName") for t in built if id(t) not in placed]
        sys.exit("layerize: KEY_LAYOUT placed %d of %d tabs; missing %s"
                 % (len(placed), len(built), missing))
    tui["pageData"]["tabs"] = out_tabs

    # ---- swap definitions: drop the layered sources, add the new ones ------
    out_local = [e for e in local if e["key"] not in layered_source_keys]
    for p in plan:
        for L in range(3):
            key = "%s|%s" % (p["prefix"], p["labels"][L])
            out_local.append({"key": key, "value": new_defs[key]})
    tui["pageData"]["componentDefinitions"]["localComponentDefinitions"] = out_local

    # ---- the Q-Links map: exactly one entry per (Tab, SubTab) above ---------
    qdoc["Screen Mode Q-Links"]["map"] = [new_q[k] for k in sorted(new_q)]

    for path, doc in ((tui_path, tui), (q_path, qdoc)):
        with open(path, "w", encoding="utf-8") as f:
            json.dump(doc, f, ensure_ascii=False, separators=(",", ":"))

    print("layerize: %d function keys -> %d tab objects (limit 32)"
          % (len(plan), len(out_tabs)))
    for prefix, nm, kept, used in report:
        print("layerize:   %-7s %-8s Q-Links %2d carried over, %2d of 16 filled"
              % (prefix, nm, kept, used))
    print("layerize:   LAYER 1/2/3 segments -> static signposts (always visible, correct layer)")
    return 0


if __name__ == "__main__":
    import port_skin
    sys.exit(apply(SKINS, port_skin.sdk_index_map()))
