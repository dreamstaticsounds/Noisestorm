#!/usr/bin/env python3
"""Port the original Noisestorm skin into the SDK project as a hand-written skin.

The MPC's skin format is the same one both pipelines write (TUI.json + Q-Links.json + PNGs),
so the port is a *rebind*, not a redraw:

  Parameter N                        ->  Parameter/Named/<the SDK plugin's name for it>
  IndexedEnabling/i/n/Parameter N    ->  same substitution inside the condition
  Parameter N  (the N >= 433 range)  ->  Local/2/<key>      -- the original's "__open"
                                         popup flags are UI-only state; the SDK has no such
                                         parameter, and Local handles are exactly that
  Data, bounds, images, tabs, actions->  untouched

Index -> key comes from tools/orig_param_order.json: a snapshot of the original plugin's
generated parameter table (vst/build/params.h), whose first 433 entries are params.json in
order followed by the 57 "__open" flags.  Key -> SDK name comes from param_names.unique_names,
the same function Params.h was generated with, so the names match what the plugin reports.

Output: plugins/Noisestorm/skins/  (the SDK's build copies it verbatim and skips the
ui.json generator).  Every PNG the skin references is copied across.

Run from the fork root:  python3 tools/port_skin.py
"""
import json
import os
import re
import shutil
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
FORK = os.path.dirname(HERE)
sys.path.insert(0, HERE)
from param_names import unique_names

ORIG_ORDER = os.path.join(HERE, "orig_param_order.json")
ORIG_SKIN = os.path.abspath(os.path.join(FORK, os.pardir, "vst", "build", "skin",
                                           "Dream Static Sounds - VST - Noisestorm", "Plugin Skins"))
PARAMS = os.path.abspath(os.path.join(FORK, os.pardir, "vst", "params.json"))
OUT = os.path.join(FORK, "plugins", "Noisestorm", "skins")

HANDLE_RE = re.compile(r"Parameter (\d+)")


def build_maps():
    order = json.load(open(ORIG_ORDER, encoding="utf-8"))          # original index -> key
    params = json.load(open(PARAMS, encoding="utf-8"))["params"]
    names = unique_names(params)                                     # SDK display names
    by_key = {p["key"]: n for p, n in zip(params, names)}
    skipped = {p["key"] for p in params if p.get("display") == "string"}
    return order, by_key, skipped


def sdk_index_map():
    """The SDK plugin's parameter indices: engine/params.json order, master_vol first,
    display-only strings dropped -- exactly what gen_params.py emits."""
    params = json.load(open(PARAMS, encoding="utf-8"))["params"]
    params = sorted(params, key=lambda p: 0 if p["key"] == "master_vol" else 1)
    out, i = {}, 0
    for p in params:
        if p.get("display") == "string":
            continue
        out[p["key"]] = i
        i += 1
    return out


def rebind_qlinks(doc, order, smap):
    """Q-Links.json stores raw parameter indices (not handle strings); -1 = unassigned.
    Returns how many were remapped and how many had to be dropped."""
    moved = dropped = 0

    def walk(o):
        nonlocal moved, dropped
        if isinstance(o, dict):
            for k, v in list(o.items()):
                if k.startswith("Q-Link ") and isinstance(v, int):
                    if v < 0:
                        continue
                    key = order[v] if v < len(order) else None
                    new = smap.get(key, -1) if key else -1
                    if new == v:
                        continue
                    if new < 0:
                        dropped += 1
                    else:
                        moved += 1
                    o[k] = new
                else:
                    walk(v)
        elif isinstance(o, list):
            for v in o:
                walk(v)

    walk(doc)
    return moved, dropped


