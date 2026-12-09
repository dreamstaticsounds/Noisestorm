#!/usr/bin/env python3
"""Write vst/layout.conf: the Noisestorm skin (7 tabs, per-layer colours).

    python3 tools/gen_layout.py

Geometry = the approved v3 mockups (v3-mockups/*.png), squeezed to the device's real
touch-box model: the framework writes knob names+values UNDER the ring, so every knob
here is ns=0 (its name drawn as a static text line above the ring, like the mockups)
and tight neighbours get bw= to keep the touch boxes apart.  Layer 1 = dark violet,
layer 2 = light gray, layer 3 = pink e428ff, MASTER = dark violet, via ink=/ink_dim=.

Layout y = mockup y + 86 (the plugin strip); both the mockups and the preview render
are 1280x628, so layout coords map 1:1 onto the mockups shifted down by 86.

Fonts are +40% on every tab except MATRIX (which already reads correctly), applied by
scaling the text/readout/knob-value sizes through the SC factor below.

The tabs are OSC, ENV, FILTER, LFO, MATRIX, FX, MASTER; each qlinks line below is one
sub-page of its tab (the Noisestorm B matrix-page mechanism), so MATRIX has two -- MATRIX and
the 1.1 X/Y pad page -- and MASTER has two: MIXER and MASTER EQ.  Widgets only on some
sub-pages carry banks="<title>|<title>" -- without it every sub-page of a tab draws the same
screen.
"""
import json
import os

