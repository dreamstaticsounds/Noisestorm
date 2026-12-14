# Noisestorm

A 3-part multitimbral raw-file noisetable synthesizer for the MPC's internal VST host, for both
Gen 1 and Gen 2 devices.

Drop any raw file into the plugin's `noisetables/` folder and play it as a noisetable (noise-
wavetable). The file bytes are interpreted as unsigned 8-bit PCM centred on 127.5, split into 
2048-sample frames, and the POSITION knob morphs between neighboring frames. Anything noisy 
(compressed audio, binary data, bitmaps...) becomes a gritty digital wavetable - a Noisestorm
-style sound source.

![alt text][logo]

[logo]: https://github.com/dreamstaticsounds/Noisestorm/blob/master/Screenshots/1.1.28/CAPTURE_20261128_172646.png "Noisestorm OSC Tab"

## Three layers and Three Layouts

The plugin is **3-part multitimbral**: three complete instruments in one, each with its own
noisetable, oscillator shaping, amp envelope, filter, 4 LFOs and mod matrix.

- **OSC** - the noisetable bank (Default bank or your raw file), FOLD and STRETCH with their
  per-side symmetry, then the OSCILLATORS quartet: **NOISETABLE**, **POSITION**, the **MONO**
  switch and **PORTAMENTO**; then the layer's MIDI channel **LAYER EDIT** holds the **INIT**
  button plus **COPY** and **PASTE**.
- **ENV** - three ADSR envelopes per layer: AMP, FILTER and ENV 3.
- **FILTER** - two analog-style filters per layer: CUTOFF and RESONANCE plus an LP / HP / BP /
  Notch / Ladder mode switch each (cutoff runs 20 Hz..20 kHz, log), ENV 2 AMT into both, and
  the layer's three-band EQ underneath.
- **LFO** - 4 LFOs per layer: **RATE, DEPTH, OFFSET and DELAY** in one row, a SHAPE dropdown
  (Sine, Saw Up, Saw Down, Square, Triangle, S&H, Noise), a SYNC switch with a division
  dropdown (16 Bars, 8 Bars, 4 Bars, 2 Bars, then 1/1 down to 1/32, triplets and dotted -
  tempo-synced from the host), and a RETRIG switch (on = each note starts the LFO at phase 0;
  off = free-running). DELAY is how long after a note the LFO stays silent before it fades in
  (0 = off, up to 2 s) and an OFFSET dial.
- **MATRIX** - an 8-slot mod matrix per layer: each slot picks a **source** (LFO 1-4, ENV 1-3,
  or the master pad's **X** / **Y**) and a **destination** - every continuous parameter of that
  layer (68: noise position, fold and stretch amounts and their symmetry, all three envelopes, 
  both filters + ENV 2 AMT, the EQ, the four LFOs' rate/depth/offset, the whole FX chain, the 
  delay, the mixer's LEVEL/PAN and the master strip's volume/pan) - plus a **bipolar** AMT knob 
  (-100..100: 0 = no effect, up = the source raises the parameter, down = it lowers it). Slots 
  without a source or amount are skipped, so the matrix costs nothing until it is patched. The 
  destination is a **stepper** (`DEST` with a `◀`/`▶` pair): tap a side, turn the Q-Link or the 
  data wheel to step through the list, press the data wheel or double-tap the field for MPC's 
  own knob overlay.
- **FX** - the per-layer chain: distortion (**DRIVE + MIX**, over a resonant stage whose peak
  sharpens as you drive it harder), bitcrush, ring mod, **pitch shifter** (one bidirectional 
  knob, -24..+24 semitones), comb, fre6qshift, the stereo delay (DETUNE / TIME L+R / FB L+R / 
  MIX with SYNC L and SYNC R) and a widener.
- **MASTER**:
  **MIXER**, the mixer left to right: the master strip's volume fader + pan, then the three 
  layer channels grouped (each with a pan knob + level fader, in their layer colours); and 
  **MASTER EQ**, the three-band master EQ.
- **X/Y** - a free X/Y touch pad that fills the page. The two value readouts sit side by side
  across the top with **RESET** between them; everything below is the pad. X and Y are ordinary 
  parameters (-5..+5), so they automate, take Q-Link and data-wheel moves, and are **mod-matrix 
  sources in every layer** alongside LFO 1-4 and ENV 1-3.

Tapping anything on screen outlines it, so you can always see what is selected.

Each layer has its own **MIDI channel** (Ch 1..Ch 16 or Omni), so one instance can be three
tracks' worth of sound: each layer ships on Omni (it always plays). 8 voices per layer (24 total).

The shipped Init patch is exactly v1's sound: layer 1's filter is bypassed while CUTOFF is at max
in LP or Ladder mode, and every matrix connection starts at 0 - so out of the box the default
bank plays unchanged (the LFOs now ship at 100% depth, but nothing is routed to them yet).

- **NOISETABLE knob**: position 0 is the built-in Default bank (a 16-frame sine-to-noise sweep -
  it sounds before any file is picked); 1..N are the raw files in the `noisetables/` folder,
  sorted by name. Turning past the last entry rescans the folder, so files copied in while MPC
  is running appear without a restart. Each layer picks its own file.
- **FOLD**: wavefolder on the oscillator (up to 8.00x gain, triangle fold; 0 = off).
- **STRETCH**: scales the read rate of the cycle, 0.25x at minimum, 1.00x at noon, 4.00x at
  maximum - the note pitch stays, the wavetable's content stretches around it.
- Files larger than 512 KB are truncated (256 frames) to keep memory bounded on the device.


## Installing

The package is one folder for both generations. On **MPC OS 3.10.1+**:

1. Unzip the release and copy the whole `Dream Static Sounds - VST - Noisestorm` folder into
   a `VST2 Plugins` folder at a drive root (internal, SD or USB).
2. On the MPC: **Preferences > Enhancements (Beta)** -- switch on *Enable Enhancements* and
   *External Plugin Support*.
3. Restart the MPC app (or replug the drive); the plugin appears in the plugin browser under
   **External Plugins**.

The folder also carries `plugin-meta.xml`, so the older `Synths` routes (the Open MPC
installer app / Plugin Manager on MPC OS 3.9.x and earlier) install the same folder -- see the
Open MPC install docs. The zip's `INSTALL.txt` has the manual steps and uninstalling.

Your own files go in `noisetables/` inside the plugin folder; updates keep them. The
**55-preset library ships in `<folder>/Presets/`**, and **Sounds > INSTRUMENTS** lists it
(`Plugin Skins/browser_images/soundsmode.png`, a 270x110 picture `tools/gen_layout.py` draws:
static in the skin's violet/gray/black with the name baked in - one file serves Gen 1 and
Gen 2), so a tap on the tile opens the preset page with the whole library. The same presets
are also **built into the plugin itself** and appear in the MPC's **PRESET menu** (built-in
programs, the route the vendor SDK recommends and MPC ESQ-1 uses) - load one straight from
the track's preset selector without browsing any files.