def make_sub(order, by_key, skipped, stats):
    # The SDK has no text-valued parameter, so the original's three filename readouts
    # (wt_name, display="string") used to be bound to Invalid and showed nothing.  They now
    # have numeric twins whose formatValue() returns the loaded table's file name.
    text_alias = {"wt_name": "wt_file", "l2_wt_name": "l2_wt_file", "l3_wt_name": "l3_wt_file"}

    def sub(m):
        idx = int(m.group(1))
        if idx >= len(order):
            stats["out_of_range"] += 1
            return "Invalid"
        key = order[idx]
        if key in text_alias:
            stats["file"] += 1
            return "Parameter/Named/" + by_key[text_alias[key]]
        if key.endswith("__open"):
            stats["local"] += 1
            return "Local/2/" + key          # shared per page, 0..1, exactly the popup's job
        if key in skipped:
            stats["text"] += 1               # wt_name: a text readout the SDK cannot show
            return "Invalid"
        if key in by_key:
            stats["named"] += 1
            return "Parameter/Named/" + by_key[key]
        stats["unknown"] += 1
        return "Invalid"
    return sub


def rewrite(obj, sub, stats):
    if isinstance(obj, str):
        return HANDLE_RE.sub(sub, obj)
    if isinstance(obj, list):
        return [rewrite(v, sub, stats) for v in obj]
    if isinstance(obj, dict):
        return {k: rewrite(v, sub, stats) for k, v in obj.items()}
    return obj


PAD_RECT = (0, 84, 1280, 542)      # pad/layout.txt: the pad's rectangle on the 1280x628 page


def make_puck(path, size=48):
    """The XYPad's puck: the pad's own violet with a dark ring, so it reads on the grid."""
    from PIL import Image, ImageDraw
    ss = 4
    big = size * ss
    im = Image.new("RGBA", (big, big), (0, 0, 0, 0))
    d = ImageDraw.Draw(im)
    r = big // 2 - 2 * ss
    c = big // 2
    d.ellipse((c - r, c - r, c + r, c + r), fill=(24, 26, 31, 255))
    r2 = r - 3 * ss
    d.ellipse((c - r2, c - r2, c + r2, c + r2), fill=(154, 102, 212, 255))   # PAD_RGB
    im.resize((size, size), getattr(Image, "Resampling", Image).BOX).save(path)


def add_pad(doc):
    """Append the grid image and the SDK's XYPad to the X/Y page's component list.

    The original drew the pad on a DRM overlay plane outside the skin; the SDK has a native
    widget that drives the same x/y parameters, so the pad becomes part of MPC's own picture
    (which also means screenshots contain it without any framebuffer writing)."""
    from PIL import Image
    tabs = doc["pageData"]["tabs"]
    xy = next((t for t in tabs if t.get("tabName") == "X/Y"), None)
    if xy is None:
        sys.exit("port_skin: no X/Y tab in the original skin")
    defs = {e["key"]: e["value"] for e in doc["pageData"]["componentDefinitions"]["localComponentDefinitions"]}
    comp = defs.get(xy.get("componentName"))
    if comp is None:
        sys.exit("port_skin: X/Y component %r not found" % xy.get("componentName"))
    comps = comp["componentsData"]

    # the pad's grid, at the pad's own rectangle (pad/grid.png is exactly this size)
    # ../Noisestorm/pad/grid.png -- the original project's pad picture, at its final size
    grid_src = os.path.abspath(os.path.join(FORK, os.pardir, "pad", "grid.png"))
    if not os.path.isfile(grid_src):
        sys.exit("port_skin: pad grid not found: %s" % grid_src)
    shutil.copy2(grid_src, os.path.join(OUT, "xy_pad_grid.png"))
    make_puck(os.path.join(OUT, "xy_pad_puck.png"))

    x, y, w, h = PAD_RECT
    rect = "%d %d %d %d" % (x, y, w, h)
    comps.append({
        "version": 2,
        "componentData": {"version": 1, "name": "Pad Grid", "type": "Image",
                          "data": {"version": 2, "imageType": "Regular", "colour": "0",
                                   "image": "xy_pad_grid.png"}},
        "handle remapping": {"version": 1, "map": []},
        "bounds": {"version": 2, "acceptsHWFocus": "No", "showWhenDataModelInvalid": "Show",
                   "whenVisible": "Always", "boundsType": "Absolute", "bounds": rect,
                   "additionalInvalidatingHandles": []},
    })
    comps.append({
        "version": 2,
        "componentData": {"version": 1, "name": "X Y Pad", "type": "XYPad",
                          "data": {"version": 1,
                                   "xPositionHandle": "Parameter/Named/X",
                                   "yPositionHandle": "Parameter/Named/Y",
                                   "image": "xy_pad_puck.png"}},
        "handle remapping": {"version": 1, "map": []},
        "bounds": {"version": 2, "acceptsHWFocus": "Yes", "showWhenDataModelInvalid": "Show",
                   "whenVisible": "Always", "boundsType": "Absolute", "bounds": rect,
                   "additionalInvalidatingHandles": []},
    })
    return 2


