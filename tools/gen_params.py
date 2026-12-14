#!/usr/bin/env python3
"""Write vst/params.json: Noisestorm, the 3-part multitimbral parameter set.

    python3 tools/gen_params.py

params.lock (vst/params.lock) is append-only: gen_vst.py extends it for new keys and fails
the build if an existing key changes index, because saved projects, automation and Q-Link
maps bind parameters by index.  So this file only ever APPENDS - never insert or reorder.
Then build the skin/params.h:
    python3 third_party/mpc-vst-plugins/tools/gen_vst.py vst/vst.json

wt_pos stays the very first parameter: tools/host_test.c anchors its regression checks
on parameter 0. Layer 1 keeps Noisetables v1-v2's bare keys where shapes match so old
chunks map cleanly (restore_state()'s legacy_key() reads the older names back); the
layout's when= pages ride the shared "layer" option parameter.
"""
import json
import os

HERE = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUT = os.path.join(HERE, "vst", "params.json")

LAYERS = [("", " (L1)"), ("l2_", " (L2)"), ("l3_", " (L3)")]

SHAPES = ["Sine", "Saw Up", "Saw Down", "Square", "Triangle", "S&H", "Noise"]
# the LFO SYNC DIV options lead with the bar divisions (1.0 user note); the delay's synced
# knob uses the same physical grid (src/engine.c DIV_BEATS/DIV_OPT keeps them in step)
DIVS = ["16 Bars", "8 Bars", "4 Bars", "2 Bars",
        "1/1", "1/2", "1/4", "1/8", "1/16", "1/32",
        "1/4T", "1/8T", "1/16T", "1/2.", "1/4.", "1/8.", "1/16."]
MODES = ["LP", "HP", "BP", "Notch", "Ladder"]
# Ch 1..16 first, "Omni" LAST, exactly v2's trick: the host test's popup pick therefore
# leaves layer 1 on Omni, so the "note 60 -> rms" check measures the shipped default sound.
CHANNELS = ["Ch %d" % (i + 1) for i in range(16)] + ["Omni"]
# X and Y (the master X/Y pad, 1.1) are APPENDED: mxsN saves its source as an integer index in
# the chunk, so every index 0..6 keeps its meaning and 1.0.0 patches load unchanged.  Never
# insert or reorder here for the same reason params.lock is append-only.
SRCS = ["LFO 1", "LFO 2", "LFO 3", "LFO 4", "ENV 1", "ENV 2", "ENV 3", "X", "Y"]
# The mod matrix's destinations: every continuous layer parameter (68).  Order IS the
# engine's switch order -- src/engine.c's NDST / DST_BLK0 / voice_mod cases must match
# this list index for index.  Option-valued params (filter mode, LFO shape/sync/div,
# table select, MIDI ch, delay sync) are left out: a bipolar source can't pick an option.
# Labels stay <= 10 chars: the MATRIX page draws them into 88 px popup cells (cw=88).
# M VOL / M PAN are the master strip (they ride the block-level path onto the master bus).
DSTS = ["NOISE POS", "FOLD L", "FOLD R", "STR L", "STR R",
        "SYM L", "SYM R", "ST SYM L", "ST SYM R",
        "ATTACK", "DECAY", "SUSTAIN", "RELEASE",
        "E2 ATTACK", "E2 DECAY", "E2 SUSTAIN", "E2 RELEASE",
        "E3 ATTACK", "E3 DECAY", "E3 SUSTAIN", "E3 RELEASE",
        "CUTOFF", "RESONANCE", "CUTOFF 2", "RES 2", "ENV 2 AMT",
        "EQ LO F", "EQ LO G", "EQ MID F", "EQ MID G", "EQ MID Q", "EQ HI F", "EQ HI G",
        "L1 RATE", "L1 DEPTH", "L1 OFFSET",
        "L2 RATE", "L2 DEPTH", "L2 OFFSET",
        "L3 RATE", "L3 DEPTH", "L3 OFFSET",
        "L4 RATE", "L4 DEPTH", "L4 OFFSET",
        "DIST DRIVE", "DIST TONE", "CRUSH", "CRUSH MIX", "RING MOD", "RING MIX",
        "P SHIFT", "PSH MIX", "COMB", "COMB MIX", "FREQSHIFT", "SHIFT LVL",
        "DLY DETUNE", "DLY L", "DLY R", "DLY L FB", "DLY R FB", "DLY WET",
        "WIDTH", "LEVEL", "PAN",
        "M VOL", "M PAN"]
