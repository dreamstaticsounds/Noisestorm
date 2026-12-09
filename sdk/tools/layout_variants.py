#!/usr/bin/env python3
"""Generate three tab-arrangement variants of the Noisestorm SDK skin, plus
the in-session layout switch between them.

The skin's tab table (pageData.tabs) is a static list of
{componentName, fnKeyIndex, fnKeySubIndex, tabName, ...} entries; Q-Links follow
each page through "Screen Mode Q-Links.map" keyed by (fnKeyIndex+1,
fnKeySubIndex+1).  Rearranging the tabs therefore means rebuilding both tables
together -- nothing else in TUI.json changes, and rearranging itself involves
no plugin parameter (the layout is skin-only state, exactly like the shipping
skin).  The switch below binds two parameters that already exist unbound.

Three variants, from the user's spec ("," = function key, "+" = sub-tab):

  layout-1   8 keys   OSC(L1-3) FLT(L1-3) ENV(L1-3) LFO(L1-3) MTX(L1-3)
                      FX(L1-3) X/Y | MIXER + MASTER EQ + UI
                      RISK: fnKeyIndex 7 (8th key) is unproven on device --
                      the shipping skin maxes out at 7 keys (fnKeyIndex 6).

  layout-2   6 keys   OSC(L1-3) FLT(L1-3) (X/Y+ENV+LFO)(L1-3) MTX(L1-3)
                      FX(L1-3) | MIXER + MASTER EQ + UI
                      = the shipping arrangement + the UI sub-tab.

  layout-3   5 keys   (OSC+FLT+ENV+LFO+MTX+FX) L1, same L2, same L3,
                      X/Y | MIXER + MASTER EQ + UI

Each variant also gets a UI page (MASTER|UI) whose Mode image sh_mode_6_ui.png
is baked here: title and footer only.  The three per-layout description
blocks are gone: in their place the page shows an ESQ-1-style signal-flow
diagram of the SELECTED layout (sh_flow_1/2/3.png -- keycaps, violet flow
lines, the L/R output split and an X/Y pad glyph, in the theme's
black/violet/white, no amber), and the selector swaps it live: three diagram
instances stacked at the same bounds, each a Button group on Layer (the
shipping shSeg pattern) -- value == buttonId shows its diagram, the other two
show a transparent offImage (sh_flow_blank.png), so exactly one is on screen
and it changes the moment a LAYOUT segment is pressed.  On top of the baked
image the page carries three real controls, wired to parameters that already
exist and are unbound in the shipping skin (so the 433-id set is untouched):

  selector  3 segments "LAYOUT 1|2|3"   -> Parameter/Named/Layer   (no DSP)
  button    "SWITCH"                    -> Parameter/Named/Old Mix (intercepted)
  status    readout                     -> Old Mix (formatValue text)

The plugin (src/Noisestorm.cpp) intercepts the SWITCH press in
parameterChanged(), copies Content/layouts/<layer+1>/ -- TUI.json,
Q-Links.json, sh_mode_6_ui.png, sh_flow_1/2/3.png, sh_flow_blank.png -- over
Plugin Skins/ (tmp + rename), and shows
"LAYOUT n COPIED - RELOAD THE PLUGIN" in the status readout.  Reload = the
user's normal gesture (load another plugin, reopen Noisestorm); no MPC
restart.  Every layout-N output folder therefore also carries
Content/layouts/{1,2,3}/ with all three file sets.

Run from the fork root (sdk/):  python3 tools/layout_variants.py
Output: plugins/Noisestorm/layout-prototypes/layout-{1,2,3}/
        ├── Plugin Skins/                    (active = layout N)
        └── Content/layouts/{1,2,3}/         (the other two sets)
"""
import copy
import io
import json
import os
import shutil
import sys

from PIL import Image, ImageDraw, ImageFont

HERE = os.path.dirname(os.path.abspath(__file__))
FORK = os.path.dirname(HERE)                       # sdk/
SRC = os.path.join(FORK, "plugins", "Noisestorm", "skins")
OUT_ROOT = os.path.join(FORK, "plugins", "Noisestorm", "layout-prototypes")
FONT_DIR = os.path.abspath(os.path.join(FORK, os.pardir, "third_party",
                                        "mpc-vst-plugins", "tools", "html_art",
                                        "fonts"))