HERE = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUT = os.path.join(HERE, "vst", "layout.conf")
# the version the folded-in About line prints on MASTER/MIXER: vst.json's number is
# major*1000 + minor*100 + patch, so 1110 -> "1.1.10" (1000 -> "1.0.0").
# (the old minor*10 + patch scheme cannot hold a two-digit patch: 1020 would
#  decode as "1.2.0").
_VER = json.load(open(os.path.join(HERE, "vst", "vst.json"))).get("version", 1000)
VERSION = "%d.%d.%d" % (_VER // 1000, _VER % 1000 // 100, _VER % 100)

INKS = [
    ("9a66d4", "5a2494"),     # layer 1: dark violet
    ("e6e8ec", "9aa0a8"),     # layer 2: light gray
    ("e428ff", "8f1aa6"),     # layer 3: pink
    ("d9c4ff", "9a66d4"),     # the master strip: light violet (its own, not a layer's)
]
M_INK = ("9a66d4", "5a2494")
TCOL = ["9a66d4", "e6e8ec", "e428ff"]

LAY = {1: ' when=layer:"Layer 1"', 2: ' when=layer:"Layer 2"', 3: ' when=layer:"Layer 3"'}

# base text sizes (framework units) and the per-tab scale.  MATRIX keeps 1.0 (reads
# correctly); every other tab is +40% per the mockup review.
TXT_BASE = 1.5     # text widget em size (framework default)
TS_BASE = 34       # readout value px
VS_BASE = 18       # knob value px
SC = 1.4           # current tab's font scale (set before each tab)

L = []
def w(s):
    L.append(s)

def set_scale(sc):
    global SC
    SC = sc

def text(cx, cy, s, ink=None, when="", size=None, banks="", ext=""):
    # color=, NOT ink=: shadow_skin's text bake reads only w["color"] (baked_cmds), so the
    # ink= we used to emit was silently dropped and every label stayed theme white on every
    # layer (the 1.0 note: "the colors do not change corresponding to their layers").
    # ext= carries the htext attributes (weight=/align=/...): setting any of them switches
    # the bake from the fixed 15px "text" command to "htext", where size= IS the px size.
    col = f" color={ink}" if ink else ""
    sz = size if size is not None else round(TXT_BASE * SC, 2)
    b = f' banks="{banks}"' if banks else ""
    w(f'text cx={cx} cy={cy} label="{s}" size={sz}{col}{when}{b}{ext}')

def layer_selector(banks=""):
    # The tabs' shared Layer 1/2/3 selector.  It MUST be a widget inside a tab (a bare
    # top-level line gets swallowed by parse_layout as a style line) and MUST carry
    # key=layer, or the buttons bind to nothing.  Never when=-gated (it must survive on
    # every Q-Link sub-page that edits a layer).  banks= is only for a sub-page that is NOT
    # per-layer: MATRIX's X/Y page is the master pad, so it gates this one out of there and
    # keeps the page's whole top band for the pad's value readouts.
    # sw=/sh= size the segments (w=/h= are ignored by seg_rects) and tsize= the caption's
    # px: 117x33 at the renderer's 14px was too small to read (the 1.0 round-2 note).
    b = f' banks="{banks}"' if banks else ""
    w(f'enum_h cx=640 cy=130 sw=264 sh=64 key=layer tsize=26{b}')

def frame(x, y, fw, fh, title, when="", banks=""):
    b = f' banks="{banks}"' if banks else ""
    w(f'frame x={x} y={y} w={fw} h={fh} title="{title}"{when or ""}{b}')

def knob(cx, cy, r, label, key, when, ink, bw=None, label_text=True, fy=None, banks=""):
    ix, dim = INKS[ink] if ink is not None else M_INK
    b = f" bw={bw}" if bw else ""
    bb = f' banks="{banks}"' if banks else ""
    vs = round(VS_BASE * SC)
    w(f'knob cx={cx} cy={cy} r={r} ns=0 vs={vs} label="{label}" key={key}{when} '
      f'ink={ix} ink_dim={dim}{b}{bb}')
    if label_text:
        # the name sits 44 px above the ring centre (mockup geometry: label ink ~28 px
        # above the ring top, the 1.0 note "text too close to the knobs"), never higher
        # than 38 px below the frame's top border so it cannot cross the frame rule
        # (fy = the frame's y; the rule is at fy+36.5).
        text(cx, max(cy - r - 44, (fy + 38) if fy is not None else cy - r - 44),
             label, ink=ix, when=when, banks=banks)

def popup(cx, cy, pw, ph, label, key, when, cols=None, cw=None, banks=""):
    c = f" cols={cols}" if cols else ""
    d = f" cw={cw}" if cw else ""
    b = f' banks="{banks}"' if banks else ""
    w(f'popup cx={cx} cy={cy} w={pw} h={ph} label="{label}" key={key}{when}{c}{d}{b}')

def stepper(cx, cy, sw, sh, label, key, when, banks=""):
    # The MATRIX destination field: tap the text (or turn the Q-Link/data
    # wheel) to step the destination list by one, arrows step too, double-tap opens MPC's
    # native knob overlay.  Arrows bind <key>_prev / <key>_next (tools/gen_params.py).
    b = f' banks="{banks}"' if banks else ""
    w(f'stepper cx={cx} cy={cy} w={sw} h={sh} label="{label}" key={key}{when}{b}')

def readout(cx, cy, rw, rh, key, when, tcol, tsize=None, banks=""):
    ts = tsize if tsize is not None else round(TS_BASE * SC)
    b = f' banks="{banks}"' if banks else ""
    w(f'readout cx={cx} cy={cy} w={rw} h={rh} label="-" key={key} tsize={ts} tcolor={tcol}{when}{b}')

def toggle(cx, cy, label, key, when, bw=None, banks=""):
    b = f" bw={bw}" if bw else ""
    bb = f' banks="{banks}"' if banks else ""
    w(f'toggle cx={cx} cy={cy} label="{label}" key={key}{when}{b}{bb}')

def button(cx, cy, bw_, bh_, label, key, when, color=None, banks=""):
    # color= is the button's fill (shadow_skin's boxbtn); the three LAYER EDIT buttons take
    # their layer's ink so they read as that layer's, like the parameter labels do.
    c = f" color={color}" if color else ""
    bb = f' banks="{banks}"' if banks else ""
    w(f'button cx={cx} cy={cy} w={bw_} h={bh_} label="{label}" key={key}{when}{c}{bb}')

FADER_FRAMES = 53          # positions in each mixer fader filmstrip (strip_frames(230))
W_PAGE, H_PAGE = 1280, 628   # the plugin area (layout y 86..714): the pad's own coordinate space


def slider_v(cx, cy, sw, sh, label, key, when, ns=None, strip=None, frames=None, banks=""):
    n = f" ns={ns}" if ns is not None else ""
    s = f" strip={strip}" if strip else ""
    fr = f" frames={frames}" if (strip and frames) else ""
    bb = f' banks="{banks}"' if banks else ""
    w(f'slider_v cx={cx} cy={cy} w={sw} h={sh} label="{label}" key={key}{when}{n}{s}{fr}{bb}')


def gen_faders():
    """Write vst/faders/fader_*.png: the four mixer fader filmstrips (FADER_FRAMES positions
    of the stock 70x230 vertical slider).  The stock slider's inside colour is CSS-only and
    shared by every fader of the same size (.slider-fill = theme knob-dot, violet), so each
    channel sources its own strip= image instead -- the mechanism stock skins use.  Geometry
    matches the stock drawing exactly (pad 4, cap dia 62, travel 160): well #050403 rx35, a
    6 px fill from the cap's centre down in the channel colour, cap knob-face #171a1f with
    the #2a3138 ring.  Colours: the three layers theirs (INKS), the master fill 303030."""
    from PIL import Image, ImageDraw
    d = os.path.join(HERE, "vst", "faders")
    os.makedirs(d, exist_ok=True)
    w_, h_, pad = 70, 230, 4
    th = w_ - 2 * pad
    travel = h_ - 2 * pad - th
    cols = {"master": "303030", "l1": INKS[0][0], "l2": INKS[1][0], "l3": INKS[2][0]}
    for name, hx in cols.items():
        rgb = tuple(int(hx[i:i + 2], 16) for i in (0, 2, 4))
        im = Image.new("RGBA", (w_, h_ * FADER_FRAMES), (0, 0, 0, 0))
        dr = ImageDraw.Draw(im)
        for k in range(FADER_FRAMES):
            y0 = k * h_
            ty = y0 + pad + round((1.0 - k / (FADER_FRAMES - 1)) * travel)
            cy = ty + th // 2
            dr.rounded_rectangle([0, y0, w_ - 1, y0 + h_ - 1], radius=w_ // 2, fill=(5, 4, 3, 255))
            dr.rounded_rectangle([w_ // 2 - 3, cy, w_ // 2 + 2, y0 + h_ - pad], radius=3, fill=rgb + (255,))
            dr.ellipse([w_ // 2 - th // 2, ty, w_ // 2 + th // 2 - 1, ty + th - 1],
                       fill=(23, 26, 31, 255), outline=(42, 49, 56, 255), width=2)
        im.save(os.path.join(d, "fader_%s.png" % name))

# ---------------------------------------------------------------- the theme
# ============================== theme + tab list ==============================
w("# Noisestorm 1.1 skin: 7 tabs (OSC, ENV, FILTER, LFO, MATRIX, FX, MASTER), the")
w("# v3 mockups' geometry.  Layout y = mockup y + 86 (the plugin strip).  Per-layer colours")
w("# ride the when= -tripled widget copies via ink=/ink_dim=; knob names are static texts")
w("# above the rings (the framework draws values under them by its own convention).  MATRIX")
w("# splits into MATRIX | X/Y (the pad page), MASTER into MIXER | MASTER EQ -- one qlinks")
w("# line each, and ABOUT is gone (its three lines live on MASTER/MIXER above the pan knobs).")
w('theme_bg=0d0f12')
w('theme_panel=171a1f')
w('theme_line=171a1f')
w('theme_ink=f2f4f6')
w('theme_ink_dim=a8b0ba')
w('theme_ink_faint=6a7078')
w('theme_accent=9a66d4')
w('theme_accent_hi=d9c4ff')
w('theme_knob_face=171a1f')
w('theme_knob_ring=2a3138')
w('theme_knob_dot=9a66d4')
w('theme_lcd=0a0c0e')
w('theme_btn_text=0d0f12')
# the LAYER EDIT buttons take their layer's light ink as the fill (color= below), so their
# caption must be black, and they get the sheen the fixed-size buttons already had -- the 1.1
# note: "layer edit button text black, add sheen to the buttons".  The sheen's strength is the
# stylesheet's --sheen; art_css= loads vst/skin.css after default.css and raises it.
w('theme_btn_text_plain=000000')
w('art_css=skin.css')
w('theme_tile_on=2a3138')
w('theme_seg_active=2a3138')
w('theme_seg_inactive=171a1f')
w('theme_seg_active_tx=f2f4f6')
w('')

# ============================== [tab OSC] ==============================
set_scale(1.4)
w('[tab OSC]')
layer_selector()
for li in (1, 2, 3):
    pre = "" if li == 1 else f"l{li}_"
    q = LAY[li]
    readout(484, 208, 928, 54, pre + "wt_name", q, TCOL[li - 1])
    popup(1114, 208, 292, 52, "", pre + "ch", q)   # no "MIDI CH" caption any more
    frame(20, 252, 648, 214, "NOISE FOLDER")
    for i, lbl in enumerate(["FOLD L", "FOLD R", "SYM L", "SYM R"]):
        key = ["fold_l", "fold_r", "sym_l", "sym_r"][i]
        knob(112 + i * 152, 386, 44, lbl, pre + key, q, li - 1, fy=252)
    frame(672, 252, 608, 214, "NOISE STRETCHER")
    for i, lbl in enumerate(["STR L", "STR R", "SYM L", "SYM R"]):
        key = ["str_l", "str_r", "ssym_l", "ssym_r"][i]
        knob(764 + i * 148, 386, 44, lbl, pre + key, q, li - 1, fy=252)
    frame(20, 491, 648, 222, "OSCILLATORS")
    # the quartet (the 1.0 round-2 note): NOISETABLE + POSITION + MONO + PORTAMENTO (moved
    # here from PLAY), their touch boxes centred on the frame's middle (x 344).  130 + 130 +
    # 120 + 130 wide with 20 px between = 570 px from 59 to 629, so the frame margins read
    # 39 px on both sides; all four ride cy 616 so the rings, the pill and the value lines
    # line up (the pill's own name sits 34 px under it, clear of the knobs' value text).
    knob(124, 616, 56, "NOISETABLE", pre + "wt_sel", q, li - 1, fy=491)
    knob(274, 616, 57, "POSITION", pre + "wt_pos", q, li - 1, fy=491)
    toggle(419, 616, "MONO", pre + "mono", q)
    knob(564, 616, 44, "PORTAMENTO", pre + "port", q, li - 1, fy=491)
    frame(672, 491, 608, 222, "LAYER EDIT")
    # INIT takes PORTAMENTO's old spot in this frame as a square (cx 800, cy 614), so it spans
    # 544..684.  COPY and PASTE stay at cx 1090 as a pair the same height as INIT: COPY's top is
    # 544 (its top edge lines up with INIT's) and PASTE's bottom is 684 (its bottom edge lines up
    # with INIT's), with 24 px of frame showing between the two of them -- the 1.1 note: "space
    # between Copy and Paste".  All three carry their layer's ink so they read as that layer's.
    button(800, 614, 140, 140, "INIT", pre + "init", q, color=INKS[li - 1][0])
    button(1090, 573, 280, 58, "COPY", pre + "copy", q, color=INKS[li - 1][0])
    button(1090, 655, 280, 58, "PASTE", pre + "paste", q, color=INKS[li - 1][0])
    w('')
w('qlinks "OSC" = wt_pos,wt_sel,fold_l,sym_l,fold_r,sym_r,str_l,ssym_l,str_r,ssym_r,port,ch,mono')
w('')

# ============================== [tab ENV] ==============================
set_scale(1.4)
w('[tab ENV]')
layer_selector()
ENV_TITLES = ["AMP ENVELOPE", "FILTER ENVELOPE", "ENV 3"]
for li in (1, 2, 3):
    pre = "" if li == 1 else f"l{li}_"
    q = LAY[li]
    for row, title in enumerate(ENV_TITLES):
        # rows at 174/354/534 (pitch 180, h 178): the extra height buys the knob name
        # its mockup-like gap above the ring (the 1.0 note) while the third row's touch
        # box stays on the 628 px screen (r=38: box bottom 534+100+76 = 724 layout).
        y = 174 + row * 180
        frame(20, y, 1250, 178, title)
        base = "e" if row == 0 else f"e{row + 1}"
        for i, lbl in enumerate(["ATTACK", "DECAY", "SUSTAIN", "RELEASE"]):
            knob(431 + i * 255, y + 100, 38, lbl, pre + f"{base}_{['att', 'dec', 'sus', 'rel'][i]}",
                 q, li - 1, fy=y)
    w('')
w('qlinks "AMP ENV" = e_att,e_dec,e_sus,e_rel')
w('qlinks "ENV 2" = e2_att,e2_dec,e2_sus,e2_rel')
w('qlinks "ENV 3" = e3_att,e3_dec,e3_sus,e3_rel')
w('')

# ============================== [tab FILTER] ==============================
# straight after AMP ENV (the 1.0 round-2 note: the filter belongs with the envelopes it is
# driven by), which renumbers every later tab's fnKeyIndex -- generated, so nothing else
# follows the old order (the CC map reads tabs[0], still OSC).
set_scale(1.4)
w('[tab FILTER]')
layer_selector()
for li in (1, 2, 3):
    pre = "" if li == 1 else f"l{li}_"
    q = LAY[li]
    for fi in range(2):
        x = 20 + fi * 636
        fw = 636 if fi == 0 else 624
        # frames start at 167 and run 283 tall (the 1.0 note: "wiggle room to make the
        # section barriers vertically larger"): +20 px gives the knob names their raised
        # position with room to spare (bottom 450, LAYER EQ still at 462).
        frame(x, 167, fw, 283, f"FILTER {fi + 1}")
        # cy=y+68 would match the mockup's field (TUI 139), but then the label ABOVE the box
        # (box_top-15) lands on the frame title (ink 111..124) -- the framework draws popup labels
        # above the box, the mockup draws them inside it. y+80 puts the label at 128..144, 4 px
        # clear of the title, and the box below the frame rule instead of across it.
        popup(x + 174, 262, 300, 50, "TYPE", pre + ("flt_mode" if fi == 0 else "flt_mode2"), q)
        # CUTOFF at cy=309 (mockup circle-fit y=223 + 86): at 286 the frame rule struck through
        # its name label (ink 127..138 on the rule at 132.5); at 309 the label clears the rule by
        # 15 px and the knob lands on the mockup's measured centre.
        knob(x + 484, 309, 57, "CUTOFF", pre + ("flt_cut" if fi == 0 else "flt_cut2"), q, li - 1, fy=167)
        # RESONANCE + ENV 2 AMT at cy=368 (round-2 note: "within the filter boundary lines"):
        # at 397/390 their touch boxes ran to 474/460 -- past the frame bottom (450); at 368
        # the boxes bottom at 445/438 and the value text at ~437/430, all inside the frame.
        knob(x + 117, 368, 37, "RESONANCE", pre + ("flt_res" if fi == 0 else "flt_res2"), q, li - 1, fy=167)
        knob(x + 283, 368, 30, "ENV 2 AMT", pre + "env2_amt", q, li - 1, fy=167)
    frame(20, 462, 1250, 252, "LAYER EQ")
    for i, lbl in enumerate(["LO FREQ", "LO GAIN", "MID FREQ", "MID GAIN", "MID Q", "HI FREQ", "HI GAIN"]):
        key = ["eq_lo_f", "eq_lo_g", "eq_mid_f", "eq_mid_g", "eq_mid_q", "eq_hi_f", "eq_hi_g"][i]
        knob(122 + i * 166, 615, 45, lbl, pre + key, q, li - 1, fy=462)
    w('')
w('qlinks "FILTER" = flt_cut,flt_res,flt_mode,flt_cut2,flt_res2,flt_mode2,env2_amt')
w('qlinks "LAYER EQ" = eq_lo_f,eq_lo_g,eq_mid_f,eq_mid_g,eq_mid_q,eq_hi_f,eq_hi_g')
w('')

# ============================== [tab LFO] ==============================
set_scale(1.4)
w('[tab LFO]')
layer_selector()
for li in (1, 2, 3):
    pre = "" if li == 1 else f"l{li}_"
    q = LAY[li]
    for i in range(4):
        col, row = i % 2, i // 2
        x = 20 + col * 636
        y = 182 + row * 272
        fw = 636 if col == 0 else 624
        b = f"lfo{i + 1}_"
        frame(x, y, fw, 252, f"LFO {i + 1}")
        # Four knobs centred in the span between the frame's left edge and the SHAPE/SYNC
        # DIV fields (x .. x+425, 425 px): 4 x 92 px boxes with 18 px between = 422 px from
        # x+2, so the rightmost box ends at x+423, 2 px clear of the popup on its right.
        # bw=92 (the ring is only 76 wide) is what buys the room for the new DELAY knob.
        knob(x + 47, y + 120, 33, "RATE", bw=92, key=pre + b + "rate", when=q, ink=li - 1, fy=y)
        knob(x + 157, y + 120, 33, "DEPTH", bw=92, key=pre + b + "depth", when=q, ink=li - 1, fy=y)
        knob(x + 267, y + 120, 33, "OFFSET", bw=92, key=pre + b + "offset", when=q, ink=li - 1, fy=y)
        knob(x + 377, y + 120, 33, "DELAY", bw=92, key=pre + b + "delay", when=q, ink=li - 1, fy=y)
        popup(x + 519, y + 81, 188, 40, "SHAPE", pre + b + "shape", q)
        popup(x + 519, y + 137, 188, 40, "SYNC DIV", pre + b + "div", q)
        # toggles at y+212 (not +229): their 58 px box (pill + name below) reached y+269, past the
        # 252 px frame and 9 px past the screen on row 2 (skin_check EDGE). y+212 bottoms the name
        # exactly on the frame line (y+252) with 8 px of screen margin, and clears the knob value
        # text above (knob box ends y+191, toggle box starts y+194).
        toggle(x + 122, y + 212, "SYNC", pre + b + "sync", q, bw=180)
        toggle(x + 311, y + 212, "RETRIG", pre + b + "retrig", q, bw=160)
    w('')
for i in range(1, 5):
    w(f'qlinks "LFO {i}" = lfo{i}_rate,lfo{i}_depth,lfo{i}_offset,lfo{i}_delay,lfo{i}_shape,'
      f'lfo{i}_sync,lfo{i}_retrig,lfo{i}_div')
w('')

# ============================== [tab MATRIX] ==============================
set_scale(1.0)   # MATRIX fonts already read correctly -- keep at 1.0
w('[tab MATRIX]')
# Two Q-Link sub-pages: MATRIX (the 8 slots, per layer) and X/Y (the master pad).  Every
# widget here therefore carries banks= naming its own page -- without it all three pages of
# the tab draw everything, and the pad would sit on top of the matrix.  The layer selector is
# gated to MATRIX alone: the pad is master, not per-layer, and its page needs the top band.
MB, XY = "MATRIX", "X/Y"
layer_selector(banks=MB)
# The 68-option DST dropdown is a prev/next stepper -- one field and two arrow tap-zones
# instead of a field, a panel and 68 option buttons (those were 1632 of this page's 1927
# components: the 1.0 note, "the Matrix page takes entirely too long to load").  The frames
# are 306x250 on rows 186/452 (pitch 266) so the 290 px stepper fits under the AMT knob with
# its "DST" caption in the gap between the knob's value line and the field's top edge.
# Measured on the built skin: 319 components / 149 KB for the whole page.
for li in (1, 2, 3):
    pre = "" if li == 1 else f"l{li}_"
    q = LAY[li]
    ix, dim = INKS[li - 1]
    for s in range(8):
        c, r = s % 4, s // 4
        x = 22 + c * 314
        y = 186 + r * 266
        frame(x, y, 306, 250, "", banks=MB)
        # the slot number carries this tab's per-layer ink (the 1.0 note: colours never
        # changed here) -- baked into each layer's mode image like every other tab's labels
        text(x + 26, y + 20, str(s + 1), ink=ix, when=q, size=1.1, banks=MB)
        # AMT knob: no name label (the mockup shows only the ring + value underneath)
        knob(x + 64, y + 90, 36, "AMT", pre + f"mxa{s + 1}", q, li - 1, bw=104,
             label_text=False, banks=MB)
        # cols=2 on SRC: the 7-option single-column list is 304 px tall -- 2 columns is 178,
        # fits below every field (row 0 opens at layout 268, row 1 at 534, both clear of the
        # layer selector whose segments carry no visibility handles); splits naturally
        # LFO 1-4 | ENV 1-3, then X and Y.
        popup(x + 214, y + 56, 150, 44, "SRC", pre + f"mxs{s + 1}", q, cols=2, banks=MB)
        # the stepper's text box is w - 2*h - 22 = 180 px wide at 26 px, enough for every
        # <=10-char DSTS label; its arrows bind mxdN_prev / mxdN_next (gen_params.py).
        stepper(x + 153, y + 214, 290, 44, "DST", pre + f"mxd{s + 1}", q, banks=MB)
    w('')
w('qlinks "MATRIX" = mxa1,mxa2,mxa3,mxa4,mxa5,mxa6,mxa7,mxa8')
w('')

# --- the X/Y sub-page (1.1 round 2: moved here from MASTER) -----------------------------
# The pad is a hardware overlay plane the plugin draws itself, so this page is deliberately
# almost empty: the two value readouts and RESET across the top, and the pad filling everything
# else.  xy_page.png (gen_xy_page) is a flat full-page backdrop with ONE job: it makes
# shadow_skin derive a full-page mode image for banks="X/Y", which is what vst/skin_post.py
# paints the pad's two 2x2 marker pixels into -- that is how the pad knows this page, and only
# this page, is on screen.  The knobs are gone: X and Y are read (and reset) up here.
#
# The readouts sit side by side, the pair centred, with XY_GAP between them -- "about two
# centimetres": the Force / MPC Live panel is 10.1" over 1280 px, so 58.8 px per cm and
# 2 cm = 118 px.  The band they occupy is page y 14..74; pad/layout.txt's rectangle starts
# below it (84) and runs to the page edges.
XW, XH, XY_GAP = 320, 60, 118
_xy0 = (W_PAGE - (2 * XW + XY_GAP)) // 2
w('art file=xy_page.png x=0 y=86 w=%d h=%d banks="%s"' % (W_PAGE, H_PAGE, XY))
readout(_xy0 + XW // 2, 130, XW, XH, "x", "", "d9c4ff", tsize=48, banks=XY)
# RESET: in the gap, at the readouts' height, black caption on the master strip's light violet
# (the LAYER EDIT buttons' treatment).  Momentary, so it is never saved in a patch.
button(_xy0 + XW + XY_GAP // 2, 130, 100, 48, "RESET", "xy_reset", "",
       color=INKS[3][0], banks=XY)
readout(_xy0 + XW + XY_GAP + XW // 2, 130, XW, XH, "y", "", "d9c4ff", tsize=48, banks=XY)
w('')
w('qlinks "X/Y" = x,y')
w('')

# ============================== [tab FX] ==============================
set_scale(1.4)
w('[tab FX]')
layer_selector()
for li in (1, 2, 3):
    pre = "" if li == 1 else f"l{li}_"
    q = LAY[li]
    ROW1 = [("DISTORTION", [("DRIVE", "dist_drive", 86), ("MIX", "dist_mix", 86)]),
            ("BITCRUSH", [("CRUSH", "crush", 86), ("MIX", "crush_mix", 86)]),
            ("RING MOD", [("FREQ", "ring", 86), ("MIX", "ring_mix", 86)]),
            ("PITCH", [("SHIFT", "fm", 86)]),
            ("COMB", [("FREQ", "comb", 86), ("MIX", "comb_mix", 86)])]
    for i, (title, kks) in enumerate(ROW1):
        x = 20 + i * 250
        frame(x, 225, 234, 206, title)
        for j, (lbl, key, bw_) in enumerate(kks):
            # x+56 / x+178 (was +62 / +150): two-knob sections had their rings 0-2 px
            # apart (the 1.0 note: "too close ... separate them a little"); 122 px pitch
            # gives a 34 px ring gap, boxes 13..99 and 135..221 inside the 234 px frame.
            # A one-knob section (PITCH: the shifter is a single bidirectional knob) centres.
            knob(x + (117 if len(kks) == 1 else 56 + j * 122), 332, 40, lbl, pre + key, q,
                 li - 1, bw=bw_, fy=225)
    frame(20, 454, 250, 258, "FREQSHIFT")
    # 100/205 (was 113/197): the rings had 1 px between them
    knob(100, 588, 37, "FREQ", pre + "shift", q, li - 1, bw=88, fy=454)
    knob(205, 589, 38, "LEVEL", pre + "shift_lvl", q, li - 1, bw=88, fy=454)
    frame(290, 454, 774, 258, "DELAY")
    # the pairs that belong together keep their 96 px pitch (TIME L/R, FB L/R) and the three
    # joins between them open up by 16 px each: 340, then 452/548, 660/756, 868 -- boxes
    # 80 wide with 32/16/32/16/32 px between them, all inside the 290..1064 frame.
    DELAY_X = [340, 452, 548, 660, 756, 868]
    for cx_, (lbl, key) in zip(DELAY_X, [("DETUNE", "d_detune"), ("TIME L", "d_l"),
                                         ("TIME R", "d_r"), ("FB L", "d_l_fb"),
                                         ("FB R", "d_r_fb"), ("MIX", "d_mix")]):
        knob(cx_, 595, 37, lbl, pre + key, q, li - 1, bw=80, fy=454)
    # closer together (the 1.0 round-2 note), and bw=70 so both fit right of the DELAY row's
    # MIX: boxes 905..975 and 975..1045 (no overlap), pills 913..966 and 983..1036.
    toggle(940, 510, "SYNC L", pre + "d_sync_l", q, bw=70)
    toggle(1010, 510, "SYNC R", pre + "d_sync_r", q, bw=70)
    frame(1084, 454, 196, 258, "WIDEN")
    knob(1177, 595, 43, "SPREAD", pre + "width", q, li - 1, fy=454)
    w('')
w('qlinks "FX" = dist_drive,dist_mix,crush,crush_mix,ring,ring_mix,fm,comb,comb_mix,shift,shift_lvl')
w('qlinks "DELAY" = d_detune,d_l,d_r,d_l_fb,d_r_fb,d_mix,d_sync_l,d_sync_r,width')
w('')

# ============================== [tab MASTER] ==============================
set_scale(1.4)
w('[tab MASTER]')
# The MASTER tab has two Q-Link sub-pages -- the same mechanism the Noisestorm B matrix page
# used (one qlinks line each, so they show as entries in the tab row): MIXER and MASTER EQ
# keep the one screen they always shared.  Every widget therefore carries banks= naming the
# sub-page(s) it lives on: without it both pages draw everything.
MB = "MIXER|MASTER EQ"
CTR = " align=center"
# The mockup MASTER tab has no layer selector (all three layers are shown at once).
frame(20, 102, 808, 596, "MIXER", banks=MB)
frame(848, 102, 412, 596, "MASTER EQ", banks=MB)
# The ABOUT tab is gone (1.1 note); its three lines sit here instead, grouped tightly in the
# band between the MIXER frame's title rule (y+36.5 = 138) and the PAN row's labels (glyphs
# from 213): 152 / 178 / 196, centred on the MIXER frame, so they read as one block right
# above the pan knobs.  "by" and the studio name are one line now to buy the room.
text(424, 152, "NOISESTORM (V%s)" % VERSION, ink="d9c4ff", size=2.0, banks=MB,
     ext=CTR + " weight=700")
text(424, 178, "by Dream Static Sounds", ink="a8b0ba", size=1.4, banks=MB, ext=CTR)
text(424, 196, "www.patreon.com/dreamstatic", ink="9a66d4", size=1.3, banks=MB, ext=CTR)
# the mixer's A/B switch, in the blank span between the master channel and layer 1's column
# (skin_check measured the master PAN box ending at x 209 and layer 1's starting at x 323):
# bw=100 at cx 266 sits at 216..316, under the PAN row and above the MASTER / LAYER n names.
toggle(266, 300, "OLD MIX", "mix_old", "", bw=100, banks=MB)
# STORM: the limiter-character fader in the gap between the MASTER column (cx 144) and
# LAYER 1 (cx 400) on the LEVEL row; gray strip like the master's, label on the row's
# text line like the other faders.
slider_v(272, 554, 70, 230, "STORM", "lim_sat", "", ns=0,
         strip="faders/fader_master.png", frames=FADER_FRAMES, banks=MB)
text(272, 414, "STORM", banks=MB)
for li in (1, 2, 3):
    # left to right (the round-2 note): MASTER first at the left, a blank span, then the
    # three layer channels grouped at pitch 160 -- the frame is 808 px wide, so the old
    # 280 pitch cannot fit a fourth column after the master + gap.  Each fader's inside
    # colour comes from its own strip= filmstrip (see gen_faders): layers their colours,
    # master 303030.
    cx = (400, 560, 720)[li - 1]
    # label_text=False: knob() would bake a second "PAN" 2 px under this one; the mockup's label
    # sits at y=137 (layout 223), white like the other section labels.
    knob(cx, 296, 42, "PAN", f"mix_pan{li}", "", None, label_text=False, banks=MB)
    text(cx, 223, "PAN", banks=MB)
    # Slider at the mockup's measured track (y 353..590, 70 wide) -> layout cy 554, h 230.
    # ns=0: the mockup shows no LEVEL name under the fader (the Q-Link strip names it natively),
    # and without the 20 px name the touch box (bottom 617 TUI) clears the frame and the screen.
    slider_v(cx, 554, 70, 230, "LEVEL", f"mix_vol{li}", "", ns=0,
             strip="faders/fader_l%d.png" % li, frames=FADER_FRAMES, banks=MB)
    # size=31 was an em multiplier -> 310 px glyphs (the giant L1/L2/L3 covering the faders).
    text(cx, 414, f"LAYER {li}", banks=MB)
# the master strip (round-2 note): at the far left, before the blank span; both parameters
# are also mod-matrix destinations (DSTS M VOL / M PAN)
knob(144, 296, 42, "PAN", "master_pan", "", 3, label_text=False, banks=MB)
text(144, 223, "PAN", ink="d9c4ff", banks=MB)
slider_v(144, 554, 70, 230, "LEVEL", "master_vol", "", ns=0,
         strip="faders/fader_master.png", frames=FADER_FRAMES, banks=MB)
text(144, 414, "MASTER", ink="d9c4ff", banks=MB)
for i, (lbl, key) in enumerate([("HIGH FREQ", "meq_hi_freq"), ("HIGH GAIN", "meq_hi_gain"), ("HIGH Q", "meq_hi_q"),
                                ("EQ FREQ", "meq_mid_freq"), ("EQ GAIN", "meq_mid_gain"), ("EQ Q", "meq_mid_q"),
                                ("LOW FREQ", "meq_lo_freq"), ("LOW GAIN", "meq_lo_gain"), ("LOW Q", "meq_lo_q")]):
    r_, c_ = i // 3, i % 3
    # rows at the mockup's measured knob centres (y 167/335/503 -> layout 253/421/589, pitch 168);
    # the old 317+158r put the LOW row's touch box 1 px past the screen (skin_check EDGE).
    knob(1054 + (c_ - 1) * 148, 253 + r_ * 168, 44, lbl, key, "", None, banks=MB)
w('')

w('qlinks "MIXER" = mix_vol1,mix_pan1,mix_vol2,mix_pan2,mix_vol3,mix_pan3,master_vol,master_pan,mix_old,lim_sat')
w('qlinks "MASTER EQ" = meq_hi_freq,meq_hi_gain,meq_hi_q,meq_mid_freq,meq_mid_gain,meq_mid_q,meq_lo_freq,meq_lo_gain,meq_lo_q')
w('')

def read_pad_rect():
    """pad/layout.txt's `pad x y w h`: the pad's rectangle on the page, the one src/xyz_pad.c
    reads at startup.  Used here to bake the pad's own picture into the page artwork."""
    path = os.path.join(HERE, "pad", "layout.txt")
    for line in open(path, encoding="utf-8"):
        if line.strip().startswith("pad "):
            _, x, y, w_, h_ = line.split()
            return int(x), int(y), int(w_), int(h_)
    raise SystemExit("gen_layout: no `pad x y w h` line in %s" % path)


def gen_xy_page(grid):
    """Write vst/xy_page.png: the X/Y sub-page's backdrop -- the theme's panel plate, with the
    pad's own picture (gen_pad_grid's) baked in at pad/layout.txt's rectangle.  Its real job is
    to be a widget whose baked rect covers the WHOLE page: shadow_skin then derives a full-page
    mode image for the `banks="X/Y"` group, and vst/skin_post.py paints the X/Y pad's two 2x2
    marker pixels into that image (the pad finds its page by them, and they must be absent on
    MIXER / MASTER EQ).

    Baking the pad in is what stops the pad BLINKING while you drag (measured on the Live 3,
    1.1.0): every parameter we push makes MPC repaint its readouts, and MPC repaints by flipping
    to its other framebuffer -- 93<->94 every ~52 ms while dragging, 0/s at rest, 0 on a tap.
    Each flip is a legacy modeset, so our overlay plane is down for one frame, and that frame
    used to show THIS plate (0x17,0x1A,0x1F -- near black) where the pad should be: a hard
    black/white flash, 155/155 flips.  With the pad's own picture here, such a frame shows the
    pad itself; only the moving crosshair/dot, which only the plane draws, can flicker."""
    from PIL import Image
    p = os.path.join(HERE, "vst", "xy_page.png")
    im = Image.new("RGBA", (W_PAGE, H_PAGE), (0x17, 0x1A, 0x1F, 255))
    px, py, pw, ph = read_pad_rect()
    if px >= 0 and py >= 0 and px + pw <= W_PAGE and py + ph <= H_PAGE:
        im.paste(grid.convert("RGBA"), (px, py))
    im.save(p)


def gen_pad_grid():
    """Write pad/grid.png: the X/Y pad's picture, drawn at exactly the geometry src/xyz_pad.c
    maps touch through -- GRID_N/GRID_OX/GRID_OY/GRID_U and PAD_RGB are read out of that file,
    so the drawing and the touch->value mapping cannot drift apart.

    White plate, one hairline per unit, the +-5 lines (the pad's usable boundary) a shade
    darker and the X/Y axes through the centre in PAD_RGB: the Pseudo X/Y pad's own look, at
    Noisestorm's violet and at this build's geometry.  Drawn at 4x and downsampled so every
    line is antialiased."""
    import re as _re
    from PIL import Image, ImageDraw
    src_path = os.path.join(HERE, "src", "xyz_pad.c")
    src = open(src_path, encoding="utf-8").read()

    def const(pat, cast):
        m = _re.search(pat, src, _re.M)
        if not m:
            raise SystemExit("gen_layout: %r not found in %s" % (pat, src_path))
        return cast(m.group(1))

    n = const(r"^#define\s+GRID_N\s+(\d+)", int)
    ox = const(r"^#define\s+GRID_OX\s+([0-9.]+)", float)
    oy = const(r"^#define\s+GRID_OY\s+([0-9.]+)", float)
    u = const(r"^#define\s+GRID_U\s+([0-9.]+)", float)
    m = _re.search(r"^#define\s+PAD_RGB\s+(\d+),\s*(\d+),\s*(\d+)", src, _re.M)
    if not m:
        raise SystemExit("gen_layout: #define PAD_RGB not found in %s" % src_path)
    accent = tuple(int(g) for g in m.groups()) + (255,)

    ss = 4                                    # supersample, then downsample to antialias
    big = n * ss
    im = Image.new("RGBA", (big, big), (255, 255, 255, 255))
    dr = ImageDraw.Draw(im)

    def px(v):
        return v * ss

    for k in range(-5, 6):                    # the lattice, one line per unit
        if k in (-5, 5):
            continue                          # those two are the boundary, drawn below
        dr.line([(px(ox + k * u), 0), (px(ox + k * u), big)], fill=(224, 224, 224, 255),
                width=2 * ss)
        dr.line([(0, px(oy + k * u)), (big, px(oy + k * u))], fill=(224, 224, 224, 255),
                width=2 * ss)
    for k in (-5, 5):                         # +-5: where the value stops moving
        dr.line([(px(ox + k * u), 0), (px(ox + k * u), big)], fill=(117, 117, 117, 255),
                width=3 * ss)
        dr.line([(0, px(oy + k * u)), (big, px(oy + k * u))], fill=(117, 117, 117, 255),
                width=3 * ss)
    dr.line([(px(ox), 0), (px(ox), big)], fill=accent, width=5 * ss)
    dr.line([(0, px(oy)), (big, px(oy))], fill=accent, width=5 * ss)
    # at the pad's OWN final size, so the plugin loads it with no resampling of its own and the
    # page artwork pasted into xy_page.png is this very raster -- pixel for pixel the same pad
    _px, _py, pw, ph = read_pad_rect()
    im = im.resize((pw, ph), getattr(Image, "Resampling", Image).LANCZOS)
    out = os.path.join(HERE, "pad", "grid.png")
    os.makedirs(os.path.dirname(out), exist_ok=True)
    im.save(out)
    return im


def gen_tile():
    """Write vst/art/tile.png: Noisestorm's Instruments-browser tile -- the 270x110 picture
    Sounds > INSTRUMENTS draws as the plugin's button.  vst.json's "tile" points at it, and
    gen_vst then copies it to <skin>/Plugin Skins/browser_images/soundsmode.png AND ships a
    Default preset next to it (without one, tapping the button does nothing).  One file serves
    every device: the skin folder is packaged into both zips.

    What is needed is only what the MPC ESQ-1's tile shows -- the name baked in, inside a card
    -- so the design here is Noisestorm's own: static in the skin's violet/gray/black.
    Seeded, so a rebuild does not change a byte of it."""
    import random
    from PIL import Image, ImageDraw, ImageFont
    tw, th = 270, 110            # xpl.TILE_W / TILE_H: write_tile() refuses anything else
    rnd = random.Random(0x4E5354)          # "NST": the static has to be the same every build
    buf = bytearray()
    for _ in range(tw * th):
        s = int(255.0 * rnd.random() ** 5)   # dark-biased: the card has to read before the snow
        if rnd.random() < 0.45:              # neutral gray flecks
            buf += bytes((s, s, s))
        else:                                # violet-tinted flecks: theme_accent 9a66d4
            buf += bytes((s * 154 // 212, s * 102 // 212, s))
    im = Image.frombytes("RGB", (tw, th), bytes(buf))
    dr = ImageDraw.Draw(im, "RGBA")
    m = 10                                   # static shows all round the card
    dr.rounded_rectangle((m, m, tw - m, th - m), radius=10, fill=(13, 15, 18, 214),
                         outline=(154, 102, 212, 255), width=2)     # theme_bg + theme_accent
    fonts = os.path.join(HERE, "third_party", "mpc-vst-plugins", "tools", "html_art", "fonts")
    bold = ImageFont.truetype(os.path.join(fonts, "TitilliumWeb-Bold.ttf"), 34)
    semi = ImageFont.truetype(os.path.join(fonts, "TitilliumWeb-SemiBold.ttf"), 15)
    dr.text((tw // 2, 44), "NOISESTORM", font=bold, fill=(217, 196, 255, 255), anchor="mm")
    dr.text((tw // 2, 78), "3-LAYER NOISE SYNTHESIZER", font=semi, fill=(168, 176, 186, 255),
            anchor="mm")
    out = os.path.join(HERE, "vst", "art", "tile.png")
    os.makedirs(os.path.dirname(out), exist_ok=True)
    im.save(out)


gen_faders()    # the mixer's per-channel fader strips (vst/faders/*.png)
_GRID = gen_pad_grid()  # the X/Y pad's picture, at src/xyz_pad.c's own geometry (pad/grid.png)
gen_xy_page(_GRID)  # the X/Y sub-page's backdrop, with that pad picture baked into it
gen_tile()      # the Sounds > INSTRUMENTS button (vst/art/tile.png)

with open(OUT, "w") as f:
    f.write("\n".join(x for x in L if x is not None) + "\n")
print(f"{OUT}: {len(L)} lines")
