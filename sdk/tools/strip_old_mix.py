#!/usr/bin/env python3
"""Remove the OLD MIX switch from the SDK build's skin.

The 1.1 mixer is the only one this build should offer, so the A/B switch that picks
1.0.0's path is taken off the MIXER page (and out of the Q-Link bank).

What is NOT removed is the old path itself: src/engine.c is shared with the original
Noisestorm, whose skin still has this switch, so deleting `mix_old` from the engine or
from vst/params.json would break that build.  With no switch here and `mix_old` defaulting
to 0, this build simply never takes the old path.

Run standalone:  python3 sdk/tools/strip_old_mix.py
Called by port_skin.py.
"""
import json
import os
import sys

OLD_MIX = "Parameter/Named/Old Mix"     # params.json: key mix_old, name "Old Mix"


def strip_old_mix(tui_doc, qdoc, verbose=True):
    local = tui_doc["pageData"]["componentDefinitions"]["localComponentDefinitions"]
    removed = 0
    for e in local:
        comps = e["value"].get("componentsData")
        if not comps:
            continue
        keep = []
        for c in comps:
            maps = c.get("handle remapping", {}).get("map", [])
            if any(m.get("value") == OLD_MIX for m in maps):
                removed += 1               # the switch itself
                continue
            keep.append(c)
        if len(keep) != len(comps):
            e["value"]["componentsData"] = keep

    # and out of every Q-Link bank, so no knob points at a control that is gone
    params = json.load(open(os.path.join(os.path.dirname(os.path.dirname(
        os.path.dirname(os.path.abspath(__file__)))), "vst", "params.json"),
        encoding="utf-8"))["params"]
    ordered = sorted(params, key=lambda p: 0 if p["key"] == "master_vol" else 1)
    # the SDK index skips the display-only string params -- counting them shifts everything
    old_idx, i = [], 0
    for p in ordered:
        if p.get("display") == "string":
            continue
        if p["key"] == "mix_old":
            old_idx.append(i)
        i += 1
    dropped = 0
    if old_idx:
        for m in qdoc["Screen Mode Q-Links"]["map"]:
            for slot, v in list(m["Q-Links"].items()):
                if v in old_idx:
                    m["Q-Links"][slot] = -1
                    dropped += 1
    if verbose:
        print("strip_old_mix: removed %d switch widget(s), %d Q-Link slot(s)"
              % (removed, dropped))
    return removed


if __name__ == "__main__":
    here = os.path.dirname(os.path.abspath(__file__))
    skins = os.path.join(os.path.dirname(here), "plugins", "Noisestorm", "skins")
    t = json.load(open(os.path.join(skins, "TUI.json"), encoding="utf-8"))
    q = json.load(open(os.path.join(skins, "Q-Links.json"), encoding="utf-8"))
    strip_old_mix(t, q)
    for name, doc in (("TUI.json", t), ("Q-Links.json", q)):
        with open(os.path.join(skins, name), "w", encoding="utf-8") as f:
            json.dump(doc, f, ensure_ascii=False, separators=(",", ":"))
