# Ship the GPL Inside the 1.1.28 Packages — Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Rebuild the three 1.1.28 packages so each carries `GPL-3.0` manifests and a copy of the GPL-3.0 `LICENSE` inside its plugin folder, replace the three assets on the published release, and re-point the tag so the source archive matches.

**Architecture:** One line added to our own `build-sdk.sh` copies the repo `LICENSE` into the deploy folder; `package.py` (which zips the whole deploy folder) and `classic_zips.py` (which `copytree`s it) then both carry it with no change to the vendored SDK. Binaries are verified unchanged by sha256 before and after.

**Tech Stack:** bash, git 2.53, Python 3 build scripts, `gh` CLI v2.46.

**Spec:** `docs/superpowers/specs/2026-12-09-ship-license-in-packages-design.md`

## Global Constraints

- **No vendored SDK changes.** `vendor/mpc-plugin-builder-sdk` (a pinned submodule) is not edited; only our own `build-sdk.sh` changes.
- **Binaries must be byte-identical.** Every `noisestorm-arm32.so` / `noisestorm-arm64.so` in the new packages must have the same sha256 as in the current packages.
- **Exactly three assets remain on the release**, same filenames, all replaced (`--clobber`), none added or removed; release stays `isDraft=false`, `isPrerelease=false`, tag `v1.1.28`.
- **`LICENSE` inside each package must be byte-identical to the repository's `LICENSE`**, and every `plugin.json` (plus the per-arch `mpc-plugin.json`) must read `"license": "GPL-3.0"`.
- **The build gate must be green** before anything is uploaded: `./build-sdk.sh package` exits 0 with `Result: PASS  (19 passed, 0 warnings, 0 failures)`.
- Final state: `git status` empty, and `HEAD` == local tag == remote `master` == remote tag peeled.

## Review Focus

1. **The `build-sdk.sh` edit breaks the build.** Expected: `bash -n` parses it, `./build-sdk.sh package` exits 0, and the gate still prints `Result: PASS  (19 passed, 0 warnings, 0 failures)`. → Task 1 Step 3, Task 2 Step 2.
2. **The licence never actually reaches the packages** (the copy lands in the wrong folder, or a packager filters it). Expected: all three zips contain `<plugin-folder>/LICENSE` and it `cmp`s identical to the repo's `LICENSE`. → Task 2 Steps 4–5.
3. **The rebuild changes the binaries.** Expected: sha256 of each `.so` in each new zip equals the value captured from the current zips before they are overwritten. → Task 2 Steps 1 and 6.
4. **The asset replacement goes wrong** — fewer/more than three assets, wrong names, release flipped to draft, or an upload that silently fails. Expected: `gh release view` reports exactly the three known filenames, three new non-zero sizes, `isDraft=false`, `isPrerelease=false`. → Task 3 Steps 2–3.
5. **The second tag move leaves local and remote disagreeing.** Expected: `HEAD` == local `v1.1.28^{commit}` == remote `refs/heads/master` == remote `refs/tags/v1.1.28^{}`. → Task 4 Steps 2–3.

---

### Task 1: Make the build ship the licence, and commit the source change

**Files:**
- Modify: `build-sdk.sh` (one added copy step, after the Presets block)
- Create: commit containing `docs/superpowers/specs/2026-12-09-ship-license-in-packages-design.md` and `docs/superpowers/plans/2026-12-09-ship-license-in-packages.md`

**Interfaces:**
- Produces: a build that places `LICENSE` in the deploy folder; a clean tree for the later tag move.

- [ ] **Step 1: Prove the current packages lack the licence (RED)**

```bash
for z in noisestorm-1.1.28-mpc.zip Noisestorm-1.1.28-mpc-armv7.zip Noisestorm-1.1.28-mpc-aarch64.zip; do
  printf "%-34s LICENSE:%s  MIT-license-field:%s\n" "$z" \
    "$(unzip -l "sdk/plugins/Noisestorm/dist/$z" | grep -c "/LICENSE$")" \
    "$(unzip -p "sdk/plugins/Noisestorm/dist/$z" "*/plugin.json" 2>/dev/null | grep -c '"license": "MIT"')"
done
```

