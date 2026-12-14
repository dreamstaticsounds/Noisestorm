Noisetables wavetables folder
=============================

Put raw files here and the NOISETABLE knob will list them (turn it past the last
entry to pick up files you just copied in - no restart needed). Any file type works -
raw PCM dumps, WAV/MP3/OGG headers and all (the header bytes just become harsh
digital junk unique to that specific file's data at the start of the table).
Files over 512 KB are truncated to the first 512 KB.

Knob position 0 is the built-in "Default" bank (sine to noise), so the plugin
always sounds even with an empty folder.

Noisestorm has three layers and each layer picks its own file from this same
folder - switch the Layer 1/2/3 selector at the top of the OSC tab to
choose for layers 2 and 3 (each layer has its own MIDI channel too, so the three
can play at once from one track).

Good starting points:
- 8-bit PCM dumps
- bitmaps / logo files (weird metallic formants)
- compressed audio (bright, aliased digital teeth)
- firmware blobs, log files (pure noise beds)

Bundled examples
----------------
The four .WAV files this folder ships with - 48B.WAV, SY77 - Clang FM-060 C3.WAV,
Weirdustrial 1 Decay Stage-072 C4.WAV and ZOOM0002_Tr1 [2021-09-24 182723].WAV - are
original Dream Static Sounds audio, created for previous Dream Static Sounds MPC
expansions and released with them. They may be redistributed with this plugin.

This folder lives next to the plugin binary inside the plugin folder; keep it
there (the installer preserves your files when upgrading).
