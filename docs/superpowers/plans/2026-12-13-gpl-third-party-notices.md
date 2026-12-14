# GPL Third-Party Notices and Source Conveyance — Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Close the three GPL-3.0 gaps found in the 2026-12-13 audit — ship a `THIRD-PARTY.md` notice inside every package, make the repository public so it serves as the Corresponding Source, and add explicit GPL + warranty notices to the package README, the repo README, and the release notes — without changing a single binary.

**Architecture:** One more `cp` in our own `build-sdk.sh` places `THIRD-PARTY.md` in the deploy folder beside the `LICENSE` step added on 2026-12-09; `package.py` (zips the deploy folder) and `classic_zips.py`/`release.py` (copytree it) then both carry it with no change to the vendored SDK. The repo visibility flip makes `https://github.com/dreamstaticsounds/Noisestorm` the source a recipient follows. Binaries are proven byte-identical by sha256 captured from the current release zips before the rebuild.

**Tech Stack:** bash, git, Python 3 build scripts, `gh` CLI v2.46.

**Spec:** `docs/superpowers/specs/2026-12-13-gpl-third-party-notices-design.md`

## Global Constraints

- **No vendored SDK changes.** `vendor/mpc-plugin-builder-sdk` (pinned submodule) and `third_party/mpc-vst-plugins` (upstream MIT tree) are not edited.
- **Binaries must be byte-identical.** Every `noisestorm-arm32.so` / `noisestorm-arm64.so` in the new packages must sha256-equal the value captured from the current packages first.
- **Exactly three assets remain on the release**, same filenames, all replaced with `--clobber`, none added or removed; release stays `isDraft=false`, `isPrerelease=false`, tag `v1.1.28`.
- **The tag is not moved.** `v1.1.28` stays at `24e7ddb`: the binaries are unchanged, so that source still corresponds to what ships; the only source delta is notices. (Deliberate deviation from the 2026-12-09 plan, which re-pointed the tag.)
- **`LICENSE` and `THIRD-PARTY.md` inside each package must be byte-identical to the repository's files.**
- **The build gate must be green** before anything is uploaded: `./build-sdk.sh package` exits 0 with `Result: PASS  (19 passed, 0 warnings, 0 failures)`.
- Final state: `git status` empty, `HEAD` == remote `master`, repo visibility `PUBLIC`, three assets, notes carry the source URL.

## Review Focus

1. **The `build-sdk.sh` edit breaks the build.** Expected: `bash -n` parses it, `./build-sdk.sh package` exits 0, gate prints `Result: PASS  (19 passed, 0 warnings, 0 failures)`. → Task 1 Step 4, Task 2 Step 2.
2. **The notice never reaches the packages** (wrong folder, or a packager filters it). Expected: all three zips contain `<plugin-folder>/THIRD-PARTY.md` `cmp`-identical to the repo's, the zip-root `README.md` contains the `## License` section, and each per-arch `SHA256SUMS` lists `THIRD-PARTY.md`. → Task 2 Steps 4–7.
3. **The rebuild changes the binaries.** Expected: `diff` of the before/after sha256 lists is empty → `BINARIES_UNCHANGED`. → Task 2 Steps 1 and 8.
4. **The visibility flip silently fails or only half-applies** (GitHub prompts interactively; a non-interactive run can exit without changing anything). Expected: `gh repo view --json visibility` prints `PUBLIC`, and an **unauthenticated** `git ls-remote` of the HTTPS URL succeeds. → Task 3 Steps 2–3.
5. **The asset replacement or the notes edit goes wrong** — wrong count/names, an upload that silently fails, or a source URL that 404s. Expected: exactly three assets whose sha256 equals the local dist files, and the published notes contain the repo URL which an unauthenticated `curl -I` answers `HTTP/2 200`. → Task 4 Steps 2–5.

---

### Task 1: Write the notices and wire them into the build

**Files:**
- Create: `THIRD-PARTY.md`
- Modify: `build-sdk.sh` (one `cp`, immediately after the existing `cp "$here/LICENSE" "$DEPLOY/LICENSE"`)
- Modify: `sdk/plugins/Noisestorm/README.md` (append `## License`)
- Modify: `README.md` (append `## License` at the end of the file)
- Commit: `docs/superpowers/specs/2026-12-13-gpl-third-party-notices-design.md`, `docs/superpowers/plans/2026-12-13-gpl-third-party-notices.md`

**Interfaces:**
- Produces: `THIRD-PARTY.md` at the repo root; a build that copies it into the deploy folder; two `## License` sections (zip-root README, repo README).

- [ ] **Step 1: Create `THIRD-PARTY.md` at the repository root with exactly this content**