Expected: `LICENSE:0` and `MIT-license-field:1` for all three — the defect this task fixes.

- [ ] **Step 2: Add the copy step to `build-sdk.sh`**

Immediately after the `if [ -d "$PROJ/Presets" ]; … fi` block (which defines and uses `$DEPLOY`), insert:

```bash
# ship a copy of the licence with the program: package.py zips everything in the
# deploy folder and classic_zips.py copytree's it, so it rides along both paths.
cp "$here/LICENSE" "$DEPLOY/LICENSE"
```

- [ ] **Step 3: Prove the script still parses and the step is present (GREEN)**

```bash
bash -n build-sdk.sh && echo SYNTAX_OK
grep -n 'cp "\$here/LICENSE" "\$DEPLOY/LICENSE"' build-sdk.sh
grep -n "LICENSE" build-sdk.sh
```

Expected: `SYNTAX_OK`, and the copy line appears once, inside the packaging path (after `$DEPLOY` is defined and before `package.py` runs).

- [ ] **Step 4: Commit the source change, then the two documents**

```bash
git add build-sdk.sh
git commit -m "Build: ship LICENSE inside the deployed plugin folder"
git show --stat --oneline HEAD
git add docs/superpowers/specs/2026-12-09-ship-license-in-packages-design.md docs/superpowers/plans/2026-12-09-ship-license-in-packages.md
git commit -m "docs: ship-licence design and plan"
git status --porcelain
git log --oneline -3
```

Expected: first commit touches only `build-sdk.sh`; second only the two docs; status empty; log newest-first `docs: ship-licence design and plan`, `Build: ship LICENSE …`, `docs: correct plan scope contradiction …`.

---

### Task 2: Rebuild and prove the packages carry the licence

**Files:**
- Overwrite (gitignored): the three zips in `sdk/plugins/Noisestorm/dist/`
- Side effect (gitignored): `sdk/plugins/Noisestorm/build/`, `__pycache__/`

**Interfaces:**
- Consumes: Task 1's `build-sdk.sh`; the current zips (for the before/after binary comparison).
- Produces: three zips ready to upload, with their `.so` hashes proven unchanged.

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
cat /tmp/opencode/so-before.txt
```

Expected: `2`, `1`, `1` `.so` files respectively, and `wc -l` prints `4` — four hash lines total. (`*.so` rather than per-arch names: `unzip` exits non-zero when a pattern matches nothing, which would abort a single-arch package's extraction.)

- [ ] **Step 2: Rebuild the combined package**

Run: `./build-sdk.sh package > /tmp/opencode/package2.log 2>&1; echo "exit=$?"`
Expected: `exit=0`, and `grep -E "^Result:" /tmp/opencode/package2.log` prints `Result: PASS  (19 passed, 0 warnings, 0 failures)`.

- [ ] **Step 3: Rebuild the two per-architecture packages**

Run: `python3 tools/classic_zips.py > /tmp/opencode/classic-zips2.log 2>&1; echo "exit=$?"`
Expected: `exit=0`.

- [ ] **Step 4: Prove `LICENSE` is inside every package and is the repo's file**

```bash
for z in noisestorm-1.1.28-mpc Noisestorm-1.1.28-mpc-armv7 Noisestorm-1.1.28-mpc-aarch64; do
  rm -rf "/tmp/opencode/lic-$z"; mkdir -p "/tmp/opencode/lic-$z"
  unzip -o -j -q "sdk/plugins/Noisestorm/dist/$z.zip" "*/LICENSE" -d "/tmp/opencode/lic-$z"
  echo "--- $z ---"; ls "/tmp/opencode/lic-$z"
  for f in "/tmp/opencode/lic-$z"/*; do cmp -s "$f" LICENSE && echo "IDENTICAL to repo LICENSE" || { echo "MISMATCH: $f"; exit 1; }; done
done
```

Expected: exactly one file per zip, each `IDENTICAL to repo LICENSE`.

- [ ] **Step 5: Prove every manifest now says GPL-3.0**

```bash
for z in noisestorm-1.1.28-mpc Noisestorm-1.1.28-mpc-armv7 Noisestorm-1.1.28-mpc-aarch64; do
  echo "--- $z ---"
  unzip -p "sdk/plugins/Noisestorm/dist/$z.zip" "*/plugin.json" | grep '"license"'
  unzip -p "sdk/plugins/Noisestorm/dist/$z.zip" "*/mpc-plugin.json" 2>/dev/null | grep '"license"' || echo "(no mpc-plugin.json in this package)"
  unzip -p "sdk/plugins/Noisestorm/dist/$z.zip" "*/plugin.json" | grep -c '"license": "MIT"' || true