# ---------------------------------------------------------------- style ----
BG        = (13, 15, 18)      # #0d0f12  page interior
FRAME     = (23, 26, 31)      # #171a1f  border / title rule / dim frames
TITLE     = (217, 196, 255)   # #d9c4ff  lavender title
ACCENT    = (154, 102, 212)   # #9a66d4  theme accent
SEG_ON_T  = (97, 102, 107)    # segment gradient top (ON)
SEG_ON_B  = (42, 49, 56)      # segment gradient bottom (ON)
SEG_OFF_T = (72, 74, 78)      # OFF
SEG_OFF_B = (23, 26, 31)
TEXT_ON   = (242, 244, 246)   # #f2f4f6
TEXT_OFF  = (168, 176, 186)   # #a8b0ba
DIM       = (168, 176, 186)
FAINT     = (106, 112, 120)   # #6a7078

# ---------------------------------------------------------- layout spec ----
# section -> (definition group, tab-name prefix)
SECTIONS = [("OSC", "OSC"), ("FILTER", "FLT"), ("ENV", "ENV"),
            ("LFO", "LFO"), ("MATRIX", "MTX"), ("FX", "FX")]


def trio(i):
    """The three layers of section i as [(componentName, tabName), ...]."""
    group, prefix = SECTIONS[i]
    return [("%s|%s L%d" % (group, prefix, n), "%s L%d" % (prefix, n))
            for n in (1, 2, 3)]


MASTER = [("MASTER|MIXER", "MIXER"),
          ("MASTER|MASTER EQ", "MASTER EQ"),
          ("MASTER|UI", "UI")]
XY = [("MATRIX|X/Y", "X/Y")]

LAYOUTS = {
    1: [trio(0), trio(1), trio(2), trio(3), trio(4), trio(5), XY, MASTER],
    2: [trio(0), trio(1), XY + trio(2) + trio(3), trio(4), trio(5), MASTER],
    3: [[t[i] for t in (trio(0), trio(1), trio(2), trio(3), trio(4), trio(5))]
        for i in range(3)] + [XY, MASTER],
}

UI_COMP = "MASTER|UI"
UI_IMAGE = "sh_mode_6_ui.png"

# --------------------------------------------- UI-page switch components ----
# Interactive controls laid over the baked Mode image (which sits at page
# offset 18,14).  Every handle is a parameter that exists in the shipping
# plugin and is bound nowhere else, so no parameter id is added and no other
# control moves.  Both defs below are new; the readout reuses an existing def.
READOUT_DEF = "shReadout_928x54_48_e6e8ec_SemiBold_horizontallyCentred_Titillium_Web_p8"
LAYER_HANDLE = "Parameter/Named/Layer"        # selector: Choice, 3 options, no DSP
MIXOLD_HANDLE = "Parameter/Named/Old Mix"     # SWITCH: intercepted, never forwarded
SEG_X0, SEG_Y, SEG_STEP = 231, 76, 280        # page coords: image (213,62) + 16 gap
BTN_W, BTN_H = 210, 56
BTN_BOX = (1018, 520, BTN_W, BTN_H)           # image (1000,506): the old APPLY slot
OUT_BOX = (58, 510, 928, 54)                  # image (40,496): between blocks and footer


def _scaffold(actions):
    return {
        "version": 4,
        "actions": actions,
        "backgroundData": {"version": 1,
                           "focussed": {"version": 1, "colour": "0", "image": ""},
                           "unfocussed": {"version": 1, "colour": "0", "image": ""}},
        "ignoreMousePresses": False,
        "disableCoarseDataWheel": False,
        "repeats": 1,
        "hideQLinkBounds": True,
    }


def _button_child(on_image, off_image, button_id, group, w, h):
    return {
        "version": 2,
        "componentData": {"version": 1, "name": "Button", "type": "Button",
                          "data": {"version": 2, "onImage": on_image,
                                   "offImage": off_image, "buttonId": button_id,
                                   "numButtonsInGroup": group,
                                   "handleName": "Data",
                                   "gestureBehaviour": "Instant"}},
        "handle remapping": {"version": 1, "map": []},
        "bounds": {"version": 2, "acceptsHWFocus": "No",
                   "showWhenDataModelInvalid": "Show", "whenVisible": "Always",
                   "boundsType": "Absolute", "bounds": "0 0 %d %d" % (w, h),
                   "additionalInvalidatingHandles": []},
    }