## Your noisetables

Put raw files in the plugin's `noisetables/` folder (next to the `.so`) - user data, internal
storage, USB drives, wherever the MPC app can read. The NOISETABLE knob lists them by name.
Good starting points: 8-bit PCM dumps, bitmaps/logo files (metallic formants), compressed audio
(bright aliased digital teeth), firmware blobs and log files (pure noise beds). Smaller files with
a lot of data can go a long way. See `noisetables/README.txt` in the release.

## Building

The one build is `build-sdk.sh` -- the Open MPC house method, with Akai's SDK vendored and
pinned as a submodule:

```
./build-sdk.sh test       # gen params + built-in programs -> SDK display patch -> build.py
                          # (native + arm32 + arm64) -> host_sim test (must PASS, 19/19)
./build-sdk.sh package    # the test run + the zip:
                          # sdk/plugins/Noisestorm/dist/noisestorm-<ver>-mpc.zip
```

The classic wrapper build (`./build.sh`, per-arch `Noisestorm-<ver>-mpc-*.zip`) was **retired
in the 1.1.3 consolidation** -- one flavor, one preset format. `./test.sh` remains as the
offline engine harness: x86 ASan/UBSan with real file loads, the mod-matrix probe, the preset
round-trip probe and the voice/FX probe (it regenerates `vst/params.json` and
`vst/layout.conf` first).

Never hand-edit the generated files (`vst/params.json`, `vst/layout.conf`, `vst/params.lock`,
`vst/build/*`): regenerate them with `tools/gen_params.py` and `tools/gen_layout.py`, which
`build-sdk.sh` and `test.sh` both do first. `vst/params.lock` is append-only - a new parameter
goes at the end of `tools/gen_params.py`, never in the middle.



## Converting old patches

`tools/patch_convert.py` is a standalone batch tool - not part of the plugin, Python 3 only:

```
python3 tools/patch_convert.py --dry-run ~/Presets          # what it thinks each file is
python3 tools/patch_convert.py --out ~/converted ~/Presets   # write the converted copies
```

It reads `.xpl` presets, bare FXBs and raw chunks, works out which build wrote each one from
its key set (back to **Noisetables 1.0.0**), and rewrites it as a complete 1.1.0 patch: the
pre-1.0 key names, Noisetables' flat names (`attack` -> `e_att`, `volume` -> the mixer fader),
Noisetables 2.0's `mx<layer><src><dest>` matrix -> today's 8 slots, its 13 sync divisions ->
today's 17, and the development builds' 15 matrix slots -> 8. Every value is clamped to
today's range and every key the current engine writes is filled in, so the output is exactly
what this version would have saved. Inputs are never modified.

It also **retargets the `.xpl`'s `<PLUGIN>` element**, which MPC uses to decide whether a
preset belongs to the plugin you have installed. Early 1.0.0 builds shipped as
`noisetables.so` and later ones as `noisestorm.so`, so an unconverted preset names a binary
that is not there any more and MPC refuses it with *"This state file is not for Noisestorm"*
whatever its state says. Each output gets `<PLUGIN file>` pointing at today's
`<vendor> - VST - <name>/<so>` (the install root is kept as found; `--install-dir` overrides
the whole path for presets that came from another device) and `version=` set to the version
the state was written as.

## License

Noisestorm's own source code is licensed under the **GNU General Public License v3.0
only** — see [`LICENSE`](LICENSE). It is distributed without any warranty, including any
implied warranty of merchantability or fitness for a particular purpose.

The complete source of any released binary is this repository at the tag of the same
version: every tag is listed under [tags](https://github.com/dreamstaticsounds/Noisestorm/tags)
(for example [`v1.1.29`](https://github.com/dreamstaticsounds/Noisestorm/tree/v1.1.29)),
and the build steps are under [Building](#building) above.

The example noisetables bundled in `Content/noisetables/` (the four `.WAV` files) are
original Dream Static Sounds audio, created for previous Dream Static Sounds MPC
expansions and released with them; they ship with this plugin and may be redistributed
with it.

Components that are not Noisestorm's own code keep their own licenses:
[`THIRD-PARTY.md`](THIRD-PARTY.md) names each one and says whether it ships in the
compiled plugin or lives only in the source tree.

Every release package carries copies of `LICENSE` and `THIRD-PARTY.md` next to
`plugin.json`, together with the full MIT permission text of each bundled component
(`LICENSE.mpc-plugin-builder-sdk`, `LICENSE.mpc-vst-plugins`).
