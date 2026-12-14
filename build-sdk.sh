#!/usr/bin/env bash
# Noisestorm's one build -- the Open MPC house method
# (open-mpc/mpc-vst-plugins docs/SDK-PORTING.md; reference implementation: Dexed 2.0).
#
#   ./build-sdk.sh [test|package|all]        default: all
#     test      gen params -> SDK display patch -> build.py (native + arm32 + arm64,
#               validate included) -> host_sim test
#     package   the test run + package.py -> sdk/plugins/Noisestorm/dist/<slug>-<ver>-mpc.zip
#
# Everything comes from the pinned SDK in vendor/mpc-plugin-builder-sdk (git submodule;
# `git submodule update --init` after cloning).  Both prep steps are idempotent: gen_params
# regenerates src/Params.h from vst/params.json, and the display patch re-raises the
# framework's 32-char text cap to 96 after every fresh SDK checkout (a submodule update
# restores 32 -- the build does not do this for you).
#
# Beta identities (Dexed's `build-sdk.sh beta`, a second name/uid that installs next to
# the release) are NOT implemented: the adapter does not read a NAME/UID define yet.
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
SDK="$here/vendor/mpc-plugin-builder-sdk"
PROJ="$here/sdk/plugins/Noisestorm"
SLUG=noisestorm
WANT="${1:-all}"

[ -f "$SDK/tools/build.py" ] || {
  echo "SDK not found at $SDK -- run: git submodule update --init" >&2; exit 1; }

# generated inputs and the framework patch (all idempotent): Params.h, Programs.h
# (the built-in PRESET menu, regenerated whenever Presets/ changes), and the display cap
python3 "$here/sdk/tools/gen_params.py"
python3 "$here/sdk/tools/gen_programs.py"
python3 "$here/sdk/tools/patch_sdk_display_limit.py" "$SDK"

# builds native + arm32 + arm64 and validates the folder (build.py runs validate.py)
python3 "$SDK/tools/build.py" "$PROJ"

# ship the preset library where the INSTRUMENTS tile lists it: <folder>/Presets/*.xpl
# (build.py copies Content/ and skins/ only, so this is our step)
DEPLOY="$PROJ/build/$(python3 -c 'import json,sys; p=json.load(open(sys.argv[1])); print("%s - VST - %s" % (p["manufacturer"], p["name"]))' "$PROJ/plugin.json")"
if [ -d "$PROJ/Presets" ]; then
  rm -rf "$DEPLOY/Presets"
  mkdir -p "$DEPLOY/Presets"
  cp "$PROJ/Presets/"*.xpl "$DEPLOY/Presets/"
fi

# ship a copy of the licence with the program: package.py zips everything in the
# deploy folder and classic_zips.py copytree's it, so it rides along both paths.
cp "$here/LICENSE" "$DEPLOY/LICENSE"
# third-party notice: names every non-Noisestorm component and its licence, so each
# package carries the attributions the MIT components require.
cp "$here/THIRD-PARTY.md" "$DEPLOY/THIRD-PARTY.md"
# ... and the MIT permission text itself, which MIT requires to accompany every copy.
cp "$SDK/LICENSE" "$DEPLOY/LICENSE.mpc-plugin-builder-sdk"
cp "$here/third_party/mpc-vst-plugins/LICENSE" "$DEPLOY/LICENSE.mpc-vst-plugins"

# the gate: host_sim must PASS before anything goes near a device
"$SDK/.sdk-tools/host_sim" "$PROJ/build/native/$SLUG.so" test

if [ "$WANT" != test ]; then
  python3 "$SDK/tools/package.py" "$PROJ"
fi