NSLOT = 8

params = []


def add(key, name, **kw):
    p = {"key": key, "name": name}
    p.update(kw)
    params.append(p)


def num(key, name, default, sfx="", dyn=True, lo=0, hi=100):
    add(key, name + sfx, min=lo, max=hi, default=default, display="int",
        **({"dynamic_display": True} if dyn else {}))


for pre, sfx in LAYERS:
    # --- NOISETABLE / noiseshaping (per side): index 0 == the host test's anchor --|
    num(pre + "wt_pos", "NOISE POS", 0, sfx)
    num(pre + "wt_sel", "NOISETABLE", 0, sfx)
    add(pre + "wt_name", "NOISE" + sfx, display="string")
    num(pre + "fold_l", "FOLD L", 0, sfx)
    num(pre + "sym_l", "SYMMETRY L", 0, sfx, lo=-100, hi=100)
    num(pre + "fold_r", "FOLD R", 0, sfx)
    num(pre + "sym_r", "SYMMETRY R", 0, sfx, lo=-100, hi=100)
    num(pre + "str_l", "STR L", 50, sfx)
    num(pre + "ssym_l", "STRETCH SYM L", 0, sfx, lo=-100, hi=100)
    num(pre + "str_r", "STR R", 50, sfx)
    num(pre + "ssym_r", "STRETCH SYM R", 0, sfx, lo=-100, hi=100)
    num(pre + "port", "PORTAMENTO", 0, sfx)
    # --- the three envelopes (per voice: amp, filter, spare) ---------------------|
    num(pre + "e_att", "AMP ATTACK", 5, sfx)
    num(pre + "e_dec", "AMP DECAY", 40, sfx)
    num(pre + "e_sus", "AMP SUSTAIN", 100, sfx)
    num(pre + "e_rel", "AMP RELEASE", 40, sfx)
    num(pre + "e2_att", "ENV 2 ATTACK", 10, sfx)
    num(pre + "e2_dec", "ENV 2 DECAY", 50, sfx)
    num(pre + "e2_sus", "ENV 2 SUSTAIN", 0, sfx)
    num(pre + "e2_rel", "ENV 2 RELEASE", 50, sfx)
    num(pre + "e3_att", "ENV 3 ATTACK", 10, sfx)
    num(pre + "e3_dec", "ENV 3 DECAY", 40, sfx)
    num(pre + "e3_sus", "ENV 3 SUSTAIN", 0, sfx)
    num(pre + "e3_rel", "ENV 3 RELEASE", 40, sfx)
    # --- the two filters + the env-two amount into both cutoffs ------------------|
    add(pre + "flt_mode", "FILTER MODE" + sfx, options=MODES, default="LP")
    num(pre + "flt_cut", "CUTOFF", 100, sfx)
    num(pre + "flt_res", "RESONANCE", 0, sfx)
    add(pre + "flt_mode2", "FILTER 2 MODE" + sfx, options=MODES, default="LP")
    num(pre + "flt_cut2", "CUTOFF 2", 100, sfx)
    num(pre + "flt_res2", "RES 2", 0, sfx)
    num(pre + "env2_amt", "ENV 2 AMT", 0, sfx, lo=-100, hi=100)
    # --- the layer's three-band EQ (filters filtered: the FILTER tab's EQ section)|
    num(pre + "eq_lo_f", "EQ LOW FREQ", 27, sfx)          # 40 * 300^(27/127) ~ 052 Hz
    num(pre + "eq_lo_g", "EQ LOW GAIN", 0, sfx, lo=-63, hi=63)
    num(pre + "eq_mid_f", "EQ FREQ", 64, sfx)
    num(pre + "eq_mid_g", "EQ GAIN", 0, sfx, lo=-63, hi=63)
    num(pre + "eq_mid_q", "EQ Q", 64, sfx)
    num(pre + "eq_hi_f", "EQ HIGH FREQ", 80, sfx)
    num(pre + "eq_hi_g", "EQ HIGH GAIN", 0, sfx, lo=-63, hi=63)
    add(pre + "ch", "MIDI CH" + sfx, options=CHANNELS, default="Omni")
    add(pre + "init", "INIT" + sfx, min=0, max=1, default=0, display="int", momentary=True)
    # --- 4 LFOs per layer: rate, depth, offset, delay, shape, sync, retrig, division -|
    for i in range(1, 5):
        b = "lfo%d_" % i
        num(pre + b + "rate", "LFO %d Rate" % i, 50, sfx)
        num(pre + b + "depth", "LFO %d Depth" % i, 100, sfx)   # 100: the shipped LFOs are live
        num(pre + b + "offset", "LFO %d Offset" % i, 0, sfx, lo=-100, hi=100)
        add(pre + b + "shape", "LFO %d Shape" % i, options=SHAPES, default="Sine")
        # SYNC / RETRIG / MONO are named without their LFO number or layer: MPC draws the
        # PARAMETER's name under a switch's pill (not the layout's label), and the 1.1 note was
        # "these switches should just read Sync / Retrig / Mono".  The Q-Link page and the page
        # selector already say which LFO and which layer is in front.
        add(pre + b + "sync", "Sync", min=0, max=1, default=0, display="int")
        add(pre + b + "retrig", "Retrig", min=0, max=1, default=1, display="int")
        add(pre + b + "div", "LFO %d Div" % i, options=DIVS, default="1/4")
    # --- the mod matrix: 8 routing slots (source / destination / bipolar amount) ------|
    for s in range(1, NSLOT + 1):
        add(pre + "mxs%d" % s, "SRC %d" % s + sfx, options=SRCS, default="LFO 1")
        add(pre + "mxd%d" % s, "DST %d" % s + sfx, options=DSTS, default="NOISE POS")
        add(pre + "mxa%d" % s, "SLOT %d AMT" % s + sfx, min=-100, max=100,
            default=0, display="int")
    # --- the per-layer FX chain (Synthdrums' engines, 1.1.0 parameter ranges) ----|
    add(pre + "dist_drive", "DIST DRIVE" + sfx, min=0, max=127, default=0, display="int")
    add(pre + "dist_tone", "DIST TONE" + sfx, min=0, max=127, default=127, display="int",
        dynamic_display=True)   # 127 == the tone stage skipped exactly (hidden param)
    add(pre + "crush", "CRUSH" + sfx, min=0, max=127, default=0, display="int", dynamic_display=True)
    add(pre + "crush_mix", "CRUSH MIX" + sfx, min=0, max=127, default=127, display="int")
    add(pre + "ring", "RING MOD" + sfx, min=0, max=127, default=0, display="int", dynamic_display=True)
    add(pre + "ring_mix", "RING MIX" + sfx, min=0, max=127, default=0, display="int")
    # fm / fm_mix are the PITCH SHIFTER now -- the keys stay because params.lock is
    # append-only.  fm is the knob itself (-24..+24 semitones, bidirectional); fm_mix is its
    # dry/wet, full by default and modulatable as "PSH MIX", with no knob of its own.
    add(pre + "fm", "P SHIFT" + sfx, min=-24, max=24, default=0, display="int",
        dynamic_display=True)
    add(pre + "fm_mix", "PSH MIX" + sfx, min=0, max=127, default=127, display="int")
    add(pre + "comb", "COMB" + sfx, min=0, max=127, default=0, display="int", dynamic_display=True)
    add(pre + "comb_mix", "COMB MIX" + sfx, min=0, max=127, default=0, display="int")
    add(pre + "shift", "FREQSHIFT" + sfx, min=-100, max=100, default=0, display="int",
        dynamic_display=True)
    add(pre + "shift_lvl", "SHIFT LVL" + sfx, min=0, max=127, default=0, display="int")
    add(pre + "d_detune", "DELAY DETUNE" + sfx, min=0, max=127, default=64, display="int",
        dynamic_display=True)
    add(pre + "d_l", "DELAY L" + sfx, min=0, max=127, default=64, display="int",
        dynamic_display=True)
    add(pre + "d_r", "DELAY R" + sfx, min=0, max=127, default=64, display="int",
        dynamic_display=True)
    add(pre + "d_l_fb", "DELAY L FB" + sfx, min=0, max=127, default=64, display="int")
    add(pre + "d_r_fb", "DELAY R FB" + sfx, min=0, max=127, default=64, display="int")
    add(pre + "d_mix", "DELAY WET" + sfx, min=0, max=127, default=0, display="int")
    # no " (L1)" suffix on these two: MPC draws a switch's own parameter name under the pill,
    # and the layer is already obvious from the page selector (the 1.0 round-2 note)
    add(pre + "d_sync_l", "SYNC L", min=0, max=1, default=0, display="int")
    add(pre + "d_sync_r", "SYNC R", min=0, max=1, default=0, display="int")
    add(pre + "width", "WIDTH" + sfx, min=0, max=127, default=0, display="int")

