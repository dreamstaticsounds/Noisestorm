#!/usr/bin/env python3
"""Close a dropdown as soon as an item in it is picked.

In the original build this is the wrapper's `popup_of` (tools/gen_vst.py): "a layout popup's
hidden open flag ... the wrapper keeps its value itself, never sends it to the DSP, and
clears it when that param is picked."  The SDK has no equivalent -- the flags are UI-only
`Local/2/<key>__open` handles that nothing writes on selection -- so a dropdown stayed open
until you tapped it again or nudged the data wheel.

The mechanism is already in the skin: `shPopField` OPENS its list with a `Toggle Switch` on
the same handle (that is how the flag gets set), so `Toggle Switch` is known to work on a
`Local` handle.  This gives every option item the mirror-image action, so picking one clears
the flag the field set.

The flag is derived from the definition's own name -- `shPopOpt_<n>_<flag>_<idx>` always has
a matching `shPopPanel_<n>_<flag>` (verified: 585 of 585) -- and is passed as a literal
`handleName` rather than through a remap, so it can only ever touch the flag and never the
parameter the item itself is bound to.

Run standalone:  python3 sdk/tools/close_popups.py
Called by port_skin.py.
"""
import json
import os
import re
import sys

OPT_RE = re.compile(r"^shPopOpt_(\d+)_(.+)_(\d+)$")


def close_popups(doc, verbose=True):
    local = doc["pageData"]["componentDefinitions"]["localComponentDefinitions"]
    panels = {e["key"] for e in local
              if str(e["key"]).startswith("shPopPanel_")}
    done = skipped = 0
    for e in local:
        m = OPT_RE.match(str(e["key"]))
        if not m:
            continue
        flag = "Local/2/%s__open" % m.group(2)
        if "shPopPanel_%s_%s" % (m.group(1), m.group(2)) not in panels:
            skipped += 1                      # no panel behind it: leave it alone
            continue
        acts = e["value"].setdefault("actions", [])
        if any(a.get("handler") == "Toggle Switch" and a.get("handleName") == flag
               for a in acts):
            continue                          # already closed on select
        for trig in ("Mouse Down", "Enter Pressed"):
            acts.append({
                "version": 2, "onAction": trig, "handler": "Toggle Switch",
                "handleName": flag, "additionalData": "",
                "handle remapping": {"version": 1, "map": []},
            })
        done += 1
    if verbose:
        print("close_popups: %d option lists now close on select (%d skipped)"
              % (done, skipped))
    return done


if __name__ == "__main__":
    here = os.path.dirname(os.path.abspath(__file__))
    path = os.path.join(os.path.dirname(here), "plugins", "Noisestorm", "skins", "TUI.json")
    if len(sys.argv) > 1:
        path = sys.argv[1]
    doc = json.load(open(path, encoding="utf-8"))
    close_popups(doc)
    with open(path, "w", encoding="utf-8") as f:
        json.dump(doc, f, ensure_ascii=False, separators=(",", ":"))
