# Noisestorm

A three-layer noise instrument for the Akai MPC — Noisestorm 1.1.0 rebuilt on the MPC Plugin
SDK. Each layer has its own loaded noisetable (sample/wavetable position and shape, a pair of
envelopes, a dual filter, four tempo-syncable LFOs) and an eight-slot modulation matrix; the
layers feed a mixer and the Synthdrums FX chain (distortion, crush, ring mod, pitch shift,
comb, frequency shift, tempo-synced delay) and a three-band master EQ.

This is a fork of Dream Static Sounds' Noisestorm. The DSP is the original engine, unchanged;
the SDK side is a thin adapter (see the repository README for the exact deltas).

## Controls

32 pages: `MAIN` (master, layer mixer, X/Y values, layer select), then per layer
`NOISE`, `ENV`, `FLT`, `LFO` (×2), `MTX` (×2), `FX` (×2) and `EQ`. Knobs are tone/character,
faders are levels and envelope stages, switches are 2–4 way modes, and long lists (destination,
source, division) open a menu. `x` and `y` are the modulation pad's coordinates.

The original's X/Y pad overlay is replaced by the SDK's own pad widget in a later pass; `x`
and `y` are ordinary parameters in the meantime and work with automation.

## State and presets

State is the framework's `MPCP` chunk: every parameter by id, plus `wave`/`wave2`/`wave3`
(the loaded noisetable file per layer) as extra state. Ids are the original's parameter keys,
so `tools/patch_convert.py --sdk` converts existing 1.1.0 presets losslessly — but the
original preset files do **not** load as-is (different state format and uid); convert them.

## Content

`Content/noisetables/` ships the stock bank (21 files, 6.1 MB). Drop your own audio files in
there and they appear in the NOISETABLE selectors; the engine scans the folder at load.
Memory: one copy per plugin instance.

## CPU

Measured in the host simulator at 128 frames/block: 2.51 % of a desktop core on average,
5.81 % worst — for orientation only; the MPC's ARM cores are much slower, and 8 voices ×
3 layers × the FX chain is the load. Two or three instances should be comfortable on a
Gen 2 device.

## Status

Builds clean for both ARM targets; host simulator passes all 19 checks; 31/31 real presets
convert and reload. **Not yet tested on hardware** — requires MPC OS 3.10.1 or later with
Preferences → Enhancements → *Enable Enhancements* and *External Plugin Support*.

## License

This program is free software: you may redistribute it and/or modify it under the terms
of the **GNU General Public License v3.0 only**, as published by the Free Software
Foundation (see `LICENSE` in this folder). This program is distributed without any
warranty; without even the implied warranty of merchantability or fitness for a
particular purpose. See the GNU General Public License for the details.

Components that are not Noisestorm's own code keep their own licenses — `THIRD-PARTY.md`
in this folder names each one. The complete source code for these binaries is in the
public repository: <https://github.com/dreamstaticsounds/Noisestorm>.