# --- the tabs' shared Layer 1/2/3 page selector (when= in the layout) ------------|
add("layer", "Layer", options=["Layer 1", "Layer 2", "Layer 3"], default="Layer 1")

# --- MASTER: the mixer (one slider + one pan per layer) and the master EQ --------|
for i, dflt in enumerate((80, 0, 0), start=1):
    num("mix_vol%d" % i, "MIX VOL %d" % i, dflt)          # % of the 1.4x mixer gain
for i in range(1, 4):
    num("mix_pan%d" % i, "MIX PAN %d" % i, 0, lo=-100, hi=100)   # equal power, 0 = centre
num("meq_hi_freq", "MASTER HIGH FREQ", 64)                # Synthdrums' 0..127 log law
num("meq_hi_gain", "MASTER HIGH GAIN", 0, lo=-63, hi=63)
num("meq_hi_q", "MASTER HIGH Q", 64)
num("meq_mid_freq", "MASTER EQ FREQ", 64)
num("meq_mid_gain", "MASTER EQ GAIN", 0, lo=-63, hi=63)
num("meq_mid_q", "MASTER EQ Q", 64)
num("meq_lo_freq", "MASTER LOW FREQ", 64)
num("meq_lo_gain", "MASTER LOW GAIN", 0, lo=-63, hi=63)
num("meq_lo_q", "MASTER LOW Q", 64)

