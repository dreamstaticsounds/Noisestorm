# Open MPC Catalog Submission (Noisestorm Listing) Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** List Noisestorm in the Open MPC Catalog: fix `source_repo` in the generated manifest, re-ship the two per-arch zips, record the hardware tests, and open the one-file registry PR to `open-mpc/mpc-vst-plugins`.

**Architecture:** Three surfaces — this repo's zip generator (`tools/classic_zips.py`) gains the `--repo` flag it never passed; this repo's root gains `tested.json` (the Verified-tier claim); the fork `dreamstaticsounds/mpc-vst-plugins` gains `catalog/plugins/noisestorm.json` and a PR. The vendored `third_party/mpc-vst-plugins` copy is a local checker only and is never edited.

**Tech Stack:** Python 3 (stdlib), git/GitHub CLI, the catalog's own `catalog_check.py` / `catalog_build.py` as test harnesses.

**Spec:** `docs/superpowers/specs/2026-12-13-mpc-catalog-submission-design.md`

## Global Constraints

- Binaries byte-identical: `noisestorm-arm32.so` sha256 `6f0db9f8b0a587d3b6dcfe1abf47b89e4806bb975fbb49cfc4349384e6faad27`, `noisestorm-arm64.so` sha256 `6ef5d6944974ce831e1f8a17aa9ac764b9523a1e766e0af78d575701b618a621` (baseline also at `/tmp/opencode/so-before.txt`).
- No edits inside `vendor/` or `third_party/`. Tag `v1.1.28` is not moved. The release keeps exactly 3 assets with unchanged filenames.
- Only the two per-arch zips change (the combined zip has no `mpc-plugin.json` — verified, count 0).
- US spelling ("license") in all new/edited text.
- `tested.json` values pinned by the design: version `1.1.28`, firmware `3.10.1`, date `2026-12-12`, devices `Akai Force` and `MPC Live 3 (Gen2)` (the string `Gen2` must appear in the Live 3 device field).
- Registry entry pinned by the design (exact JSON in Task 4).
- `master` pushed and clean at the end; `HEAD == origin/master`.

## Review Focus

The spec's failure modes no single task's happy path exercises — checked deliberately:

1. **The fix lands as a hand-patched zip instead of in the generator** (next release silently regresses; PR CI re-checks the *release*, not our disk). → Task 1 Step 5 re-runs `classic_zips.py` from scratch and re-checks the *freshly generated* zip, and Step 8 greps the committed `classic_zips.py` for `--repo`.
2. **`asset_pattern` matches the wrong asset, or the aarch64 sibling fails the same-version/same-uid rule** (listing shows no download or drops Gen2). → Task 1 Step 4 checks BOTH zips with `--expect-id/--expect-repo`; Task 4 Step 6 runs an `fnmatch` proving `*-mpc-armv7.zip` matches the armv7 asset and not the combined zip.
3. **`tested.json` device naming fails to earn Gen2** (`Gen2` absent from the device string → Live 3 test silently counts as Gen1 only). → Task 3 Step 3 greps for `Gen2` in the Live 3 entry and asserts both entries parse.
4. **Screenshot URL dead or not pinned** (card shows a broken image; spec requires pinned-to-tag raw https). → Task 4 Step 5 curls the exact URL for HTTP 200.
5. **Fork out of sync with `open-mpc/main`** (PR carries unrelated diffs or conflicts). → Task 4 Step 4 proves `git diff --stat open-mpc/main..HEAD` shows exactly one file.

---

### Task 1: Fix `source_repo` at the generator and prove the zips pass the catalog checker

**Files:**
- Modify: `tools/classic_zips.py:105-113` (the `release.py` invocation)

**Interfaces:**
- Consumes: `third_party/mpc-vst-plugins/tools/release.py`'s existing `--repo REPO` flag (verified: `--repo owner/name`, source repo for the catalog manifest).
- Produces: two zips in `sdk/plugins/Noisestorm/dist/` whose `mpc-plugin.json` has `"source_repo": "dreamstaticsounds/Noisestorm"`, passing `catalog_check.py --catalog --expect-id noisestorm --expect-repo dreamstaticsounds/Noisestorm`. Task 2 consumes these zips.

- [ ] **Step 1: RED — the shipped zip fails the catalog check exactly as the spec says**