done
```

Expected: every `plugin.json` shows `"license": "GPL-3.0"`; the per-arch packages' `mpc-plugin.json` also shows `GPL-3.0`; the MIT count is `0` everywhere.

- [ ] **Step 6: Prove the binaries did not change**

```bash
rm -rf /tmp/opencode/so-after; mkdir -p /tmp/opencode/so-after
for z in noisestorm-1.1.28-mpc Noisestorm-1.1.28-mpc-armv7 Noisestorm-1.1.28-mpc-aarch64; do
  d="/tmp/opencode/so-after/$z"; mkdir -p "$d"
  unzip -o -j -q "sdk/plugins/Noisestorm/dist/$z.zip" "*.so" -d "$d" || true
done
find /tmp/opencode/so-after -name "*.so" -exec sha256sum {} \; | sed 's|/tmp/opencode/so-after/|/tmp/opencode/so-before/|' | sort > /tmp/opencode/so-after.txt
diff /tmp/opencode/so-before.txt /tmp/opencode/so-after.txt && echo BINARIES_UNCHANGED
```

Expected: `BINARIES_UNCHANGED` — no diff at all, all four hashes identical.

- [ ] **Step 7: Prove the per-architecture packages still pass their own checksum manifest**

`release.py` regenerates `SHA256SUMS` from the staged folder, so it must now list the new `LICENSE`; if it did not, the package would fail its own integrity check.

```bash
for z in Noisestorm-1.1.28-mpc-armv7 Noisestorm-1.1.28-mpc-aarch64; do
  rm -rf "/tmp/opencode/sums-$z"; mkdir -p "/tmp/opencode/sums-$z"
  unzip -o -q "sdk/plugins/Noisestorm/dist/$z.zip" -d "/tmp/opencode/sums-$z"
  root=$(dirname "$(find "/tmp/opencode/sums-$z" -name SHA256SUMS | head -1)")
  echo "--- $z ---"
  grep -c "LICENSE" "$root/SHA256SUMS" || { echo "LICENSE not listed in SHA256SUMS"; exit 1; }
  (cd "$root" && sha256sum -c --quiet SHA256SUMS && echo CHECKSUMS_OK)
done
```

Expected: `LICENSE` listed (count ≥ 1) and `CHECKSUMS_OK` for both per-arch packages. The combined zip has no `SHA256SUMS` (it ships `INSTALL.txt` instead), so it is not checked here.

---

### Task 3: Replace the three assets on the release

**Files:** none in the repo — this mutates the published release.

**Interfaces:**
- Consumes: the three rebuilt zips from Task 2.
- Produces: an updated release, verified in Task 4.

- [ ] **Step 1: Replace all three assets**

```bash
gh release upload v1.1.28 --repo dreamstaticsounds/Noisestorm --clobber \
  "sdk/plugins/Noisestorm/dist/noisestorm-1.1.28-mpc.zip" \
  "sdk/plugins/Noisestorm/dist/Noisestorm-1.1.28-mpc-armv7.zip" \
  "sdk/plugins/Noisestorm/dist/Noisestorm-1.1.28-mpc-aarch64.zip"