# the master strip (1.0 user note): a volume fader + pan knob in the MIXER section,
# left of layer 3's fader; both are also mod-matrix destinations (DSTS M VOL / M PAN)
num("master_vol", "MASTER VOL", 100)
num("master_pan", "MASTER PAN", 0, lo=-100, hi=100)

# --- appended at the very end (params.lock is append-only): the 1.0 round-2 controls -----
# mono/copy/paste ride the OSCILLATORS and PLAY frames (tools/gen_layout.py); the mxdN
# prev/next pair is the MATRIX page's DST stepper: a momentary nudge of the
# destination list by index, wrapping both ways.  The wrapper never sends a step_of key to
# the DSP (tools/gen_vst.py), so these add no engine state -- only `mono` is a real param.
# The steppers carry "debounce_ms": 0: since the wrapper's 2026-11-29 debounce a momentary
# param drops a second press within 250 ms, which would throttle stepping a list down to 4
# a second -- and the shared host test presses one button twice in a row on purpose (the
# upstream step buttons set 0 for the same reason, docs/NOTES.md).  copy/paste/init keep
# the default: there the guard stops one tap acting twice.
for pre, sfx in LAYERS:
    # MONO drops " (L1)": MPC draws the parameter's own name under the pill (the 1.1 note --
    # "the mono switches should just read Mono"); the layer selector says which layer.
    add(pre + "mono", "Mono", min=0, max=1, default=0, display="int")
    add(pre + "copy", "COPY" + sfx, min=0, max=1, default=0, display="int", momentary=True)
    add(pre + "paste", "PASTE" + sfx, min=0, max=1, default=0, display="int", momentary=True)
    for s in range(1, NSLOT + 1):
        add(pre + "mxd%d_prev" % s, "DST %d Prev" % s + sfx, min=0, max=1, default=0,
            display="int", momentary=True, step_of=pre + "mxd%d" % s, step_delta=-1,
            debounce_ms=0)
        add(pre + "mxd%d_next" % s, "DST %d Next" % s + sfx, min=0, max=1, default=0,
            display="int", momentary=True, step_of=pre + "mxd%d" % s, step_delta=1,
            debounce_ms=0)

