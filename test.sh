#!/usr/bin/env bash
# Offline x86 test of Noisestorm, before anything goes to a device:
#   ./test.sh
# Generates vst/params.json and the layout, then vst/build/params.h, builds tools/host_test.c
# with the wrapper and src/engine.c under ASan/UBSan, and runs it (exit status = the test's),
# followed by the mod-matrix probe, the preset round-trip probe and the voice/FX probe.
# A space-safe copy of the framework's tools/test_port.sh host flow: this project's path has
# spaces, which that script's unquoted docker mounts don't survive; the host gcc/g++ path
# needs no docker anyway.
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
MV="$here/third_party/mpc-vst-plugins"
CFG="$here/vst/vst.json"
[ -f "$MV/tools/host_test.c" ] || { echo "need the vendored mpc-vst-plugins (third_party/mpc-vst-plugins)" >&2; exit 1; }
command -v gcc >/dev/null && command -v g++ >/dev/null || { echo "need gcc and g++ on the host" >&2; exit 1; }

# the generated inputs (never hand-edited)
python3 "$here/tools/gen_params.py"
python3 "$here/tools/gen_layout.py"

eval "$(python3 "$MV/tools/gen_vst.py" "$CFG" --shell)"
python3 "$MV/tools/gen_vst.py" "$CFG" --params-h
OUT="$ROOT/$PORT/build/host_test"
SAN="-fsanitize=address,undefined -fno-omit-frame-pointer -g -O1"
mkdir -p "$ROOT/$PORT/build"
OBJS=()
for f in $SOURCES; do
  o="$ROOT/$PORT/build/host_${f//\//_}.o"
  gcc $SAN -std=gnu11 $CFLAGS -I"$ROOT/$PORT/build" -I"$MV/wrapper" -c "$ROOT/$f" -o "$o"
  OBJS+=("$o")
done
for f in "$MV/tools/host_test.c" "$MV/wrapper/vst2_wrap.c"; do
  o="$ROOT/$PORT/build/host_$(basename "$f").o"
  gcc $SAN -std=gnu11 $CFLAGS -I"$ROOT/$PORT/build" -I"$MV/wrapper" -c "$f" -o "$o"
  OBJS+=("$o")
done
g++ $SAN "${OBJS[@]}" $LIBS -lpthread -o "$OUT"

# What the three probes below link: everything vst.json's "sources" compiles in (src/engine.c
# plus src/xyz_pad.c while -DNS_PAD is on), and never just the engine -- an engine that calls
# pad_start()/pad_stop() needs the pad object too.
ENGINE_OBJS=()
for f in $SOURCES; do
  ENGINE_OBJS+=("$ROOT/$PORT/build/host_${f//\//_}.o")
done

# The wrapper's data dir on the host is <binary dir>/noisetables (MODULE_SUBDIR), so drop raw
# files there: the run then exercises the NOISETABLE selector's real file loads, the worker
# thread and the 512 KB truncation path (test_big.raw is deliberately oversized).
WAV="$ROOT/$PORT/build/noisetables"
mkdir -p "$WAV"
python3 - "$WAV" <<'PYEOF'
import os, sys
d = sys.argv[1]
open(os.path.join(d, "test_a.raw"), "wb").write(bytes((i * 37 + 11) & 0xFF for i in range(5000)))
open(os.path.join(d, "test_big.raw"), "wb").write(os.urandom(700000))   # > 512 KB: truncation
PYEOF
"$OUT"

# The mod matrix's destinations (tools/gen_params.py DSTS): a routed slot must audibly move
# the patch -- host_test's own checks never set mxa/mxd.  Same engine + wrapper objects, its own
# main (tools/matrix_probe.c).
o="$ROOT/$PORT/build/host_matrix_probe.o"
gcc $SAN -std=gnu11 $CFLAGS -I"$ROOT/$PORT/build" -I"$MV/wrapper" -c "$ROOT/tools/matrix_probe.c" -o "$o"
g++ $SAN "${ENGINE_OBJS[@]}" "$ROOT/$PORT/build/host_vst2_wrap.c.o" "$o" \
    $LIBS -lpthread -o "$ROOT/$PORT/build/matrix_probe"
"$ROOT/$PORT/build/matrix_probe"

# Preset save/load (the 1.0 note: position and cutoff never came back): every savable
# parameter must survive a chunk round-trip, and the pre-1.0 key names must still load.
o="$ROOT/$PORT/build/host_preset_probe.o"
gcc $SAN -std=gnu11 $CFLAGS -I"$ROOT/$PORT/build" -I"$MV/wrapper" -c "$ROOT/tools/preset_probe.c" -o "$o"
g++ $SAN "${ENGINE_OBJS[@]}" "$ROOT/$PORT/build/host_vst2_wrap.c.o" "$o" \
    $LIBS -lpthread -o "$ROOT/$PORT/build/preset_probe"
"$ROOT/$PORT/build/preset_probe"

# MONO's last-note fallback, COPY/PASTE and the FX changes (dist mix, the pitch shifter),
# measured on audio and on the parameters themselves.
o="$ROOT/$PORT/build/host_voice_probe.o"
gcc $SAN -std=gnu11 $CFLAGS -I"$ROOT/$PORT/build" -I"$MV/wrapper" -c "$ROOT/tools/voice_probe.c" -o "$o"
g++ $SAN "${ENGINE_OBJS[@]}" "$ROOT/$PORT/build/host_vst2_wrap.c.o" "$o" \
    $LIBS -lpthread -o "$ROOT/$PORT/build/voice_probe"
"$ROOT/$PORT/build/voice_probe"
