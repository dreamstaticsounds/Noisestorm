# Relicense to GPL-3.0-only + Correct 1.1.28 Release Notes — Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Replace MIT with GPL-3.0-only across the repository, correct the published 1.1.28 release notes so every instruction is true of the shipped artifacts, push `master`, and re-point the `v1.1.28` tag so the release's source archive carries the new license.

**Architecture:** Two-file content swap committed to `master`, a notes rewrite applied to the existing release object, and a tag move — with explicit checks that the three uploaded zips are never touched.

**Tech Stack:** git 2.53, `gh` CLI v2.46, GNU GPL v3.0 canonical text.

**Spec:** `docs/superpowers/specs/2026-12-09-relicense-gpl3-design.md`

## Global Constraints

- **GPL-3.0-only** (not "or later"). `LICENSE` must be the verbatim GPL v3.0 text; `plugin.json` → `"license": "GPL-3.0"`.
- **The three published assets are immutable in this work.** Their sizes must still be 46,392,769 / 46,230,750 / 46,233,897 bytes at the end, and no upload/replace call may be made.
- **No README or sdk/README *factual* edits** — the deferred corrections (`55` → `54`, the `plugin-meta.xml` claim at README:88, `next to the .so` at README:103) stay out of scope. The `sdk/README.md` **Licence** section *is* in scope (it declares this project's licence and the relicense falsifies it), as is `tools/classic_zips.py`'s `--license` flag. Beyond the four license files, content changes are out of scope. (This line originally forbade sdk/README edits outright, contradicting Task 1 — corrected after review.)
- Notes must end up containing **54**, never `55-preset`; must scope `plugin-meta.xml` to the per-arch zips; must state the combined zip requires MPC OS 3.10.1+; must name `Content/noisetables/`; must carry a license line naming GPL-3.0-only for Noisestorm's own source with bundled third-party components keeping their own licenses.
- Final state: `git status` empty, `origin/master` == `refs/tags/v1.1.28^{}` == local `HEAD`.

## Review Focus

1. **GPL text is truncated or fetched from the wrong place**, shipping a partial license. Expected: `LICENSE` begins `GNU GENERAL PUBLIC LICENSE`, contains `Version 3, 29 June 2007` and `END OF TERMS AND CONDITIONS`, is 34,000–37,000 bytes, and is byte-identical (`cmp`) to whatever source it was copied from. → Task 1 Steps 1–2.
2. **A first-party MIT claim survives the swap**, so the repo declares two licenses. Expected: a whole-word `MIT` sweep of kept content returns nothing except third-party attributions (`stb_image.h`, Airwindows, VADER, `uapi/drm`, the L'Cronx pad) and this change's own process documents — specifically `sdk/README.md` no longer says "MIT, like the original" and `classic_zips.py` no longer passes `--license MIT`. → Task 1 Steps 4–5.
3. **The tag ends up somewhere other than the license commit**, or the remote disagrees with local. Expected: `git rev-parse v1.1.28^{commit}` == `git rev-parse HEAD` == `git ls-remote origin refs/heads/master` == `git ls-remote origin 'refs/tags/v1.1.28^{}'`. → Task 4 Steps 2–3.
4. **A false claim survives in the published notes** (`55`, an unscoped `plugin-meta.xml`, or `noisetables/` without `Content/`). Expected: the notes read back from the API contain `54` and no `55-preset`, name `Content/noisetables/`, and attribute `plugin-meta.xml` only to the per-arch zips. → Task 3 Step 3.
5. **The zips get modified or re-uploaded** despite the instruction. Expected: all three asset sizes unchanged and no `gh release upload` / `--clobber` / `delete` ever invoked. → Task 4 Step 4.

---

### Task 1: Replace the license in both places

**Files:**
- Modify: `LICENSE` (1,076-byte MIT → ~35 KB GPL-3.0)
- Modify: `sdk/plugins/Noisestorm/plugin.json:16` (`"license": "MIT"` → `"license": "GPL-3.0"`)
- Modify: `sdk/README.md` Licence section and `tools/classic_zips.py:110` (found during execution — see Step 4)

**Interfaces:**
- Consumes: the approved design's decision — GPL-3.0-only.
- Produces: a two-file diff that Task 2 commits.

- [ ] **Step 1: Obtain the canonical GPL-3.0 text**

```bash
if [ -f /usr/share/common-licenses/GPL-3 ]; then
  cp /usr/share/common-licenses/GPL-3 /tmp/opencode/gpl3-source.txt
else
  curl -fsSL https://www.gnu.org/licenses/gpl-3.0.txt -o /tmp/opencode/gpl3-source.txt
fi
head -1 /tmp/opencode/gpl3-source.txt; wc -c /tmp/opencode/gpl3-source.txt
```

Expected: first line `GNU GENERAL PUBLIC LICENSE`, size 34,000–37,000 bytes. If the fetch fails, stop and report — do not hand-write license text.

- [ ] **Step 2: Install it as `LICENSE` and prove it is intact**

```bash
cp /tmp/opencode/gpl3-source.txt LICENSE
cmp /tmp/opencode/gpl3-source.txt LICENSE && echo IDENTICAL
head -1 LICENSE
grep -c "Version 3, 29 June 2007" LICENSE
grep -c "END OF TERMS AND CONDITIONS" LICENSE
wc -c LICENSE
```

Expected: `IDENTICAL`, first line `GNU GENERAL PUBLIC LICENSE`, both greps ≥ 1, size 34,000–37,000.

- [ ] **Step 3: Update the manifest and prove no MIT reference remains**

```bash
python3 - <<'PY'
import json, pathlib
p = pathlib.Path("sdk/plugins/Noisestorm/plugin.json")
raw = p.read_text()
d = json.loads(raw)
assert d["license"] == "MIT", d["license"]
assert raw.count('"license": "MIT"') == 1, "unexpected extra license occurrences"
# targeted replacement, not a re-serialisation: the file has no trailing
# newline and json.dumps would add one, turning a one-line diff into two.
p.write_text(raw.replace('"license": "MIT"', '"license": "GPL-3.0"'))
print("license ->", json.loads(p.read_text())["license"])
PY
grep -n '"license"' sdk/plugins/Noisestorm/plugin.json
git diff --stat sdk/plugins/Noisestorm/plugin.json
grep -rni "MIT License\|Permission is hereby granted, free of charge\|\"license\": \"MIT\"" \
  --include="*.md" --include="*.json" --include="*.py" --include="*.sh" --include="*.txt" . \
  | grep -v "^\./vendor/\|^\./third_party/\|/build/\|/dist/\|__pycache__" || echo NO_MIT_LEFT
```

Expected: `license -> GPL-3.0`, and `NO_MIT_LEFT`.

- [ ] **Step 4: Update the two remaining first-party license declarations**

A whole-word `MIT` sweep (the Step 3 grep's `--include` list misses `.py`/`.md` files outside it, and misses whole-word matches) surfaced two first-party claims. Third-party attributions — `src/stb_image.h`, `src/engine.c` (Airwindows), `src/xyz_pad.c`/`.h` (VADER), `src/uapi/drm/*`, and the L'Cronx pad note — are correct as MIT and stay untouched.

```bash
git diff sdk/README.md tools/classic_zips.py
```

Expected after the edits: `sdk/README.md`'s `## Licence` section reads `GNU General Public License v3.0 only (see LICENSE ...)` instead of `MIT, like the original`, keeping the Steinberg trademark note and the L'Cronx (MIT) attribution; `tools/classic_zips.py` passes `"--license", "GPL-3.0"` instead of `"MIT"` (affects future builds only — the published zips are untouched).

- [ ] **Step 5: Prove no first-party MIT claim survives**

```bash
grep -rnw "MIT" . 2>/dev/null | grep -v "^\./\.git/\|^\./vendor/\|^\./third_party/\|/build/\|/dist/\|__pycache__\|^\./\.superpowers/\|^\./docs/superpowers/" || echo NO_MIT_LEFT
```

Expected: `NO_MIT_LEFT` — every remaining `MIT` in the tree is a third-party attribution, a process document describing this change, or vendored code.

---

### Task 2: Commit the license change and push `master`

**Files:**
- Create: one commit containing the four license files (`LICENSE`, `sdk/plugins/Noisestorm/plugin.json`, `sdk/README.md`, `tools/classic_zips.py`), plus one commit containing the two release documents

**Interfaces:**
- Consumes: Task 1's two modified files.
- Produces: `origin/master` at the new commit — also clearing the review's Important finding that the remote branch sat behind the tag.

- [ ] **Step 1: Stage exactly the four license files**

```bash
git add LICENSE sdk/plugins/Noisestorm/plugin.json sdk/README.md tools/classic_zips.py
git diff --cached --name-only
git diff --cached --stat
```

Expected: exactly those four paths; `LICENSE` shows a large deletion/insertion pair (MIT → GPL), the other three one-line-ish changes. Nothing from `docs/`, `vendor/`, `third_party/` or the zips.

- [ ] **Step 2: Commit the license change**

```bash
git commit -m "License: MIT -> GPL-3.0-only"
git show --stat --oneline HEAD
```

Expected: exit 0; the stat lists exactly those four paths — nothing else.

- [ ] **Step 3: Commit the two release documents too**

```bash
git add docs/superpowers/specs/2026-12-09-relicense-gpl3-design.md docs/superpowers/plans/2026-12-09-relicense-gpl3.md
git diff --cached --name-only
git commit -m "docs: relicense design and plan"
```

Expected: exactly those two paths staged, then a commit. This mirrors the established pattern from the 1.1.28 release (`docs: release 1.1.28 design and plan`) and is what keeps `git status` empty at Task 4 Step 5.

- [ ] **Step 4: Push `master`**

```bash
git push origin master
git log --oneline
```

Expected: exit 0, `master -> master`; log shows four commits, newest first: `docs: relicense design and plan`, `License: MIT -> GPL-3.0-only`, `docs: release 1.1.28 design and plan`, `Initial commit: …`.

- [ ] **Step 5: Verify the remote branch moved**

Run: `git ls-remote origin refs/heads/master`
Expected: the new HEAD's SHA, not `8e55a86`.

---

### Task 3: Rewrite and apply the release notes

**Files:**
- Overwrite: `/tmp/opencode/release-notes-1.1.28.md` (outside the repo, never committed)

**Interfaces:**
- Consumes: the fact base below (all verified this session).
- Produces: corrected notes applied to the published release.

**Fixed facts for the notes:**

- Combined zip `noisestorm-1.1.28-mpc.zip` — `.so` files under `VST/`, `INSTALL.txt`, **no** `plugin-meta.xml`; this is the package for the documented `VST2 Plugins` route; requires **MPC OS 3.10.1+** (its own `INSTALL.txt` says older MPC OS ignores the folder entirely).
- Per-arch zips `Noisestorm-1.1.28-mpc-armv7.zip` / `-aarch64.zip` — `.so` at the folder root, plus `plugin-meta.xml`, `install.sh`, `INSTALL.md`, `SHA256SUMS`; **no** `VST/` folder. Their working route is the one in their own `INSTALL.md`. They are legacy-installer packages.
- **54** presets (54 `.xpl` files; `gen_programs: 54 programs`).
- User data path: `Content/noisetables/` inside the plugin folder.
- License: Noisestorm's own source is GPL-3.0-only (see `LICENSE`); bundled third-party components keep their own licenses.

- [ ] **Step 1: Rewrite `/tmp/opencode/release-notes-1.1.28.md`**

Keep the existing structure (description → which file → install → what's in 1.1.28 → documentation) with these changes:

1. In "Which file do I need?", replace the interchangeable-packages wording with an explicit statement that the combined zip is the one for the `VST2 Plugins` route, and that the two per-arch zips are legacy-installer packages whose instructions live in their own `INSTALL.md`.
2. In "Installing", scope the `plugin-meta.xml` / `Synths` sentence to the **per-arch** zips only, and state plainly that the combined zip requires MPC OS 3.10.1 or later.
3. Change **55-preset library** to **54-preset library**.
4. Change "inside the plugin folder" for user files to `Content/noisetables/` inside the plugin folder.
5. Add a closing **License** line: Noisestorm's own source is licensed under the GNU General Public License v3.0 only (see `LICENSE`); bundled third-party components keep their own licenses.

- [ ] **Step 2: Self-check the draft before publishing it**

```bash
N=/tmp/opencode/release-notes-1.1.28.md
grep -c "54-preset" $N
! grep -q "55-preset" $N || { echo "STILL SAYS 55"; exit 1; }
grep -q "Content/noisetables/" $N || { echo "MISSING Content path"; exit 1; }
grep -q "GPL-3.0-only\|GNU General Public License v3.0" $N || { echo "MISSING license line"; exit 1; }
grep -q "MPC OS 3.10.1" $N || { echo "MISSING version floor"; exit 1; }
echo DRAFT_OK
```

Expected: `DRAFT_OK`.

- [ ] **Step 3: Apply the notes to the published release**

```bash
gh release edit v1.1.28 --repo dreamstaticsounds/Noisestorm --notes-file /tmp/opencode/release-notes-1.1.28.md
echo "exit=$?"
```

Expected: exit 0.

- [ ] **Step 4: Read the notes back from the API and re-check them**

```bash
gh release view v1.1.28 --repo dreamstaticsounds/Noisestorm --json body --jq .body > /tmp/opencode/published-notes.md
grep -c "54-preset" /tmp/opencode/published-notes.md
! grep -q "55-preset" /tmp/opencode/published-notes.md || { echo "PUBLISHED STILL SAYS 55"; exit 1; }
grep -q "Content/noisetables/" /tmp/opencode/published-notes.md || { echo "PUBLISHED MISSING Content path"; exit 1; }
grep -q "GPL" /tmp/opencode/published-notes.md || { echo "PUBLISHED MISSING license"; exit 1; }
echo PUBLISHED_NOTES_OK
```

Expected: `PUBLISHED_NOTES_OK`.

---

### Task 4: Move the tag and run the full verification

**Files:**
- Move: tag `v1.1.28` (local + remote) to the license commit

**Interfaces:**
- Consumes: Task 2's commit; Task 3's applied notes.
- Produces: the final state reported to the human partner.

- [ ] **Step 1: Re-point the tag at HEAD**

```bash
git tag -f v1.1.28 -m "Noisestorm 1.1.28"
git rev-parse v1.1.28^{commit}
git rev-parse HEAD
```

Expected: both print the same SHA (the new license commit).

- [ ] **Step 2: Force-push the tag**

Run: `git push -f origin v1.1.28`
Expected: `+ 7758acd...<new> v1.1.28 -> v1.1.28 (forced update)`, exit 0.

- [ ] **Step 3: Prove local and remote agree everywhere**

```bash
echo "HEAD:            $(git rev-parse HEAD)"
echo "tag (local):     $(git rev-parse v1.1.28^{commit})"
echo "master (remote): $(git ls-remote origin refs/heads/master | cut -f1)"
echo "tag (remote):    $(git ls-remote origin 'refs/tags/v1.1.28^{}' | cut -f1)"
```

Expected: all four lines identical.

- [ ] **Step 4: Prove the zips were never touched**

```bash
ls -la sdk/plugins/Noisestorm/dist/*.zip
for z in noisestorm-1.1.28-mpc.zip Noisestorm-1.1.28-mpc-armv7.zip Noisestorm-1.1.28-mpc-aarch64.zip; do
  stat -c '%n %s' "sdk/plugins/Noisestorm/dist/$z"
done
gh release view v1.1.28 --repo dreamstaticsounds/Noisestorm --json assets --jq '[.assets[].size] | join(" ")'
```

Expected: local sizes **46392769 46230750 46233897**, and the API reports the same three sizes — proving no re-upload occurred.

- [ ] **Step 5: Final state check**

```bash
git status --porcelain
git log --oneline
gh repo view dreamstaticsounds/Noisestorm --json visibility --jq .visibility
head -1 LICENSE
grep -n '"license"' sdk/plugins/Noisestorm/plugin.json
```

Expected: empty status; four commits, newest first — `docs: relicense design and plan`, `License: MIT -> GPL-3.0-only`, `docs: release 1.1.28 design and plan`, `Initial commit: …`; `PRIVATE`; first line `GNU GENERAL PUBLIC LICENSE`; `"license": "GPL-3.0"`.