# --- appended after EVERYTHING else (params.lock is append-only): the FX tab's distortion
# mix, and the LFO DELAY -- how long after a note the LFO fades in.  Their own loop, not the
# one above, so no earlier key moves. ---
for pre, sfx in LAYERS:
    add(pre + "dist_mix", "DIST MIX" + sfx, min=0, max=127, default=127, display="int")
    for i in range(1, 5):
        add(pre + "lfo%d_delay" % i, "LFO %d Delay" % i + sfx, min=0, max=100, default=0,
            display="int", dynamic_display=True)

# --- appended after EVERYTHING else (params.lock is append-only): the 1.1 controls ----------
# x / y are the master X/Y pad's coordinates in the Pseudo X/Y pad's own units (-5..+5, the range
# pad/grid.png is drawn for: its outer gridlines are exactly +-5).  They are continuous, not
# "display":"int" -- the pad lands anywhere, and effGetParamDisplay then shows one decimal.
# Both are also mod-matrix SOURCES in every layer (SRCS above).  mix_old is the mixer's A/B
# switch: off = the 1.1 algorithm (per-layer limiting + headroom), on = the 1.0.0 one.
add("x", "X", min=-5, max=5, default=0)
add("y", "Y", min=-5, max=5, default=0)
add("mix_old", "Old Mix", min=0, max=1, default=0, display="int")
# the X/Y page's RESET button: momentary like INIT/COPY/PASTE, so it never lands in a saved
# patch -- the engine just zeroes x and y (and reports them) when it arrives.
add("xy_reset", "XY Reset", min=0, max=1, default=0, display="int", momentary=True)

# --- appended after EVERYTHING else (params.lock is append-only): the NOISE FILE readouts ----
# The original's three filename readouts are text parameters (display="string").  The SDK has
# no string parameter -- a skin readout shows its parameter's VALUE TEXT, and there is no
# string value -- so the port bound them to Invalid and they showed nothing.  These are
# numeric carriers for the same three layers: the adapter's formatValue() returns wave/wave2/
# wave3 (the loaded table's file name) for them, so the readouts can show it after all.
# Appended so no earlier index moves: every preset written before this still loads.
for pre, sfx in LAYERS:
    add(pre + "wt_file", "NOISE FILE" + sfx, min=0, max=1, default=0, display="int")

# --- appended after EVERYTHING else (params.lock is append-only): STORM -------------------
# The Mixer's limiter-character knob: 0 = the 1.1.18+ peak-ride limiter (the shipped
# default; renders bit-identical), 127 = the pre-1.1.18 overdriven tanh limiter restored
# exactly (no ride, layer knee 0.55 / master ceiling 0.80).  Engine: lim_sat.
add("lim_sat", "STORM", min=0, max=127, default=0, display="int")

os.makedirs(os.path.dirname(OUT), exist_ok=True)
with open(OUT, "w") as f:
    json.dump({"name": "Noisestorm", "params": params}, f, indent=2)
    f.write("\n")
print("%s: %d params" % (OUT, len(params)))
