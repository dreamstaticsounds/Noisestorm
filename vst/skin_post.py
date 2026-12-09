#!/usr/bin/env python3
"""Noisestorm's post-build skin patch (vst.json "skin_post", run by gen_vst.py on the built
skin folder, after skin_check).  Two things the layout language cannot express itself:

  1. THE X/Y PAD'S MARKER PIXELS.  The pad (src/xyz_pad.c, from the Pseudo X/Y pad) finds its
     page by reading MPC's picture and looking for two 2x2 opaque blocks at the page's top-left
     and bottom-right corners, so it only shows while that page is on screen.  The markers have
     to be in ONE page's artwork: sh_bg_<tab> is shared by every sub-page of a tab, so painting
     them there would leave the pad showing over MIXER and MASTER EQ too.  Instead the X/Y
     sub-page carries a full-page art widget (tools/gen_layout.py, xy_page.png), shadow_skin
     turns that into a full-page "Mode" image unique to banks="X/Y", and the markers go into
     THAT image -- which is what this script finds and paints.

  2. THE MATRIX DESTINATION STEPPER opens MPC's native knob overlay on a double-tap only.
     A data-wheel PUSH is the same "Enter Pressed" trigger the knobs already bind it to, so the
     stepper text components get that action too (they are one shared definition per size).

Usage: skin_post.py <skin dir>   (the "Plugin Skins" folder's parent or the folder itself).
Exits non-zero when something it expects is missing, which fails the build."""
import json
import os
import sys

from PIL import Image

# the marker colours the pad looks for (src/xyz_pad.c MARK_TL / MARK_BR): four candidates each,
# so no other page's artwork can be mistaken for them.
MARK_TL = [(23, 7, 91), (91, 7, 23), (7, 91, 23), (23, 91, 7)]
MARK_BR = [(91, 23, 7), (7, 23, 91), (61, 7, 61), (7, 61, 61)]

PAGE = (1280, 628)          # the plugin area, exactly what the pad's PAGE_W/PAGE_H are
SUBPAGE = "|X/Y"            # the component name suffix of the pad's sub-page


def find_skins(d):
    p = os.path.join(d, "Plugin Skins")
    return p if os.path.isdir(p) else d


def mark_page(sk, tui):
    """Paint the two marker blocks into the X/Y sub-page's full-page Mode image."""
    defs = tui["pageData"]["componentDefinitions"]["localComponentDefinitions"]
    pages = [d for d in defs if d["key"].endswith(SUBPAGE)]
    if len(pages) != 1:
        sys.exit("skin_post: expected one %r page, found %d" % (SUBPAGE, len(pages)))
    marked = 0
    for c in pages[0]["value"].get("componentsData", []):
        cd = c["componentData"]
        if cd.get("name") != "Mode" or cd.get("type") != "Image":
            continue
        if c["bounds"].get("bounds") != "0 0 %d %d" % PAGE:
            continue                       # only the full-page one: the markers live at its corners
        png = os.path.join(sk, cd["data"]["image"])
        if not os.path.isfile(png):
            sys.exit("skin_post: %s: no such image" % png)
        im = Image.open(png).convert("RGB")
        if im.size != PAGE:
            sys.exit("skin_post: %s is %dx%d, want %dx%d" % ((png,) + im.size + PAGE))
        for x0, y0, cols in ((0, 0, MARK_TL), (PAGE[0] - 2, PAGE[1] - 2, MARK_BR)):
            for k, col in enumerate(cols):
                im.putpixel((x0 + k % 2, y0 + k // 2), col)
        im.save(png)
        marked += 1
        print("skin_post: markers written into %s" % os.path.basename(png))
    if marked != 1:
        sys.exit("skin_post: expected ONE full-page image on the %r page, painted %d" % (SUBPAGE, marked))


def wheel_opens_overlay(tui):
    """Give every stepper text the knobs' data-wheel action: a push opens MPC's knob overlay."""
    added = 0
    for d in tui["pageData"]["componentDefinitions"]["localComponentDefinitions"]:
        if not d["key"].startswith("shStepText"):
            continue
        acts = d["value"].setdefault("actions", [])
        if any(a.get("onAction") == "Enter Pressed" and a.get("handler") == "Show Overlay"
               for a in acts):
            continue
        acts.append({"version": 2, "onAction": "Enter Pressed", "handler": "Show Overlay",
                     "handleName": "", "additionalData": "knob overlay",
                     "handle remapping": {"version": 1, "map": []}})
        added += 1
    print("skin_post: %d stepper definition(s) open the knob overlay on a wheel press" % added)


def main():
    if len(sys.argv) != 2:
        sys.exit("usage: skin_post.py <skin dir>")
    sk = find_skins(sys.argv[1])
    path = os.path.join(sk, "TUI.json")
    if not os.path.isfile(path):
        sys.exit("skin_post: %s: no TUI.json" % path)
    with open(path) as f:
        tui = json.load(f)
    mark_page(sk, tui)
    wheel_opens_overlay(tui)
    with open(path, "w") as f:
        json.dump(tui, f, indent=2)


main()