def layout_defs():
    """The selector segments (the original shSeg_layer_* pattern, new art)
    and the SWITCH button (the shTap pattern)."""
    defs = []
    for i in range(3):
        d = _scaffold([{"version": 2, "onAction": "Mouse Down", "handler": "Q-Link",
                        "handleName": "Data", "additionalData": "",
                        "handle remapping": {"version": 1, "map": []}}])
        d["componentsData"] = [_button_child("sh_seg_layout_%d_on.png" % i,
                                             "sh_seg_layout_%d_off.png" % i,
                                             i, 3, 264, 64)]
        defs.append(("shSeg_layout_%d" % i, d))
    sw = _scaffold([{"version": 2, "onAction": "Enter Pressed",
                     "handler": "Toggle Switch", "handleName": "Data",
                     "additionalData": "",
                     "handle remapping": {"version": 1, "map": []}}])
    sw["componentsData"] = [_button_child("sh_tap_switch_on.png",
                                          "sh_tap_switch.png",
                                          1, 1, BTN_W, BTN_H)]
    defs.append(("shTap_layout_switch", sw))
    # the three diagrams: a Button group on Layer, exactly like the segments,
    # but display-only (no actions -- a press on the diagram must not move the
    # selector) and with a transparent offImage, so only the selected layout's
    # diagram is on screen
    for i in range(3):
        d = _scaffold([])
        d["componentsData"] = [_button_child(DIAG_IMAGES[i], BLANK_IMAGE,
                                             i, 3, DIAG_W, DIAG_H)]
        defs.append(("shDiag_layout_%d" % i, d))
    return defs


def _inst(name, typ, handle, box, focus, inv):
    return {
        "version": 2,
        "componentData": {"version": 1, "name": name, "type": typ,
                          "data": {"version": 1, "handleName": "Data"}},
        "handle remapping": {"version": 1,
                             "map": [{"key": "Data", "value": handle}]},
        "bounds": {"version": 2, "acceptsHWFocus": focus,
                   "showWhenDataModelInvalid": "Show", "whenVisible": "Always",
                   "boundsType": "Absolute",
                   "bounds": "%d %d %d %d" % box,
                   # refresh straight from the bound handle: the segment must
                   # relight the moment layer moves, without waiting for an
                   # unrelated invalidation (the layerize attempts lacked this).
                   "additionalInvalidatingHandles": inv},
    }


def layout_components():
    """The seven control instances on the UI page."""
    comps = [_inst("Layout %d" % (i + 1), "shSeg_layout_%d" % i, LAYER_HANDLE,
                   (SEG_X0 + i * SEG_STEP, SEG_Y, 264, 64), "Yes",
                   [LAYER_HANDLE]) for i in range(3)]
    comps.append(_inst("SWITCH", "shTap_layout_switch", MIXOLD_HANDLE,
                       BTN_BOX, "No", [MIXOLD_HANDLE]))
    comps.append(_inst("Layout status", READOUT_DEF, MIXOLD_HANDLE,
                       OUT_BOX, "No", [MIXOLD_HANDLE]))
    # the diagrams, all three at the same box: the Layer value picks which
    # one shows (invalidating on Layer keeps the swap instant on press)
    comps += [_inst("Layout diagram %d" % (i + 1), "shDiag_layout_%d" % i,
                    LAYER_HANDLE, DIAG_BOX, "No", [LAYER_HANDLE])
              for i in range(3)]
    return comps