```markdown
# Third-party components in Noisestorm

Noisestorm's own source code is licensed under the **GNU General Public License v3.0
only** — see `LICENSE` in this repository, and the copy that ships inside each package.
The components below are not Noisestorm's code; each keeps its own license, as its
license requires.

## Shipped inside the compiled plugin (`VST/noisestorm-arm32.so`, `VST/noisestorm-arm64.so`)

| Component | Origin in this repo | License |
|---|---|---|
| MPC Plugin Builder SDK framework (`framework/mpc_plugin.h`, `framework/dsp/*.h`) | `vendor/mpc-plugin-builder-sdk` | MIT — © 2026 inMusic Brands, Inc. |
| VST2 wrapper contract (`wrapper/engine.h`) | `third_party/mpc-vst-plugins/wrapper/engine.h` | MIT — © 2026 sd88me |

## Present in the source tree only (not linked into the shipped binaries)

| Component | Origin in this repo | License |
|---|---|---|
| `src/stb_image.h` | Sean Barrett's stb single-file libraries | Public domain or MIT, your choice — © 2017 Sean Barrett |
| `src/uapi/drm/drm.h` | Linux DRM UAPI headers | Permissive (MIT-style) — © 1999 Precision Insight, © 2000 VA Linux Systems |
| `src/uapi/drm/drm_mode.h` | Linux DRM UAPI headers | Permissive (MIT-style) — © 2007 Dave Airlie, © 2007 Jakob Bornecrantz, © 2007-2008 Red Hat, Tungsten Graphics, Intel |
| `src/uapi/drm/drm_fourcc.h` | Linux DRM UAPI headers | Permissive (MIT-style) — © 2011 Intel Corporation |

The full text of each MIT-style license travels with its own directory:
`vendor/mpc-plugin-builder-sdk/LICENSE` and `third_party/mpc-vst-plugins/LICENSE`.

Noisestorm contains **no Steinberg VST SDK code** ("VST" is a trademark of Steinberg
Media Technologies GmbH).
```

- [ ] **Step 2: Add the `cp` step to `build-sdk.sh`**

Insert immediately after `cp "$here/LICENSE" "$DEPLOY/LICENSE"`:

```bash
# third-party notice: names every non-Noisestorm component and its licence, so each
# package carries the attributions the MIT components require.
cp "$here/THIRD-PARTY.md" "$DEPLOY/THIRD-PARTY.md"
```

- [ ] **Step 3: Append `## License` to `sdk/plugins/Noisestorm/README.md` and to `README.md`**

Append to `sdk/plugins/Noisestorm/README.md` (this file becomes the zip-root `README.md`):

```markdown
## License

This program is free software: you may redistribute it and/or modify it under the terms
of the GNU General Public License as published by the Free Software Foundation, version 3
(see `LICENSE` in this folder). This program is distributed without any warranty; without
even the implied warranty of merchantability or fitness for a particular purpose. See the
GNU General Public License for the details.

Components that are not Noisestorm's own code keep their own licenses — `THIRD-PARTY.md`
in this folder names each one. The complete source code for these binaries is in the
public repository: <https://github.com/dreamstaticsounds/Noisestorm>.
```

Append to the repository's `README.md` (after the final "Converting old patches" paragraph):

```markdown
## License

Noisestorm's own source code is licensed under the **GNU General Public License v3.0
only** — see [`LICENSE`](LICENSE). It is distributed without any warranty, including any
implied warranty of merchantability or fitness for a particular purpose.

Components that are not Noisestorm's own code keep their own licenses:
[`THIRD-PARTY.md`](THIRD-PARTY.md) names each one and says whether it ships in the
compiled plugin or lives only in the source tree.

Every release package carries copies of `LICENSE` and `THIRD-PARTY.md` next to
`plugin.json`.
```

- [ ] **Step 4: Prove the script still parses and the new lines are present**

```bash
bash -n build-sdk.sh && echo SYNTAX_OK
grep -c 'cp "$here/THIRD-PARTY.md" "$DEPLOY/THIRD-PARTY.md"' build-sdk.sh
grep -c 'cp "$here/LICENSE" "$DEPLOY/LICENSE"' build-sdk.sh
grep -c '^## License' README.md sdk/plugins/Noisestorm/README.md
grep -c 'GNU General Public License v3.0' THIRD-PARTY.md
```

Expected: `SYNTAX_OK`; the two single-file greps print `1`; the combined `grep -c '^## License' README.md sdk/.../README.md` prints `README.md:1` then `sdk/plugins/Noisestorm/README.md:1`; `THIRD-PARTY.md` greps `1`.

- [ ] **Step 5: Commit the source change, then the two documents**

```bash
git add THIRD-PARTY.md build-sdk.sh README.md sdk/plugins/Noisestorm/README.md
git commit -m "Build: ship THIRD-PARTY.md beside LICENSE and state the licence in both READMEs"
git add docs/superpowers/specs/2026-12-13-gpl-third-party-notices-design.md docs/superpowers/plans/2026-12-13-gpl-third-party-notices.md
git commit -m "docs: third-party notices and source conveyance design and plan"
git status --porcelain
```

Expected: `git status --porcelain` empty; `git log --oneline -3` shows the two new commits on top of `f0dd59e`.

---

### Task 2: Rebuild the three packages and prove nothing but notices changed

**Files:**
- No repo files — produces the three zips in `sdk/plugins/Noisestorm/dist/`.

**Interfaces:**
- Consumes: Task 1's `build-sdk.sh` and `THIRD-PARTY.md`.
- Produces: three zips ready to upload, with `.so` hashes proven unchanged and both notices proven present.

- [ ] **Step 1: Capture the current binaries' hashes BEFORE the rebuild overwrites them**

```bash
rm -rf /tmp/opencode/so-before; mkdir -p /tmp/opencode/so-before
for z in noisestorm-1.1.28-mpc Noisestorm-1.1.28-mpc-armv7 Noisestorm-1.1.28-mpc-aarch64; do
  d="/tmp/opencode/so-before/$z"; mkdir -p "$d"
  unzip -o -j -q "sdk/plugins/Noisestorm/dist/$z.zip" "*.so" -d "$d" || true
  echo "$z: $(ls "$d" | wc -l) .so file(s)"
done
find /tmp/opencode/so-before -name "*.so" -exec sha256sum {} \; | sort > /tmp/opencode/so-before.txt
wc -l < /tmp/opencode/so-before.txt
```

Expected: counts `2`, `1`, `1`; `wc -l` prints `4`.

- [ ] **Step 2: Rebuild the combined package**

Run: `./build-sdk.sh package > /tmp/opencode/package3.log 2>&1; echo "exit=$?"`
Expected: `exit=0`, and `grep -E "^Result:" /tmp/opencode/package3.log` prints `Result: PASS  (19 passed, 0 warnings, 0 failures)`.

- [ ] **Step 3: Rebuild the two per-architecture packages**

Run: `python3 tools/classic_zips.py > /tmp/opencode/classic-zips3.log 2>&1; echo "exit=$?"`
Expected: `exit=0`.

- [ ] **Step 4: Prove `LICENSE` and `THIRD-PARTY.md` are inside every package and match the repo's files**

```bash
for z in noisestorm-1.1.28-mpc Noisestorm-1.1.28-mpc-armv7 Noisestorm-1.1.28-mpc-aarch64; do
  rm -rf "/tmp/opencode/not-$z"; mkdir -p "/tmp/opencode/not-$z"
  unzip -o -j -q "sdk/plugins/Noisestorm/dist/$z.zip" "*/LICENSE" "*/THIRD-PARTY.md" -d "/tmp/opencode/not-$z"
  echo "--- $z: $(ls "/tmp/opencode/not-$z" | tr '\n' ' ')"
  cmp -s "/tmp/opencode/not-$z/LICENSE" LICENSE && cmp -s "/tmp/opencode/not-$z/THIRD-PARTY.md" THIRD-PARTY.md || { echo "MISMATCH in $z"; exit 1; }
