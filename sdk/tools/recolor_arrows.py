#!/usr/bin/env python3
"""Recolour the Mod Matrix's stepper arrows to their own layer's ink.

The original skin ships three copies of every arrow (unprefixed = layer 1, `_l2_`,
`_l3_`) but they were all baked in layer 1's violet, so on the MATRIX page the
DST steppers read violet whichever layer was in front.  The palette is the one
tools/gen_layout.py already uses (TCOL): layer 1 dark violet 9a66d4, layer 2
light gray e6e8ec, layer 3 pink e428ff.

Each glyph is a single hue with alpha anti-aliasing, so the recolour keeps the
alpha channel exactly and only replaces the RGB of pixels near the image's own
dominant colour -- outlines or any other artwork are left alone, and running it
twice changes nothing.

Called by port_skin.py after the images are copied (port_skin copies the original
skin's PNGs fresh every run, so this has to follow it).

Run standalone:  python3 sdk/tools/recolor_arrows.py
"""
import collections
import glob
import os
import sys

TCOL = [(0x9A, 0x66, 0xD4),     # layer 1: dark violet
        (0xE6, 0xE8, 0xEC),     # layer 2: light gray
        (0xE4, 0x28, 0xFF)]     # layer 3: pink
TOL = 60                        # how close to the dominant hue counts as "the glyph"


def layer_of(name):
    m = name.rsplit("_l", 1)
    if len(m) == 2 and m[1][:1] in ("2", "3") and m[1][1:2] == "_":
        return int(m[1][0])
    return 1


def recolor(skins_dir, verbose=True):
    from PIL import Image
    files = sorted(glob.glob(os.path.join(skins_dir, "sh_arrow_*_mxd*_*.png")))
    if not files:
        if verbose:
            print("recolor_arrows: no arrow images in %s" % skins_dir)
        return 0
    done = 0
    for path in files:
        target = TCOL[layer_of(os.path.basename(path)) - 1]
        im = Image.open(path).convert("RGBA")
        px = im.load()
        w, h = im.size
        opaque = [px[x, y] for y in range(h) for x in range(w) if px[x, y][3] > 8]
        if not opaque:
            continue
        # the glyph's own hue: the most common non-transparent colour
        dom = collections.Counter((r, g, b) for r, g, b, _ in opaque).most_common(1)[0][0]
        if dom == target:
            continue                                   # already this layer's ink
        changed = False
        for y in range(h):
            for x in range(w):
                r, g, b, a = px[x, y]
                if a <= 8 or (r, g, b) == target:
                    continue
                if abs(r - dom[0]) + abs(g - dom[1]) + abs(b - dom[2]) <= TOL * 3:
                    px[x, y] = (target[0], target[1], target[2], a)
                    changed = True
        if changed:
            im.save(path)
            done += 1
    if verbose:
        print("recolor_arrows: %d of %d arrows recoloured to their layer's ink"
              % (done, len(files)))
    return done


if __name__ == "__main__":
    here = os.path.dirname(os.path.abspath(__file__))
    skins = os.path.join(os.path.dirname(here), "plugins", "Noisestorm", "skins")
    sys.exit(0 if recolor(skins if len(sys.argv) < 2 else sys.argv[1]) >= 0 else 1)
