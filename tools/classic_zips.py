#!/usr/bin/env python3
"""Package the built plugin as the classic per-arch zips (the retired build.sh's layout).

The one build (build-sdk.sh package) ships `noisestorm-<ver>-mpc.zip`: one zip, both
architectures, INSTALL.txt for a manual install.  The classic wrapper build (retired in the
1.1.3 consolidation, README "Building") shipped instead -- per README, `Noisestorm-<ver>-
mpc-*.zip`: one zip PER ARCHITECTURE with an on-device installer, made by the vendored
mpc-vst-plugins tools/release.py.  This tool reproduces that structure from the SDK build's
own outputs, so both flavors describe the same plugin:

    Noisestorm-<ver>/
      install.sh / uninstall.sh     run on the device as root (stops/restarts MPC,
                                    backs up MPC.settings, keeps user files on upgrade)
      portable/<skin>/              ONE self-contained folder, copied into a Synths folder:
                                    plugin-meta.xml (pointing at the .so at the folder
                                    root), the .so, version.xml, plugin.json,
                                    Plugin Skins/, Content/, Presets/, mpc-plugin.json
      INSTALL.md                    generated scripted + manual instructions
      mpc-plugin.json, plugin_list.awk, MODES, SHA256SUMS

release.py names the zip from the .so's ELF machine, so armv7 (Gen1) and aarch64 (Gen2)
come out separated by arch; both carry the same uid and parameters, so saved projects move
between generations -- only the .so differs.

The staged skin drops the VST/ subfolder: release.py puts the one .so at the folder root
(and plugin-meta.xml names it there), and the framework finds its data by walking up from
the .so to the first folder holding plugin.json -- which the folder root has.

Inputs (from `./build-sdk.sh package`):
    sdk/plugins/Noisestorm/build/<skin>/            the deployed folder
    sdk/plugins/Noisestorm/build/<skin>/VST/noisestorm-arm32.so   Gen1 (armv7)
    sdk/plugins/Noisestorm/build/<skin>/VST/noisestorm-arm64.so   Gen2 (aarch64)

Usage:  python3 tools/classic_zips.py         (after a build; from the repository root)
Output: sdk/plugins/Noisestorm/dist/Noisestorm-<ver>-mpc-armv7.zip
        sdk/plugins/Noisestorm/dist/Noisestorm-<ver>-mpc-aarch64.zip
"""
import json
import os
import shutil
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
PROJ = os.path.join(ROOT, "sdk", "plugins", "Noisestorm")
RELEASE = os.path.join(ROOT, "third_party", "mpc-vst-plugins", "tools", "release.py")
DIST = os.path.join(PROJ, "dist")

ABOUT = ("A 3-layer noisetable synthesizer for MPC OS. Drop raw files into its noisetables "
         "folder and play them as scrolling noisetables with per-side shaping and stretching, "
         "3 envelopes, 2 filters, an 8-slot matrix, 4 LFOs, and 8 effects (distortion, "
         "bitcrush, ring mod, pitch, comb, freq, stereo delay with R/L split, and a stereo "
         "widener) per layer. The X/Y pad page uses the Pseudo X/Y pad for akai mpc community "
         "plugins, by L'Cronx (https://github.com/sunskiefer/Pseudo-X-Y-pad).")

# <arch suffix in the zip> : <.so inside the deployed folder's VST/>
TARGETS = [("armv7", "noisestorm-arm32.so"), ("aarch64", "noisestorm-arm64.so")]


def elf_machine(path):
    """ELF e_machine as release.py names it: armv7 / aarch64 / x86_64 / ..."""
    d = open(path, "rb").read(20)
    if d[:4] != b"\x7fELF":
        raise SystemExit("%s is not an ELF" % path)
    return {40: "armv7", 62: "x86_64", 183: "aarch64", 3: "x86"}.get(int.from_bytes(d[18:20], "little"), "unknown")


def main():
    pj = json.load(open(os.path.join(PROJ, "plugin.json")))
    name, vendor, version = pj["name"], pj["manufacturer"], pj["version"]
    skin_name = "%s - VST - %s" % (vendor, name)
    deploy = os.path.join(PROJ, "build", skin_name)
    if not os.path.isdir(deploy):
        raise SystemExit("classic_zips: no deployed folder at %s -- run ./build-sdk.sh package first" % deploy)
    # the entry's uid is the plugin's fourcc as hex, the form MPC.settings' plugin list uses
    uid_hex = "".join("%02x" % ord(c) for c in pj["uid"])
    entry_tpl = ('<PLUGIN name="%s" descriptiveName="%s" format="VST" category="Synth" '
                 'manufacturer="%s" version="%s" file="%%s" uid="%s" isInstrument="1" '
                 'fileTime="0" infoUpdateTime="0" numInputs="0" numOutputs="2" isShell="0"/>'
                 % (name, name, vendor, version, uid_hex))

    with tempfile.TemporaryDirectory() as stage:
        for arch, so_name in TARGETS:
            so = os.path.join(deploy, "VST", so_name)
            if not os.path.exists(so):
                raise SystemExit("classic_zips: missing %s -- run ./build-sdk.sh package first" % so)
            got = elf_machine(so)
            if got != arch:
                raise SystemExit("classic_zips: %s is %s, expected %s" % (so_name, got, arch))

            # the skin: the deployed folder without VST/ (release.py places the .so itself)
            skin = os.path.join(stage, skin_name)
            if os.path.isdir(skin):
                shutil.rmtree(skin)
            shutil.copytree(deploy, skin)
            shutil.rmtree(os.path.join(skin, "VST"))

            # plugin.json still points into the VST/ folder we just dropped; the
            # catalog's portable check requires the paths of the .so at the folder root
            pj_path = os.path.join(skin, "plugin.json")
            if os.path.exists(pj_path):
                with open(pj_path, encoding="utf-8") as f:
                    pj = json.load(f)
                for k in ("file32", "file64"):
                    if isinstance(pj.get(k), str):
                        pj[k] = os.path.basename(pj[k])
                with open(pj_path, "w", encoding="utf-8") as f:
                    json.dump(pj, f, indent=2)
                    f.write("\n")

            entry = os.path.join(stage, "entry-%s.xml" % arch)
            with open(entry, "w", encoding="utf-8") as f:
                f.write(entry_tpl % so_name + "\n")

            cmd = [sys.executable, RELEASE,
                   "--so", so,
                   "--skin", skin,
                   "--entry", entry,
                   "--version", version,
                   "--about", ABOUT,
                   "--user-data", "Content/noisetables",   # the user's own tables: kept on upgrade
                   "--repo", "dreamstaticsounds/Noisestorm",
                   "--license", "GPL-3.0-only",
                   "-o", DIST]
            print("== %s (%s)" % (arch, so_name))
            subprocess.run(cmd, check=True, cwd=ROOT)

    print("classic zips in %s:" % DIST)
    for arch, _ in TARGETS:
        p = os.path.join(DIST, "Noisestorm-%s-mpc-%s.zip" % (version, arch))
        print("  %s (%.1f MB)" % (os.path.basename(p), os.path.getsize(p) / 1e6))


if __name__ == "__main__":
    main()