done
echo NOTICES_OK
```

Expected: each zip lists both files; final line `NOTICES_OK`.

- [ ] **Step 5: Prove the zip-root README carries the licence section**

```bash
unzip -p sdk/plugins/Noisestorm/dist/noisestorm-1.1.28-mpc.zip README.md > /tmp/opencode/zip-readme.md
grep -c '^## License' /tmp/opencode/zip-readme.md
grep -c 'THIRD-PARTY.md' /tmp/opencode/zip-readme.md
grep -c 'without any warranty' /tmp/opencode/zip-readme.md
grep -c 'github.com/dreamstaticsounds/Noisestorm' /tmp/opencode/zip-readme.md
```

Expected: four lines of `1`.

- [ ] **Step 6: Prove the per-architecture checksum manifests list the new notice**

```bash
for z in Noisestorm-1.1.28-mpc-armv7 Noisestorm-1.1.28-mpc-aarch64; do
  rm -rf "/tmp/opencode/sums-$z"; mkdir -p "/tmp/opencode/sums-$z"
  unzip -o -q "sdk/plugins/Noisestorm/dist/$z.zip" -d "/tmp/opencode/sums-$z"
  root=$(dirname "$(find "/tmp/opencode/sums-$z" -name SHA256SUMS | head -1)")
  echo "--- $z: THIRD-PARTY=$(grep -c THIRD-PARTY.md "$root/SHA256SUMS") LICENSE=$(grep -c LICENSE "$root/SHA256SUMS")"
  (cd "$root" && sha256sum -c --quiet SHA256SUMS && echo CHECKSUMS_OK)