```bash
cd "/home/dream/Dream Static Sounds/Development/Noisestorm/Noisestorm"
python3 third_party/mpc-vst-plugins/tools/catalog_check.py \
  sdk/plugins/Noisestorm/dist/Noisestorm-1.1.28-mpc-armv7.zip \
  --catalog --expect-id noisestorm --expect-repo dreamstaticsounds/Noisestorm
grep -c '"--repo"' tools/classic_zips.py
```

Expected: checker prints `error: manifest has no source_repo` (exit 1); grep prints `0`.

- [ ] **Step 2: Add `--repo` to the `release.py` call in `tools/classic_zips.py`**

In the `cmd = [sys.executable, RELEASE, ...]` list, insert one element pair after `"--user-data", "Content/noisetables",`:

```python
                   "--repo", "dreamstaticsounds/Noisestorm",
```

Leave `"--license", "GPL-3.0-only",` and everything else untouched.

- [ ] **Step 3: Regenerate only the per-arch zips**

Run: `python3 tools/classic_zips.py`
Expected: `== armv7 (noisestorm-arm32.so)` and `== aarch64 (noisestorm-arm64.so)` sections, final lines naming both `Noisestorm-1.1.28-mpc-armv7.zip` and `Noisestorm-1.1.28-mpc-aarch64.zip`, exit 0. (The combined zip is untouched by this script.)

- [ ] **Step 4: GREEN — both fresh zips pass the checker with registry-match flags**

```bash
for z in Noisestorm-1.1.28-mpc-armv7 Noisestorm-1.1.28-mpc-aarch64; do
  python3 third_party/mpc-vst-plugins/tools/catalog_check.py \
    "sdk/plugins/Noisestorm/dist/$z.zip" \
    --catalog --expect-id noisestorm --expect-repo dreamstaticsounds/Noisestorm || exit 1
done
unzip -p sdk/plugins/Noisestorm/dist/Noisestorm-1.1.28-mpc-armv7.zip '*/mpc-plugin.json' | grep '"source_repo"'
```

Expected: each zip prints `OK: noisestorm 1.1.28 (0 warnings)`; grep prints `"source_repo": "dreamstaticsounds/Noisestorm"`.

- [ ] **Step 5: Prove the binaries did not change (rebuild-from-scratch check)**

```bash
rm -rf /tmp/opencode/so-task1; mkdir -p /tmp/opencode/so-task1
for z in Noisestorm-1.1.28-mpc-armv7 Noisestorm-1.1.28-mpc-aarch64; do
  d="/tmp/opencode/so-task1/$z"; mkdir -p "$d"
  unzip -o -j -q "sdk/plugins/Noisestorm/dist/$z.zip" "*.so" -d "$d"
done
find /tmp/opencode/so-task1 -name "*.so" -exec sha256sum {} \; \
  | sed 's|/tmp/opencode/so-task1/|/tmp/opencode/so-before/|' | sort > /tmp/opencode/so-task1.txt
diff <(grep 'Noisestorm-1.1.28-mpc-' /tmp/opencode/so-before.txt) /tmp/opencode/so-task1.txt && echo BINARIES_UNCHANGED
```

Expected: `BINARIES_UNCHANGED` (the baseline's two per-arch lines vs the two just extracted; the combined-zip copies of the same `.so` files are excluded by the `grep`).

- [ ] **Step 6: Also check the SHA256SUMS of the regenerated zips still verify**

```bash
for z in Noisestorm-1.1.28-mpc-armv7 Noisestorm-1.1.28-mpc-aarch64; do
  rm -rf "/tmp/opencode/s1-$z"; mkdir -p "/tmp/opencode/s1-$z"
  unzip -o -q "sdk/plugins/Noisestorm/dist/$z.zip" -d "/tmp/opencode/s1-$z"
  root=$(dirname "$(find "/tmp/opencode/s1-$z" -name SHA256SUMS | head -1)")
  (cd "$root" && sha256sum -c --quiet SHA256SUMS) || exit 1
  grep -c 'mpc-plugin.json' "$root/SHA256SUMS"
done; echo CHECKSUMS_OK
```

Expected: `1` per zip, then `CHECKSUMS_OK`.

- [ ] **Step 7: Working tree check (submodule patch re-applied by any build must be reverted if present)**

```bash
git -C vendor/mpc-plugin-builder-sdk checkout -- framework/mpc_plugin.h 2>/dev/null
git status --porcelain
```

Expected: only ` M tools/classic_zips.py` (classic_zips runs `release.py`, which does not touch the submodule; the line is a safety net).

- [ ] **Step 8: Commit**

```bash
git add tools/classic_zips.py
git commit -m "Catalog: record source_repo in the release manifest"
```

Expected: one commit, clean tree apart from nothing.

---

### Task 2: Replace the two per-arch assets on release v1.1.28

**Files:** none in the repo — mutates the published release.

**Interfaces:**
- Consumes: Task 1's two zips (only their bytes changed; the combined zip's asset is left alone).
- Produces: release assets whose digests equal disk; Task 4's CI re-check depends on this.

