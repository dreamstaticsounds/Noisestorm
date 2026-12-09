#!/usr/bin/env python3
"""Draw the stepper arrows for real (build step, after gen_vst).

shadow_skin builds each stepper's prev/next tap-zone by cropping a rectangle out of "the
background" -- and since the layout's only `art file=` widget is the X/Y page's, that crop
lands in vst/xy_page.png at the stepper's PAGE coordinates.  Nothing in this tree ever draws
the glyph the crop is supposed to catch (the comment's widget_stepper/dot_stepper do not
exist here), so what those images have always contained is whatever happens to be at those
pixels of the X/Y page: flat plate colour until 1.1.1 baked the pad's white plate + grid in,
at which point every matrix arrow turned into a white box with a grid hairline in it.

So this script simply overwrites every sh_arrow_*.png in the built skin with the glyph that
was meant to be there: a solid triangle in the pad's violet, on transparency, at whatever
size the tap-zone already is (44x44 today, but read back from the file so a widget resize
follows by itself).  Build-time only -- nothing here runs on the device, and MPC draws the
same number of the same-sized images it already did.

usage: fix_stepper_arrows.py <skin dir> [<skin dir> ...]
       (a ".../build/skin" parent directory is accepted too)
"""
import glob
import os
import re
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
SRC = os.path.join(HERE, os.pardir, "src", "xyz_pad.c")


def pad_rgb():
    """(154, 102, 212) -- read from src/xyz_pad.c so the arrows are the pad's own violet."""
    m = re.search(r"^#define\s+PAD_RGB\s+(\d+),\s*(\d+),\s*(\d+)",
                  open(SRC, encoding="utf-8").read(), re.M)
    if not m:
        print("fix_stepper_arrows: #define PAD_RGB not found in %s" % SRC, file=sys.stderr)
        sys.exit(1)
    return tuple(int(g) for g in m.groups())


def draw(path, side, accent):
    from PIL import Image, ImageDraw
    with Image.open(path) as im:
        w, h = im.size
    if w < 4 or h < 4:
        return False
    ss = 4                                    # draw big, downsample: the edge antialiases
    big = Image.new("RGBA", (w * ss, h * ss), (0, 0, 0, 0))
    d = ImageDraw.Draw(big)
    mx = max(2, int(w * 0.20))                # side margins
    my = max(2, int(h * 0.20))                # top/bottom margins
    y0, y1 = my * ss, (h - my) * ss
    if side == "prev":                        # left tap-zone: pointing left
        pts = [(mx * ss, (h // 2) * ss), ((w - mx) * ss, y0), ((w - mx) * ss, y1)]
    else:                                     # right tap-zone: pointing right
        pts = [((w - mx) * ss, (h // 2) * ss), (mx * ss, y0), (mx * ss, y1)]
    d.polygon(pts, fill=accent + (255,))
    # BOX (area average), not LANCZOS: ringing at the alpha edge would leave near-transparent
    # coloured fringes on an image whose background is fully transparent.
    big.resize((w, h), getattr(Image, "Resampling", Image).BOX).save(path)
    return True


def main(argv):
    if len(argv) < 2:
        print(__doc__)
        return 2
    accent = pad_rgb()
    files = []
    for arg in argv[1:]:
        files += sorted(glob.glob(os.path.join(arg, "**", "sh_arrow_*.png"), recursive=True))
    if not files:
        print("fix_stepper_arrows: no sh_arrow_*.png found in %s" % argv[1:], file=sys.stderr)
        return 1
    n = 0
    skipped = 0
    for path in files:
        m = re.match(r"sh_arrow_.*_(prev|next)\.png$", os.path.basename(path))
        if not m:
            skipped += 1
            continue
        if draw(path, m.group(1), accent):
            n += 1
    print("fix_stepper_arrows: drew %d arrows (%d left untouched) in %s"
          % (n, skipped, ", ".join(argv[1:])))
    return 0 if n else 1


if __name__ == "__main__":
    sys.exit(main(sys.argv))