def main():
    order, by_key, skipped = build_maps()
    if not os.path.isdir(ORIG_SKIN):
        sys.exit("port_skin: original skin not found: %s" % ORIG_SKIN)

    os.makedirs(OUT, exist_ok=True)
    stats = {"named": 0, "local": 0, "text": 0, "file": 0, "unknown": 0, "out_of_range": 0}

    for name in ("TUI.json", "Q-Links.json"):
        src = os.path.join(ORIG_SKIN, name)
        if not os.path.isfile(src):
            sys.exit("port_skin: missing %s" % src)
        doc = json.load(open(src, encoding="utf-8"))
        out = rewrite(doc, make_sub(order, by_key, skipped, stats), stats)
        if name == "TUI.json":
            n = add_pad(out)
            print("port_skin: X/Y page: added the grid image and the native XYPad (%d components)" % n)
        if name == "Q-Links.json":
            moved, dropped = rebind_qlinks(out, order, sdk_index_map())
            print("port_skin: Q-Links.json: %d assignments remapped, %d dropped (no SDK parameter)"
                  % (moved, dropped))
        with open(os.path.join(OUT, name), "w", encoding="utf-8") as f:
            json.dump(out, f, ensure_ascii=False, separators=(",", ":"))
        print("port_skin: %s -> skins/%s" % (name, name))

    npng = 0
    for fn in sorted(os.listdir(ORIG_SKIN)):
        if fn.lower().endswith(".png"):
            shutil.copy2(os.path.join(ORIG_SKIN, fn), os.path.join(OUT, fn))
            npng += 1
        elif os.path.isdir(os.path.join(ORIG_SKIN, fn)):
            dst = os.path.join(OUT, fn)
            os.makedirs(dst, exist_ok=True)
            for sub_fn in sorted(os.listdir(os.path.join(ORIG_SKIN, fn))):
                if sub_fn.lower().endswith(".png"):
                    shutil.copy2(os.path.join(ORIG_SKIN, fn, sub_fn), os.path.join(dst, sub_fn))
                    npng += 1
    print("port_skin: %d images copied" % npng)

    # the arrows are copied fresh from the original every run, so their recolour has to follow
    import recolor_arrows
    recolor_arrows.recolor(OUT)
    print("port_skin: handles -- %d -> named, %d -> local (popup), %d text-readout -> file param, "
          "%d text-readout -> Invalid, %d unknown -> Invalid, %d out of range" %
          (stats["named"], stats["local"], stats["file"], stats["text"],
           stats["unknown"], stats["out_of_range"]))
    if stats["unknown"] or stats["out_of_range"]:
        print("port_skin: WARNING: some handles could not be mapped -- check them", file=sys.stderr)

    # Layer sub-tabs for every grouped page, and the Layer buttons as signposts
    import layerize
    layerize.apply(OUT, sdk_index_map())
    # and picking an item closes its dropdown (the wrapper's popup_of, which the SDK lacks)
    import close_popups
    tui_path = os.path.join(OUT, "TUI.json")
    doc = json.load(open(tui_path, encoding="utf-8"))
    close_popups.close_popups(doc)
    # the 1.1 mixer only: drop the OLD MIX A/B switch from the page and the knob bank
    import strip_old_mix
    qdoc = json.load(open(os.path.join(OUT, "Q-Links.json"), encoding="utf-8"))
    strip_old_mix.strip_old_mix(doc, qdoc)
    for name, d in (("TUI.json", doc), ("Q-Links.json", qdoc)):
        with open(os.path.join(OUT, name), "w", encoding="utf-8") as f:
            json.dump(d, f, ensure_ascii=False, separators=(",", ":"))
    return 0


if __name__ == "__main__":
    sys.exit(main())