- [ ] **Step 1: RED — published digests differ from disk (the zips just changed)**

```bash
cd "/home/dream/Dream Static Sounds/Development/Noisestorm/Noisestorm"
for f in sdk/plugins/Noisestorm/dist/Noisestorm-1.1.28-mpc-armv7.zip sdk/plugins/Noisestorm/dist/Noisestorm-1.1.28-mpc-aarch64.zip; do
  h=$(sha256sum "$f" | cut -d' ' -f1); b=$(basename "$f")
  pub=$(timeout 60 gh api repos/dreamstaticsounds/Noisestorm/releases/tags/v1.1.28 --jq ".assets[]|select(.name==\"$b\")|.digest")
  echo "$b published=$pub local=sha256:$h match=$([ "$pub" = "sha256:$h" ] && echo yes || echo no)"
done
```

Expected: both lines `match=no` (Task 1 rebuilt them).

- [ ] **Step 2: Upload the two changed zips with `--clobber`**

```bash
timeout 600 gh release upload v1.1.28 --repo dreamstaticsounds/Noisestorm --clobber \
  sdk/plugins/Noisestorm/dist/Noisestorm-1.1.28-mpc-armv7.zip \
  sdk/plugins/Noisestorm/dist/Noisestorm-1.1.28-mpc-aarch64.zip
echo "exit=$?"
```

Expected: `exit=0`, no error text.

- [ ] **Step 3: GREEN — all three assets' digests equal disk, flags unchanged**

```bash
timeout 60 gh api repos/dreamstaticsounds/Noisestorm/releases/tags/v1.1.28 --jq '.assets[] | "\(.name) \(.digest)"' | sort
for f in sdk/plugins/Noisestorm/dist/*.zip; do echo "$(basename "$f") sha256:$(sha256sum "$f"|cut -d' ' -f1)"; done | sort
timeout 60 gh release view v1.1.28 --repo dreamstaticsounds/Noisestorm --json isDraft,isPrerelease,tagName,assets --jq '{tag:.tagName,draft:.isDraft,pre:.isPrerelease,n:(.assets|length)}'
```

Expected: the two lists match line-for-line; `{...,"n":3}` with `draft:false, pre:false, tag:"v1.1.28"`.

---

### Task 3: Record the hardware tests (`tested.json`)

**Files:**
- Create: `tested.json` (repo root, default branch)

**Interfaces:**
- Consumes: release `v1.1.28` (must be the newest stable — it is).
- Produces: the Verified-tier claim; nightly build reads it from the default branch root. Values pinned by the design doc.

- [ ] **Step 1: RED — no tested.json exists**

Run: `test -f tested.json && echo EXISTS || echo MISSING`
Expected: `MISSING`

- [ ] **Step 2: Write `tested.json` at the repo root**

```json
[
  { "version": "1.1.28", "device": "Akai Force", "firmware": "3.10.1", "date": "2026-12-12" },
  { "version": "1.1.28", "device": "MPC Live 3 (Gen2)", "firmware": "3.10.1", "date": "2026-12-12" }
]
```

- [ ] **Step 3: GREEN — parse it and assert the badge-critical fields**

```bash
python3 - <<'EOF'
import json
t = json.load(open('tested.json'))
assert len(t) == 2, t
assert all(e['version'] == '1.1.28' and e['firmware'] == '3.10.1' and e['date'] == '2026-12-12' for e in t), t
assert any('Gen2' in e['device'] for e in t), t
assert any(e['device'] == 'Akai Force' for e in t), t
print('TESTED_OK')
EOF
grep -c 'Gen2' tested.json
```