def render_art():
    """Segment + button PNGs for the controls above: {filename: bytes}."""
    out = {}
    f_seg = font("SemiBold", 26)
    for i in range(3):
        for on in (False, True):
            im = Image.new("RGBA", (264, 64), (0, 0, 0, 0))
            segment(ImageDraw.Draw(im), 0, 0, 264, 64,
                    "LAYOUT %d" % (i + 1), on, f_seg)
            buf = io.BytesIO()
            im.save(buf, format="PNG")
            out["sh_seg_layout_%d_%s.png" % (i, "on" if on else "off")] = \
                buf.getvalue()
    f_btn = font("Bold", 24)
    for on in (False, True):
        im = Image.new("RGBA", (BTN_W, BTN_H), (0, 0, 0, 0))
        d = ImageDraw.Draw(im)
        fill = lerp(ACCENT, (255, 255, 255), 0.25) if on else ACCENT
        rounded(d, [0, 0, BTN_W - 1, BTN_H - 1], 6, fill + (255,))
        d.text((BTN_W // 2, BTN_H // 2), "SWITCH", font=f_btn,
               fill=BG + (255,), anchor="mm")
        buf = io.BytesIO()
        im.save(buf, format="PNG")
        out["sh_tap_switch%s.png" % ("_on" if on else "")] = buf.getvalue()
    return out


def font(name, size):
    return ImageFont.truetype(os.path.join(FONT_DIR, "TitilliumWeb-%s.ttf" % name), size)


# ------------------------------------------------------------- the PNG -----
def lerp(a, b, t):
    return tuple(int(round(a[i] + (b[i] - a[i]) * t)) for i in range(3))


def segment(draw, x, y, w, h, label, on, f):
    top, bot = (SEG_ON_T, SEG_ON_B) if on else (SEG_OFF_T, SEG_OFF_B)
    fade = 44                      # gradient reaches the flat bottom colour at y+44
    for yy in range(h):
        t = min(1.0, yy / fade)
        draw.line([(x, y + yy), (x + w - 1, y + yy)], fill=lerp(top, bot, t))
    col = TEXT_ON if on else TEXT_OFF
    draw.text((x + w // 2, y + h // 2), label, font=f, fill=col, anchor="mm")


def rounded(draw, box, r, fill):
    draw.rounded_rectangle(box, radius=r, fill=fill)


# ------------------------------------------------------- flow diagrams ----
# The UI page's diagram area: one signal-flow diagram per layout, in the
# style of the ESQ-1's VOICE panel diagram (keycaps joined by flow lines, an
# L/R output split, an X/Y pad glyph) -- minus the dust, and in the
# theme's black/violet/white instead of the ESQ's amber.  Three PNGs are
# stacked at the same bounds and swapped by the selector through the
# shipping shSeg pattern (a Button group on Layer: value == buttonId shows
# onImage, the other two show the transparent sh_flow_blank.png).
DIAG_W, DIAG_H = 1170, 335
DIAG_BOX = (58, 169, DIAG_W, DIAG_H)   # page coords = image (40,155) + (18,14)
DIAG_IMAGES = ["sh_flow_1.png", "sh_flow_2.png", "sh_flow_3.png"]
BLANK_IMAGE = "sh_flow_blank.png"
# the file set the plugin's SWITCH copies from Content/layouts/<n>/
COPY_FILES = ("TUI.json", "Q-Links.json", UI_IMAGE) + \
    tuple(DIAG_IMAGES) + (BLANK_IMAGE,)

FLOW      = (154, 102, 212)   # violet flow lines (the ESQ's amber, themed)
FLOW_LT   = (198, 164, 242)   # chip text
CAP_FILL  = (24, 27, 33)      # keycap body
CAP_EDGE  = (58, 63, 72)
CAP_GLOSS = (78, 84, 94)      # the keycap's lit top edge


def cap(d, x, y, w, h):
    """A keycap, ESQ style: dark rounded body, thin edge, lit top."""
    d.rounded_rectangle([x, y, x + w - 1, y + h - 1], radius=7,
                        fill=CAP_FILL + (255,), outline=CAP_EDGE + (255,),
                        width=2)
    d.line([(x + 7, y + 3), (x + w - 8, y + 3)], fill=CAP_GLOSS + (255,))


def above(d, cx, name, key, y_name, y_key, f_name, f_key,
          fill=(242, 244, 246)):
    """The caption stack above a cap: name in white, key index under it."""
    d.text((cx, y_name), name, font=f_name, fill=fill + (255,), anchor="ms")
    d.text((cx, y_key), key, font=f_key, fill=FAINT + (255,), anchor="ms")


def chips(d, cx, cy, items, f, maxw=None, gap=6):
    """The sub-tab pills inside a cap (the pages behind this key).  The
    padding shrinks until the row fits maxw, so dense rows (the layout-3
    chain) stay inside the cap."""
    pad = 13
    while pad > 4:
        ws = [d.textlength(t, font=f) + pad * 2 for t in items]
        if maxw is None or sum(ws) + gap * (len(ws) - 1) <= maxw:
            break
        pad -= 1
    x = cx - (sum(ws) + gap * (len(ws) - 1)) / 2
    for t, w in zip(items, ws):
        d.rounded_rectangle([x, cy - 11, x + w - 1, cy + 11], radius=10,
                            outline=FLOW + (255,), width=2)
        d.text((x + w / 2, cy), t, font=f, fill=FLOW_LT + (255,), anchor="mm")
        x += w + gap


def xy_pad(d, x, y, w, h):
    """The X/Y pad glyph inside an X/Y keycap: a dim grid with the puck
    parked in the middle (the pad's home position)."""
    gx0, gy0 = x + 14, y + 12
    gx1, gy1 = x + w - 14, y + h - 12
    grid = (86, 92, 104)
    for i in (1, 2, 3):                     # quarters -> four cells across
        gx = gx0 + (gx1 - gx0) * i // 4
        d.line([(gx, gy0), (gx, gy1)], fill=grid + (255,))
    gy = (gy0 + gy1) // 2                   # halves -> two rows
    d.line([(gx0, gy), (gx1, gy)], fill=grid + (255,))
    cx, cy = (gx0 + gx1) // 2, (gy0 + gy1) // 2
    d.ellipse([cx - 5, cy - 5, cx + 5, cy + 5], fill=FLOW + (255,))


def outputs(d, x, y, run, f):
    """The ESQ's output split: one line in, a jog up to LEFT, straight on to
    RIGHT, both labels in the line colour at the ends."""
    sx = x + run
    d.line([(x, y), (sx, y)], fill=FLOW + (255,), width=3)
    d.line([(sx, y), (sx + 30, y - 36)], fill=FLOW + (255,), width=3)
    d.line([(sx + 30, y - 36), (sx + 54, y - 36)], fill=FLOW + (255,), width=3)
    d.line([(sx, y), (sx + 54, y)], fill=FLOW + (255,), width=3)
    d.text((sx + 62, y - 36), "LEFT", font=f, fill=FLOW + (255,), anchor="lm")
    d.text((sx + 62, y), "RIGHT", font=f, fill=FLOW + (255,), anchor="lm")


def bake_flow(n):
    """sh_flow_<n>.png (DIAG_W x DIAG_H, transparent): how layout n organises
    the function keys, as an ESQ-style signal-flow diagram.  Layouts 1 and 2
    share the spine (OSC -> FLT -> FX -> MIX -> L/R) with the matrix hanging
    off it on a MOD line (the ESQ's AM marker); layout 3 is the ESQ's source
    column itself -- three layer keys merging into MIX."""
    im = Image.new("RGBA", (DIAG_W, DIAG_H), (0, 0, 0, 0))
    d = ImageDraw.Draw(im)
    f_name = font("SemiBold", 20)
    f_key = font("SemiBold", 12)
    f_chip = font("SemiBold", 13)
    f_out = font("SemiBold", 17)
    f_mod = font("SemiBold", 14)

    if n in (1, 2):
        # the audio path: four caps across the top, joined left to right
        keys = ["PAGE 1", "PAGE 2"] + (["PAGE 6", "PAGE 8"] if n == 1
                                       else ["PAGE 5", "PAGE 6"])
        names = ["OSC", "FLT", "FX", "MIX"]
        tabs = [["L1", "L2", "L3"]] * 3 + [["MIXER", "EQ", "UI"]]
        xs, w, y, h, cy = [10, 260, 510, 760], 180, 66, 80, 106
        for i in range(3):
            d.line([(xs[i] + w, cy), (xs[i + 1], cy)], fill=FLOW + (255,),
                   width=3)
        for x, name, key, ch in zip(xs, names, keys, tabs):
            cap(d, x, y, w, h)
            above(d, x + w // 2, name, key, 40, 58, f_name, f_key)
            chips(d, x + w // 2, cy, ch, f_chip, maxw=w - 16)
        outputs(d, 940, cy, 70, f_out)

        if n == 1:
            # every section on its own key: ENV, LFO, MTX in a row below the
            # spine with X/Y beside MTX at the same 195px centre spacing
            bottom = [(10, "ENV", "PAGE 3"), (205, "LFO", "PAGE 4"),
                      (400, "MTX", "PAGE 5"), (595, "X/Y", "PAGE 7")]
            for x, name, key in bottom:
                cap(d, x, 258, 150, 64)
                above(d, x + 75, name, key, 232, 250, f_name, f_key)
                if name == "X/Y":
                    xy_pad(d, x, 258, 150, 64)
                else:
                    chips(d, x + 75, 290, ["L1", "L2", "L3"], f_chip,
                          maxw=134)
        else:
            # the shipping arrangement: page 3 carries X/Y + ENV + LFO as one
            # grouped key (the ESQ's group column, flattened)
            cap(d, 10, 258, 360, 74)
            above(d, 190, "X/Y ENV LFO", "PAGE 3", 232, 250, f_name, f_key)
            chips(d, 190, 279, ["X/Y", "ENV L1", "ENV L2", "ENV L3"], f_chip,
                  maxw=344)
            chips(d, 190, 311, ["LFO L1", "LFO L2", "LFO L3"], f_chip,
                  maxw=344)
            cap(d, 400, 258, 150, 74)
            above(d, 475, "MTX", "PAGE 4", 232, 250, f_name, f_key)
            chips(d, 475, 295, ["L1", "L2", "L3"], f_chip, maxw=134)

        # the matrix modulates the chain: the ESQ's AM line, violet -- off
        # the cap's top-right corner and up-left into the spine gap, angled
        # so it never crosses the MTX caption
        d.line([(550, 258), (475, cy)], fill=FLOW + (255,), width=3)
        ax, ay = (550 + 475) / 2, (258 + cy) / 2
        ux, uy = (475 - 550) / 169.7, (cy - 258) / 169.7
        px, py = -uy, ux
        d.polygon([(ax + ux * 8, ay + uy * 8),
                   (ax - ux * 5 + px * 6.5, ay - uy * 5 + py * 6.5),
                   (ax - ux * 5 - px * 6.5, ay - uy * 5 - py * 6.5)],
                  fill=FLOW + (255,))
        d.text((ax + 14, ay - 10), "MOD", font=f_mod, fill=FLOW + (255,),
               anchor="lm")
    else:
        # the ESQ's source column: three layer keys, each carrying the whole
        # chain as sub-tabs, merging into MIX -> L/R.  No light panel: the
        # caps sit straight on the page, labels in white.
        d.text((174, 30), "LAYERS - PAGES 1, 2, 3", font=font("SemiBold", 14),
               fill=FAINT + (255,), anchor="ms")
        chain = ["OSC", "FLT", "ENV", "LFO", "MTX", "FX"]
        cys = []
        for ly, lab in ((60, "L1"), (146, "L2"), (232, "L3")):
            d.text((174, ly - 8), lab, font=font("SemiBold", 17),
                   fill=(242, 244, 246) + (255,), anchor="ms")
            cap(d, 24, ly, 300, 62)
            chips(d, 174, ly + 31, chain, f_chip, maxw=284, gap=5)
            cys.append(ly + 31)
        # the three merge BELOW the X/Y pad and rise into MIX's underside, so
        # X/Y can take the old MIX spot with MIX beside it
        conv = 243
        d.line([(324, cys[0]), (358, cys[0]), (398, conv)],
               fill=FLOW + (255,), width=3)
        d.line([(324, cys[1]), (398, conv)], fill=FLOW + (255,), width=3)
        d.line([(324, cys[2]), (358, cys[2]), (398, conv)],
               fill=FLOW + (255,), width=3)
        d.line([(398, conv), (780, conv), (780, 217)],
               fill=FLOW + (255,), width=3)
        # X/Y in the old MIX spot, MIX moved over to its right: side by side
        cap(d, 470, 137, 180, 80)
        above(d, 560, "X/Y", "PAGE 4", 113, 131, f_name, f_key)
        xy_pad(d, 470, 137, 180, 80)
        cap(d, 690, 137, 180, 80)
        above(d, 780, "MIX", "PAGE 5", 113, 131, f_name, f_key)
        chips(d, 780, 177, ["MIXER", "EQ", "UI"], f_chip, maxw=164)
        outputs(d, 870, cys[1], 140, f_out)

    buf = io.BytesIO()
    im.save(buf, format="PNG")
    return buf.getvalue()


def render_diagrams():
    """{filename: bytes} for the three diagrams + the transparent offImage."""
    out = {DIAG_IMAGES[i]: bake_flow(i + 1) for i in range(3)}
    blank = Image.new("RGBA", (DIAG_W, DIAG_H), (0, 0, 0, 0))
    buf = io.BytesIO()
    blank.save(buf, format="PNG")
    out[BLANK_IMAGE] = buf.getvalue()
    return out


def bake_ui_page():
    """Bake sh_mode_6_ui.png (1250x600): title and footer only.  The middle
    of the page is the diagram area -- sh_flow_*.png (see bake_flow), swapped
    live by the selector.  The selector, SWITCH button and status readout are
    real components laid over this image (see layout_components), so nothing
    interactive is drawn here.  Returns the PNG bytes."""
    W, H = 1250, 600
    im = Image.new("RGBA", (W, H), BG + (255,))
    d = ImageDraw.Draw(im)

    f_title = font("Bold", 20)
    f_foot = font("Regular", 16)

    # frame + title rule (matches sh_mode_N_0.png)
    d.rectangle([1, 1, W - 2, H - 2], outline=FRAME + (255,), width=2)
    d.text((22, 30), "LAYOUT", font=f_title, fill=TITLE + (255,), anchor="ls")
    d.line([(4, 38), (W - 5, 38)], fill=FRAME + (255,), width=1)

    # footer note: how the switch is performed and what happens after
    d.text((40, 578), "pick a LAYOUT, press SWITCH, then reload the plugin "
                      "(load another plugin, reopen Noisestorm) - or restart "
                      "MPC",
           font=f_foot, fill=FAINT + (255,), anchor="ls")

    buf = io.BytesIO()
    im.save(buf, format="PNG")
    return buf.getvalue()


# ------------------------------------------------------------ generation ----
def compact(doc):
    return json.dumps(doc, separators=(",", ":"))


def build_variant(n, src_tui, src_ql, src_tabs, src_qmap, defs_keys):
    keys = LAYOUTS[n]
    tabs, qmap = [], []
    for fk, key in enumerate(keys):
        for sub, (comp, name) in enumerate(key):
            if comp == UI_COMP:
                base = src_tabs["MASTER|MIXER"]          # same size/scale/bounds
            else:
                base = src_tabs[comp]
            t = copy.deepcopy(base)
            t["fnKeyIndex"] = fk
            t["fnKeySubIndex"] = sub
            t["tabName"] = name
            t["componentName"] = comp
            tabs.append(t)

            if comp in src_tabs:
                old = src_tabs[comp]
                e = copy.deepcopy(src_qmap[(old["fnKeyIndex"] + 1,
                                            old["fnKeySubIndex"] + 1)])
            else:                                        # UI page: no Q-Links
                e = {"Tab": 0, "SubTab": 0, "Bank Direction": "Column",
                     "Q-Links": {"Q-Link %d" % q: -1 for q in range(1, 17)}}
            e["Tab"] = fk + 1
            e["SubTab"] = sub + 1
            qmap.append(e)

    # TUI: swap the tab table, append the display-only UI page definition
    tui = copy.deepcopy(src_tui)
    tui["pageData"]["tabs"] = tabs
    ui_def = copy.deepcopy(next(d for d in
                                tui["pageData"]["componentDefinitions"]
                                ["localComponentDefinitions"]
                                if d["key"] == "MASTER|MIXER"))
    ui_def["key"] = UI_COMP
    mode = ui_def["value"]["componentsData"][1]           # [0]=Background [1]=Mode
    assert mode["componentData"]["name"] == "Mode"
    mode["componentData"]["data"]["image"] = UI_IMAGE
    ui_def["value"]["componentsData"] = ui_def["value"]["componentsData"][:2]
    # the interactive controls over the baked image: selector, SWITCH, status
    ui_def["value"]["componentsData"].extend(layout_components())
    tui["pageData"]["componentDefinitions"]["localComponentDefinitions"].append(ui_def)
    for key, d in layout_defs():
        tui["pageData"]["componentDefinitions"]["localComponentDefinitions"].append(
            {"key": key, "value": d})

    # Q-Links: move every page's set with it; Program Mode stays untouched
    ql = copy.deepcopy(src_ql)
    ql["Screen Mode Q-Links"]["map"] = qmap
    return tui, ql


def validate(n, tui, ql):
    tabs = tui["pageData"]["tabs"]
    defs = {d["key"] for d in
            tui["pageData"]["componentDefinitions"]["localComponentDefinitions"]}
    seen, per_key = set(), {}
    for t in tabs:
        pos = (t["fnKeyIndex"], t["fnKeySubIndex"])
        assert pos not in seen, "layout %d: duplicate tab position %s" % (n, pos)
        seen.add(pos)
        per_key.setdefault(t["fnKeyIndex"], []).append(t["fnKeySubIndex"])
        assert t["componentName"] in defs, \
            "layout %d: %s not in componentDefinitions" % (n, t["componentName"])
    for fk, subs in per_key.items():
        assert sorted(subs) == list(range(len(subs))), \
            "layout %d: key %d subs not contiguous: %s" % (n, fk, subs)
    have = {(e["Tab"], e["SubTab"]) for e in ql["Screen Mode Q-Links"]["map"]}
    want = {(t["fnKeyIndex"] + 1, t["fnKeySubIndex"] + 1) for t in tabs}
    assert have == want, "layout %d: Q-Links mismatch: %s" % (
        n, (want - have, have - want))
    max_key = max(t["fnKeyIndex"] for t in tabs)
    return max_key + 1, len(tabs)


def main():
    with open(os.path.join(SRC, "TUI.json")) as fh:
        src_tui = json.load(fh)
    with open(os.path.join(SRC, "Q-Links.json")) as fh:
        src_ql = json.load(fh)

    src_tabs = {t["componentName"]: t for t in src_tui["pageData"]["tabs"]}
    src_qmap = {(e["Tab"], e["SubTab"]): e
                for e in src_ql["Screen Mode Q-Links"]["map"]}
    assert len(src_tabs) == len(src_tui["pageData"]["tabs"]), "dup componentNames"

    # sanity: round-trip the compact writer against the shipping files
    assert compact(src_tui) == open(os.path.join(SRC, "TUI.json")).read()
    assert compact(src_ql) == open(os.path.join(SRC, "Q-Links.json")).read()

    # phase 1: build all three variants in memory (their file sets are needed
    # by every output folder, since each carries Content/layouts/{1,2,3})
    variants = {}
    counts = {}
    for n in (1, 2, 3):
        tui, ql = build_variant(n, src_tui, src_ql, src_tabs, src_qmap, None)
        counts[n] = validate(n, tui, ql)
        variants[n] = {"TUI.json": compact(tui).encode(),
                       "Q-Links.json": compact(ql).encode(),
                       UI_IMAGE: bake_ui_page(),
                       "_tabs": tui["pageData"]["tabs"]}
    art = render_art()
    art.update(render_diagrams())
    for n in (1, 2, 3):
        variants[n].update(art)

    # phase 2: write layout-N/Plugin Skins (active = N) + Content/layouts/*
    for n in (1, 2, 3):
        out = os.path.join(OUT_ROOT, "layout-%d" % n, "Plugin Skins")
        if os.path.isdir(out):
            shutil.rmtree(out)
        shutil.copytree(SRC, out)

        files = {k: v for k, v in variants[n].items() if k != "_tabs"}
        for name, data in files.items():
            with open(os.path.join(out, name), "wb") as fh:
                fh.write(data)

        # the written files must parse back and match what we validated
        with open(os.path.join(out, "TUI.json"), "rb") as fh:
            assert json.loads(fh.read())["pageData"]["tabs"] == variants[n]["_tabs"]

        # all three file sets live in Content/ too: the plugin's SWITCH copies
        # Content/layouts/<n>/* over Plugin Skins/ (mpc never scans Content/)
        for m in (1, 2, 3):
            cd = os.path.join(OUT_ROOT, "layout-%d" % n, "Content",
                              "layouts", str(m))
            os.makedirs(cd, exist_ok=True)
            for name in COPY_FILES:
                with open(os.path.join(cd, name), "wb") as fh:
                    fh.write(variants[m][name])

        nkeys, npages = counts[n]
        print("layout-%d: %d keys, %d pages -> %s (+ Content/layouts/)"
              % (n, nkeys, npages, os.path.relpath(out, FORK)))

    # the same sets also go into the project's Content/, which build.py copies
    # into every build output -- install any variant skin and the switch works
    # without a second copy step
    proj = os.path.join(FORK, "plugins", "Noisestorm", "Content", "layouts")
    if os.path.isdir(proj):
        shutil.rmtree(proj)
    for m in (1, 2, 3):
        cd = os.path.join(proj, str(m))
        os.makedirs(cd, exist_ok=True)
        for name in COPY_FILES:
            with open(os.path.join(cd, name), "wb") as fh:
                fh.write(variants[m][name])
    print("project Content/layouts/{1,2,3} refreshed")

    print("done")


if __name__ == "__main__":
    sys.exit(main())