done
```

Expected: `THIRD-PARTY=1`, `LICENSE=1`, `CHECKSUMS_OK` for both.

- [ ] **Step 7: Prove the old MIT-only gap is gone from the manifests**

```bash
for z in noisestorm-1.1.28-mpc Noisestorm-1.1.28-mpc-armv7 Noisestorm-1.1.28-mpc-aarch64; do
  unzip -p "sdk/plugins/Noisestorm/dist/$z.zip" "*/plugin.json" | grep '"license"'
  unzip -p "sdk/plugins/Noisestorm/dist/$z.zip" "*/mpc-plugin.json" 2>/dev/null | grep '"license"' || echo "(no mpc-plugin.json)"
done
```

Expected: every manifest reads `"license": "GPL-3.0"` (the combined zip has no `mpc-plugin.json`).

- [ ] **Step 8: Prove the binaries did not change**

```bash
rm -rf /tmp/opencode/so-after; mkdir -p /tmp/opencode/so-after
for z in noisestorm-1.1.28-mpc Noisestorm-1.1.28-mpc-armv7 Noisestorm-1.1.28-mpc-aarch64; do
  d="/tmp/opencode/so-after/$z"; mkdir -p "$d"
  unzip -o -j -q "sdk/plugins/Noisestorm/dist/$z.zip" "*.so" -d "$d" || true
done
find /tmp/opencode/so-after -name "*.so" -exec sha256sum {} \; | sed 's|/tmp/opencode/so-after/|/tmp/opencode/so-before/|' | sort > /tmp/opencode/so-after.txt
diff /tmp/opencode/so-before.txt /tmp/opencode/so-after.txt && echo BINARIES_UNCHANGED
```

Expected: `BINARIES_UNCHANGED`, no other output.

---

### Task 3: Publish the repository and prove an outsider can reach the source

**Files:** none in the repo — this mutates the GitHub repository settings.

**Interfaces:**
- Consumes: Task 1's commits (they must exist locally before the flip, so the public repo has them).
- Produces: a `PUBLIC` repository reachable without credentials.

- [ ] **Step 1: Push `master` before the flip**

```bash
timeout 120 git push origin master
timeout 30 git ls-remote origin refs/heads/master | cut -f1
git rev-parse HEAD
```

Expected: the two SHAs are identical.

- [ ] **Step 2: Change the repository visibility to public**

```bash
printf 'y\n' | gh repo edit dreamstaticsounds/Noisestorm --visibility public; echo "exit=$?"
timeout 30 gh repo view dreamstaticsounds/Noisestorm --json visibility,isPrivate --jq '.'
```

Expected: `exit=0` and `{"visibility":"PUBLIC","isPrivate":false}`. If the JSON still says `PRIVATE`, **stop and report to the human partner** — do not re-run blindly; the prompt wording may differ and needs a human look.

- [ ] **Step 3: Prove an unauthenticated outsider can read the source**

```bash
timeout 30 git ls-remote https://github.com/dreamstaticsounds/Noisestorm.git refs/heads/master | cut -f1
git rev-parse HEAD
rm -rf /tmp/opencode/public-clone
timeout 120 git clone --depth 1 -q https://github.com/dreamstaticsounds/Noisestorm.git /tmp/opencode/public-clone
ls /tmp/opencode/public-clone/LICENSE /tmp/opencode/public-clone/THIRD-PARTY.md
cmp -s /tmp/opencode/public-clone/THIRD-PARTY.md THIRD-PARTY.md && echo CLONE_MATCHES
```

Expected: remote SHA equals `HEAD`; both files listed; `CLONE_MATCHES`.

---

### Task 4: Replace the three assets and add the source link to the release notes

**Files:** none in the repo — mutates the published release; notes staged at `/tmp/opencode/release-notes-1.1.28.md`.

**Interfaces:**
- Consumes: Task 2's three rebuilt zips; Task 3's public URL.
- Produces: three replaced assets and updated notes, verified in Task 5.

- [ ] **Step 1: Stage the notes and add the source sentence**

```bash
timeout 60 gh release view v1.1.28 --repo dreamstaticsounds/Noisestorm --json body --jq .body > /tmp/opencode/release-notes-1.1.28.md
grep -c '^## License' /tmp/opencode/release-notes-1.1.28.md
```

Expected: `1`. Then insert this sentence as the last line of the `## License` section (before the next `##` heading):