Expected: `TESTED_OK`, then `1`.

- [ ] **Step 4: Commit both this and Task 1's commit, push, and prove sync**

```bash
git add tested.json
git commit -m "Catalog: record Force and Live 3 hardware tests for 1.1.28"
timeout 120 git push origin master
test "$(git rev-parse HEAD)" = "$(timeout 30 git ls-remote origin refs/heads/master | cut -f1)" && echo IN_SYNC
git status --porcelain; echo "(empty = clean)"
```

Expected: `IN_SYNC`, clean status.

---

### Task 4: Registry entry PR to `open-mpc/mpc-vst-plugins`

**Files:**
- Create (in fork clone, NOT this repo): `catalog/plugins/noisestorm.json`

**Interfaces:**
- Consumes: Task 1's `source_repo` (manifest `repo` field must equal it), Task 3's pushed `tested.json`, release `v1.1.28`.
- Produces: an open PR; Task 5 verifies it.

- [ ] **Step 1: RED — fork has no noisestorm entry and is behind upstream**

```bash
timeout 30 gh api repos/dreamstaticsounds/mpc-vst-plugins/contents/catalog/plugins --jq '.[].name' | grep -c noisestorm || true
timeout 30 gh repo sync dreamstaticsounds/mpc-vst-plugins
```

Expected: `0`, then `✓ Synced ...`.

- [ ] **Step 2: Clone the fork and branch off `open-mpc/main`**

```bash
rm -rf /tmp/opencode/mpc-vst-plugins-pr
timeout 300 gh repo clone dreamstaticsounds/mpc-vst-plugins /tmp/opencode/mpc-vst-plugins-pr
cd /tmp/opencode/mpc-vst-plugins-pr
git remote add upstream https://github.com/open-mpc/mpc-vst-plugins.git
git fetch upstream main
git checkout -b add-noisestorm upstream/main
```

Expected: `Switched to a new branch 'add-noisestorm'`.

- [ ] **Step 3: Write `catalog/plugins/noisestorm.json` with exactly the design's entry**

```json
{ "id": "noisestorm", "name": "Noisestorm", "author": "Dream Static Sounds",
  "repo": "dreamstaticsounds/Noisestorm", "kind": "instrument", "license": "GPL-3.0-only",
  "summary": "3-layer noise instrument: drop any raw file in as a scrolling noisetable, with per-layer shaper/stretcher, twin filter, matrix, four LFOs and the Synthdrums FX chain.",
  "style": "synth", "tags": ["noise", "wavetable", "morph"],
  "screenshot": "https://raw.githubusercontent.com/dreamstaticsounds/Noisestorm/v1.1.28/Screenshots/1.1.28/CAPTURE_20261128_172646.png",
  "asset_pattern": "*-mpc-armv7.zip" }
```

- [ ] **Step 4: Prove the branch diff is exactly this one file**

```bash
git status --porcelain
git diff --stat upstream/main..HEAD
```

Expected: `catalog/plugins/noisestorm.json | ...` only — one file changed.

- [ ] **Step 5: Run the catalog's own checks (registry + portable layout, what PR CI runs)**

```bash
python3 tools/catalog_build.py --check-registry; echo "exit=$?"
cd "/home/dream/Dream Static Sounds/Development/Noisestorm/Noisestorm"
for z in Noisestorm-1.1.28-mpc-armv7 Noisestorm-1.1.28-mpc-aarch64; do
  python3 third_party/mpc-vst-plugins/tools/catalog_check.py \
    "sdk/plugins/Noisestorm/dist/$z.zip" \
    --catalog --require-portable --expect-id noisestorm --expect-repo dreamstaticsounds/Noisestorm || exit 1
done
```

Expected: `exit=0` from `--check-registry`; each zip prints `OK: noisestorm 1.1.28 (0 warnings)`. The full CI build (`catalog_build.py --require-portable noisestorm`, which fetches releases) runs on the PR in Step 9 — stop and report if it fails.

- [ ] **Step 6: Prove `asset_pattern` matches the right assets and the screenshot URL is live**