echo "exit=$?"
```

Expected: exit 0, three uploads. If any fails, stop — do not proceed with a partially updated release.

- [ ] **Step 2: Prove the release now has exactly three correctly-named assets**

```bash
timeout 60 gh release view v1.1.28 --repo dreamstaticsounds/Noisestorm --json tagName,isDraft,isPrerelease,assets > /tmp/opencode/assets-after.json
grep -o '"name":"[^"]*"' /tmp/opencode/assets-after.json
grep -o '"size":[0-9]*' /tmp/opencode/assets-after.json
grep -o '"name":' /tmp/opencode/assets-after.json | wc -l
grep -q '"isDraft":false' /tmp/opencode/assets-after.json && grep -q '"isPrerelease":false' /tmp/opencode/assets-after.json && echo RELEASE_STILL_PUBLIC
```

Expected: the three known filenames, three non-zero sizes, count `3`, `RELEASE_STILL_PUBLIC`.

- [ ] **Step 3: Prove the uploaded bytes match what is on disk**

```bash
timeout 60 gh release view v1.1.28 --repo dreamstaticsounds/Noisestorm --json assets --jq '[.assets[].size] | sort | join(",")'
for z in noisestorm-1.1.28-mpc.zip Noisestorm-1.1.28-mpc-armv7.zip Noisestorm-1.1.28-mpc-aarch64.zip; do stat -c %s "sdk/plugins/Noisestorm/dist/$z"; done | sort -n | paste -sd,
```

Expected: the two comma-lists are identical string-for-string.

---

### Task 4: Move the tag, add the notes clause, and verify everything

**Files:**
- Move: tag `v1.1.28` (local + remote) to the new HEAD
- Modify: `/tmp/opencode/release-notes-1.1.28.md` (outside the repo)

**Interfaces:**
- Consumes: Task 1's commits, Task 3's replaced assets.
- Produces: the final state reported to the human partner.

- [ ] **Step 1: Add the licence clause to the notes and apply it**

Append to the existing `## License` section of `/tmp/opencode/release-notes-1.1.28.md`:

> A copy of the licence ships inside each package, next to `plugin.json`.

Then:

```bash
gh release edit v1.1.28 --repo dreamstaticsounds/Noisestorm --notes-file /tmp/opencode/release-notes-1.1.28.md
timeout 60 gh release view v1.1.28 --repo dreamstaticsounds/Noisestorm --json body --jq .body > /tmp/opencode/published-notes.md
grep -q "ships inside each package" /tmp/opencode/published-notes.md && echo NOTES_CLAUSE_OK
grep -q "54-preset" /tmp/opencode/published-notes.md && ! grep -q "55-preset" /tmp/opencode/published-notes.md && echo NOTES_STILL_CORRECT
```

Expected: `NOTES_CLAUSE_OK` and `NOTES_STILL_CORRECT`.

- [ ] **Step 2: Re-point the tag, force-push it, and push `master`**

```bash
git tag -f v1.1.28 -m "Noisestorm 1.1.28"
git rev-parse v1.1.28^{commit}
git rev-parse HEAD
timeout 120 git push -f origin v1.1.28
timeout 120 git push origin master
```

Expected: tag and HEAD print the same SHA; `+ <old>...<new> v1.1.28 -> v1.1.28 (forced update)`, exit 0; then `master -> master`, exit 0.

**The branch push is required, not optional.** Pushing only the tag leaves `origin/master` behind while the tag moves ahead — anyone pulling `master` then gets pre-change source. This plan originally omitted it and Step 3's four-way check is what caught it; corrected after review.

- [ ] **Step 3: Prove local and remote agree everywhere**

```bash
echo "HEAD:            $(git rev-parse HEAD)"
echo "tag (local):     $(git rev-parse v1.1.28^{commit})"
echo "master (remote): $(timeout 30 git ls-remote origin refs/heads/master | cut -f1)"
echo "tag (remote):    $(timeout 30 git ls-remote origin refs/tags/v1.1.28^{} | cut -f1)"
```

Expected: all four lines identical.

- [ ] **Step 4: Final state check**

```bash
git status --porcelain
git log --oneline -6
bash /tmp/opencode/check-license.sh
timeout 30 gh repo view dreamstaticsounds/Noisestorm --json visibility --jq .visibility
```

Expected: empty status; **seven** commits newest-first (`docs: ship-licence design and plan`, `Build: ship LICENSE …`, `docs: correct plan scope contradiction …`, `docs: relicense design and plan`, `License: MIT -> GPL-3.0-only`, `docs: release 1.1.28 design and plan`, `Initial commit: Noisestorm 1.1.28 …`); `LICENSE_OK`; `PRIVATE`. *(This originally said six, omitting the Initial commit — corrected after review; count with `git rev-list --all --count`, not the length of `git log --oneline -6`.)*