> The complete source code for these binaries (GPL §6 Corresponding Source) is in the public repository: https://github.com/dreamstaticsounds/Noisestorm

- [ ] **Step 2: Apply the notes and prove they took**

```bash
gh release edit v1.1.28 --repo dreamstaticsounds/Noisestorm --notes-file /tmp/opencode/release-notes-1.1.28.md
timeout 60 gh release view v1.1.28 --repo dreamstaticsounds/Noisestorm --json body --jq .body > /tmp/opencode/published-notes.md
grep -c 'Corresponding Source' /tmp/opencode/published-notes.md
grep -c '54-preset' /tmp/opencode/published-notes.md
grep -c 'Bundled third-party components keep their own licences' /tmp/opencode/published-notes.md
```

Expected: `1`, `1`, `1` — the new sentence is in, and the existing content is untouched.

- [ ] **Step 3: Replace the three assets**

```bash
timeout 300 gh release upload v1.1.28 --repo dreamstaticsounds/Noisestorm --clobber \
  sdk/plugins/Noisestorm/dist/noisestorm-1.1.28-mpc.zip \
  sdk/plugins/Noisestorm/dist/Noisestorm-1.1.28-mpc-armv7.zip \
  sdk/plugins/Noisestorm/dist/Noisestorm-1.1.28-mpc-aarch64.zip
echo "exit=$?"
```

Expected: `exit=0`, three uploads reported.

- [ ] **Step 4: Prove there are exactly three assets and their bytes match what is on disk**

```bash
timeout 60 gh api repos/dreamstaticsounds/Noisestorm/releases/tags/v1.1.28 \
  --jq '.assets[] | "\(.name) \(.size) \(.digest)"' | sort
for f in sdk/plugins/Noisestorm/dist/*.zip; do echo "$(sha256sum "$f" | cut -d' ' -f1) $(basename "$f")"; done | sort
timeout 60 gh release view v1.1.28 --repo dreamstaticsounds/Noisestorm --json isDraft,isPrerelease,tagName --jq '.'
```

Expected: three asset lines; each asset's `sha256:<hash>` equals the matching local `sha256sum`; names unchanged; `{"isDraft":false,"isPrerelease":false,"tagName":"v1.1.28"}`. If the API prints `digest` as `null` (field not populated on this gh/API version), fall back to downloading each asset with `gh release download --clobber` into a scratch dir and `sha256sum`-comparing it to the local dist file instead — the proof obligation is byte equality either way.

- [ ] **Step 5: Prove the source URL in the notes actually resolves for an outsider**

```bash
timeout 30 curl -s -o /dev/null -w "%{http_code}\n" -L https://github.com/dreamstaticsounds/Noisestorm
timeout 30 curl -s -o /dev/null -w "%{http_code}\n" -L https://github.com/dreamstaticsounds/Noisestorm/blob/master/THIRD-PARTY.md
```

Expected: `200` and `200`.

---

### Task 5: Final state check

**Files:** none.

**Interfaces:**
- Consumes: Tasks 1–4.
- Produces: the final report to the human partner.

- [ ] **Step 1: Run the full state check**

```bash
git status --porcelain
git log --oneline -4
timeout 30 gh repo view dreamstaticsounds/Noisestorm --json visibility --jq .visibility
timeout 60 gh release view v1.1.28 --repo dreamstaticsounds/Noisestorm \
  --json tagName,isDraft,assets --jq '{tag:.tagName,draft:.isDraft,n:(.assets|length),names:[.assets[].name]}'
grep -c 'Corresponding Source' /tmp/opencode/published-notes.md
grep -c 'github.com/dreamstaticsounds/Noisestorm' /tmp/opencode/zip-readme.md
cmp -s /tmp/opencode/not-noisestorm-1.1.28-mpc/THIRD-PARTY.md THIRD-PARTY.md && echo NOTICES_VERIFIED
```

Expected: empty `status`; four commits newest-first (`docs: third-party notices…`, `Build: ship THIRD-PARTY.md…`, `docs: plan — push master in Task 4…`, `docs: ship-licence design and plan`); `PUBLIC`; `draft:false`, `n:3` with the three known names; `1`; `1`; `NOTICES_VERIFIED`.

- [ ] **Step 2: Report to the human partner**

Summarise: the three gaps closed, the binaries' hashes before/after, the visibility flip, and the three replaced assets.