```bash
python3 - <<'EOF'
from fnmatch import fnmatch
assets = ['noisestorm-1.1.28-mpc.zip', 'Noisestorm-1.1.28-mpc-armv7.zip', 'Noisestorm-1.1.28-mpc-aarch64.zip']
pat = '*-mpc-armv7.zip'
matched = [a for a in assets if fnmatch(a, pat)]
assert matched == ['Noisestorm-1.1.28-mpc-armv7.zip'], matched
print('PATTERN_OK', matched)
EOF
timeout 30 curl -s -o /dev/null -w "%{http_code}\n" -L "https://raw.githubusercontent.com/dreamstaticsounds/Noisestorm/v1.1.28/Screenshots/1.1.28/CAPTURE_20261128_172646.png"
```

Expected: `PATTERN_OK ['Noisestorm-1.1.28-mpc-armv7.zip']`, then `200`.

- [ ] **Step 7: Read the fork's PR template and commit**

```bash
cat .github/pull_request_template.md
git add catalog/plugins/noisestorm.json
git commit -m "List Noisestorm by Dream Static Sounds"
```

Expected: commit created; the template is read so the PR body in Step 8 fills its sections (per the repo's docs-sync rule, state "no docs needed" if the template asks and no docs changed).

- [ ] **Step 8: Push the branch and open the PR**

```bash
timeout 120 git push -u origin add-noisestorm
timeout 120 gh pr create --repo open-mpc/mpc-vst-plugins --base main --head dreamstaticsounds:add-noisestorm \
  --title "Add Noisestorm by Dream Static Sounds" \
  --body "<body assembled from the template: what/why, release v1.1.28 passes catalog_check with 0 warnings, tested.json records Force + Live 3 on 3.10.1 (2026-12-12), no docs needed>"
```

Expected: PR URL printed.

- [ ] **Step 9: Watch CI on the PR until it finishes**

Run: `timeout 900 gh pr checks --repo open-mpc/mpc-vst-plugins --watch <pr-number>` (get number from the URL in Step 8; if `gh pr checks` has no runs yet, poll once a minute up to the timeout).
Expected: all checks green. If a check fails, stop and report the failure text — do not force-merge or re-run blindly.

---

### Task 5: Final state check

**Files:** none — verification only.

**Interfaces:**
- Consumes: Tasks 1-4 artifacts (commits, pushed release, pushed `tested.json`, open PR).

- [ ] **Step 1: Repo state**

```bash
cd "/home/dream/Dream Static Sounds/Development/Noisestorm/Noisestorm"
test -z "$(git status --porcelain)" && echo CLEAN
test "$(git rev-parse HEAD)" = "$(timeout 30 git ls-remote origin refs/heads/master | cut -f1)" && echo IN_SYNC
timeout 30 gh repo view dreamstaticsounds/Noisestorm --json visibility --jq .visibility
git log --oneline -3
```

Expected: `CLEAN`, `IN_SYNC`, `PUBLIC`, last commits are the catalog ones.

- [ ] **Step 2: Release + tested + notice proofs**

```bash
timeout 60 gh release view v1.1.28 --repo dreamstaticsounds/Noisestorm --json assets --jq '.assets|length'
timeout 30 curl -sL https://raw.githubusercontent.com/dreamstaticsounds/Noisestorm/master/tested.json | grep -c 'Gen2'
timeout 30 curl -sL https://raw.githubusercontent.com/dreamstaticsounds/Noisestorm/master/tools/classic_zips.py | grep -c '"--repo"'
diff -q /tmp/opencode/so-task1.txt <(grep -v 'noisestorm-1.1.28-mpc/' /tmp/opencode/so-before.txt) && echo BINARIES_STILL_UNCHANGED
```

Expected: `3`, `1`, `1`, `BINARIES_STILL_UNCHANGED`.

- [ ] **Step 3: PR state**

Run: `timeout 60 gh pr list --repo open-mpc/mpc-vst-plugins --author "@me" --state open --json number,title,headRepositoryOwner --jq '.'`
Expected: one open PR titled `Add Noisestorm by Dream Static Sounds` from `dreamstaticsounds`.

- [ ] **Step 4: Ledger the run**

Append a summary line (tasks complete, any `Ruling:` notes, PR number) to `.superpowers/sdd/2026-12-13-mpc-catalog-submission/progress.md` if that ledger exists, or skip if the workspace was never created.
