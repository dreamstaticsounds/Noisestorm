#!/usr/bin/env python3
"""The one place parameter DISPLAY names are made unique.

tools/gen_params.py (which declares the parameters to the SDK) and tools/gen_ui_pages.py
(which binds ui.json controls to them by name) must agree exactly, so both call unique_names()
here.  Ids are never touched -- only the text shown on screen.

  most names are already unique
  a name repeated across layers gets  (L1)/(L2)/(L3)
  still repeated (the four LFOs' "Sync"/"Retrig") gets the LFO number from the key
  anything left gets the key itself, which is unique by construction
"""
import collections
import re


def layer_of(key):
    return "L2" if key.startswith("l2_") else "L3" if key.startswith("l3_") else "L1"


def base_of(key):
    for pre in ("l2_", "l3_"):
        if key.startswith(pre):
            return key[len(pre):]
    return key


def unique_names(params):
    """params: list of dicts with "key" and "name". Returns list of names, same order."""
    names = [p["name"] for p in params]

    counts = collections.Counter(names)
    for i, p in enumerate(params):
        if counts[names[i]] > 1:
            names[i] = "%s (%s)" % (names[i], layer_of(p["key"]))

    counts = collections.Counter(names)
    for i, p in enumerate(params):
        if counts[names[i]] > 1:
            m = re.match(r"lfo(\d+)_", base_of(p["key"]))
            if m:
                base, _, suffix = names[i].partition(" (")
                names[i] = "%s %s%s" % (base, m.group(1), (" (" + suffix) if suffix else "")

    counts = collections.Counter(names)
    for i, p in enumerate(params):
        if counts[names[i]] > 1:
            names[i] = "%s [%s]" % (names[i], p["key"])

    dupes = [n for n, c in collections.Counter(names).items() if c > 1]
    if dupes:
        raise SystemExit("param_names: still duplicated: %s" % dupes)
    return names
