# Noisestorm Repo Consolidation to 1.1.28 — Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Reduce the repository to only what builds, tests and packages Noisestorm 1.1.28 for MPC Gen 1 (armv7) and Gen 2 (aarch64), then replace the repository with a fresh `.git` holding a single initial commit.

**Architecture:** Purely subtractive — delete paths that no kept build path reads, fix two stale doc lines, prove the pruned tree still builds and tests green, then move the old `.git` aside and re-create the repo with `git init` + one re-pinned submodule + one commit. No source file content changes.

**Tech Stack:** bash, git 2.53, Python 3 build scripts, Akai MPC Plugin SDK (submodule), gcc.

**Spec:** `docs/superpowers/specs/2026-12-08-repo-consolidation-1.1.28-design.md`

## Global Constraints

- **No source content changes.** Only deletions, two documentation line edits, and git bookkeeping. `src/`, `vst/params.*`, `sdk/plugins/Noisestorm/{src,Content,Presets,skins}` stay byte-identical.
- **Keep list is closed:** `build-sdk.sh`, `test.sh`, `src/`, `vst/` minus `build/`, `sdk/` minus `build/ dist/ layout-prototypes/ __pycache__/`, `vendor/mpc-plugin-builder-sdk`, `third_party/mpc-vst-plugins`, `tools/`, `pad/`, `Screenshots/1.1.28/CAPTURE_20261128_172646.png` only, `README.md`, `LICENSE`, `.gitignore`, `.gitmodules` (vendor entry only), `docs/`.
- **Pinned submodule commit:** `febd2ca5bd9eb16c4a412837196e145566bc981b` (https://github.com/inmusic-software/mpc-plugin-builder-sdk.git).
- **Git identity for the new repo:** `Dream Static Sounds` <dreamstaticbooking@gmail.com>; remote `https://github.com/dreamstaticsounds/Noisestorm.git`; branch `master`.
- **Exactly one commit** at the end; `git status` clean.
- **Old `.git` is moved, never deleted:** `../.Noisestorm-git-backup-2026-12-08` (outside the repo, so it is not committed). The user's own backup also exists.

## Review Focus

1. **Vendor SDK silently becomes a plain directory instead of a submodule.** This happens if `vendor/mpc-plugin-builder-sdk/.git` (a *file* whose `gitdir:` points into the old `.git/modules/`) is left broken. Expected: `git submodule status` prints exactly one line at `febd2ca`, and `git ls-files -s vendor/mpc-plugin-builder-sdk` shows mode `160000`. → Task 6 Step 8, Task 7 Step 2.
2. **A deleted path was actually a build input.** `pad/`, `vst/params.json`, `vst/layout.conf` are inputs despite looking like artifacts. Expected: the harness and the full build both pass after pruning. → Task 4 Step 2, Task 5 Step 2.
3. **The old history survives.** If `.git` is not moved before `git init`, git reuses it and the "first commit" is not first. Expected: `git rev-list --all --count` is `1`. → Task 6 Step 10.
4. **Stale `.gitmodules` entry for `third_party/vst3sdk`.** Expected: `cat .gitmodules` contains only `mpc-plugin-builder-sdk`, and `git submodule status` never mentions `vst3sdk`. → Task 6 Step 7, Task 7 Step 3.
5. **Build regenerates a tracked file differently**, leaving the "clean" new repo dirty. Expected: `git status --porcelain` empty after the final build; if not, amend (still one commit). → Task 7 Step 4.
6. **README's screenshot link breaks.** Expected: `README.md` line 14 points at a file that exists on disk and in the commit. → Task 3 Step 3, Task 7 Step 5.

---

### Task 1: Pre-flight record and safety net

**Files:** none created or modified (read-only + one move target reserved).

**Interfaces:**
- Produces: the exact git identity, remote URL and pinned submodule SHA recorded below, which Task 6 consumes verbatim.

- [ ] **Step 1: Record the current state**

Run:

```bash
du -sh . .git
git status --porcelain
git submodule status
git config user.name; git config user.email; git remote get-url origin
```

Expected: `.git` ≈ 129 MB; `git submodule status` prints two lines (`third_party/vst3sdk` at `3cdf9ca`, `vendor/mpc-plugin-builder-sdk` at `febd2ca`, neither prefixed with `+`); identity `Dream Static Sounds` / `dreamstaticbooking@gmail.com`; origin `https://github.com/dreamstaticsounds/Noisestorm.git`. `git status` shows the already-deleted `v3-mockups/`, `LICENSE-pseudo-x-y-pad` and a modified `vendor/mpc-plugin-builder-sdk` (the display-limit patch on `framework/mpc_plugin.h`) — all expected.

- [ ] **Step 2: Confirm the network path for the submodule re-clone**

Run: `timeout 20 git ls-remote https://github.com/inmusic-software/mpc-plugin-builder-sdk.git HEAD`
Expected: a SHA line, exit 0. If it fails, stop and tell the user — Task 6 Step 4 depends on it.

---

### Task 2: Prune everything off the keep list

**Files:**
- Delete: `vst3/`, `third_party/vst3sdk/`, `user-data/`, `vst/build/`, `sdk/plugins/Noisestorm/{build,dist,layout-prototypes}/`, 10 of 11 `Screenshots/1.1.28/*.png`, every `__pycache__/`

**Interfaces:**
- Consumes: the keep list in Global Constraints.
- Produces: a tree where `./test.sh` (Task 4) is the first thing to run against it.

- [ ] **Step 1: Delete the retired VST3 port and its SDK submodule**

```bash
rm -rf vst3 third_party/vst3sdk
```

- [ ] **Step 2: Delete regenerable build/package output**

```bash
rm -rf vst/build sdk/plugins/Noisestorm/build sdk/plugins/Noisestorm/dist \
       sdk/plugins/Noisestorm/layout-prototypes
find . -name __pycache__ -type d -not -path "./.git/*" -prune -exec rm -rf {} +
find . -name .DS_Store -not -path "./.git/*" -delete
```

- [ ] **Step 3: Delete the `user-data/` mirror and the unreferenced screenshots**

```bash
rm -rf user-data
find Screenshots -type f ! -name 'CAPTURE_20261128_172646.png' -delete
```

- [ ] **Step 4: Verify the cut**

```bash
du -sh . ; ls -A ; ls Screenshots/1.1.28/
```

Expected: total ≈ 120 MB (from 2.7 GB); top level is exactly `.git .gitignore .gitmodules LICENSE README.md Screenshots build-sdk.sh docs pad sdk src test.sh third_party tools vendor vst`; `Screenshots/1.1.28/` holds one file, `CAPTURE_20261128_172646.png`.

---

### Task 3: Fix the two stale documentation references

**Files:**
- Modify: `sdk/README.md` (tree listing, two lines)

**Interfaces:**
- Consumes: `user-data/` deleted in Task 2.
- Produces: documentation that matches the pruned tree.

- [ ] **Step 1: Remove the `user-data` line from the top tree in `sdk/README.md`**

Delete this line (line 13):

```
├── user-data/noisetables/          the stock bank the original ships from
```

- [ ] **Step 2: Drop the `user-data` comparison in the plugin tree**

In `sdk/README.md` (line 41) change:

```
        ├── Content/noisetables/    the stock bank (same files as user-data/noisetables)
```

to:

```
        ├── Content/noisetables/    the stock bank
```

- [ ] **Step 3: Verify nothing kept still points at a deleted path**

```bash
grep -rn "user-data\|vst3\|v3-mockups\|layout-prototypes" README.md sdk/README.md build-sdk.sh test.sh tools/ sdk/tools/ pad/ src/ vst/*.json vst/*.py 2>/dev/null | grep -v "layout_variants.py"
test -f Screenshots/1.1.28/CAPTURE_20261128_172646.png && echo IMAGE_OK
```

Expected: no output from the grep except possibly `sdk/tools/layout_variants.py` (a generator that *writes* `layout-prototypes/` — kept on purpose), and `IMAGE_OK`.

Known accepted limitation, do not "fix": `sdk/tools/port_skin.py` reads the original skin from the gitignored `vst/build/skin/…`. It is a one-off migration tool whose output (`skins/`) is already tracked; it was never runnable from a clean clone.

---

### Task 4: Prove the pruned tree still passes the engine harness

**Files:** none modified except regenerated (gitignored) outputs.

**Interfaces:**
- Consumes: pruned tree from Task 2, docs from Task 3.
- Produces: regenerated `vst/params.json`, `vst/layout.conf`, `vst/build/` — inputs Task 5 also uses.

- [ ] **Step 1: Run the offline harness**

Run: `./test.sh`
Expected: exit 0. It regenerates `vst/params.json` + `vst/layout.conf` + `vst/build/params.h`, then runs `host_test`, `matrix_probe`, `preset_probe`, `voice_probe` under ASan/UBSan with no failures.

- [ ] **Step 2: Confirm it really exercised the engine**

Run: `echo $?` immediately after (or re-run with `./test.sh && echo HARNESS_OK`)
Expected: `HARNESS_OK`.

---

### Task 5: Prove the full 1.1.28 build still works

**Files:** none modified except regenerated outputs (`src/Params.h`, `src/Programs.h` under `sdk/plugins/Noisestorm/`, plus gitignored `build/`).

**Interfaces:**
- Consumes: pruned tree; `vendor/mpc-plugin-builder-sdk` still checked out at `febd2ca` (Task 6 replaces it with a fresh clone of the same SHA, and `build-sdk.sh` re-applies the display patch itself).
- Produces: evidence the armv7 + aarch64 build and the `host_sim` gate pass.

- [ ] **Step 1: Run the one build in test mode**

Run: `./build-sdk.sh test`
Expected: exit 0; `gen_params.py` and `gen_programs.py` run, `build.py` builds native + arm32 + arm64, and the gate prints `PASS` for the `host_sim` suite (19/19). No `dist/` zip is produced in `test` mode.

- [ ] **Step 2: Record the result**

Run: `du -sh sdk/plugins/Noisestorm/build` and note the PASS line.
Expected: a `build/` folder exists again (gitignored), and the gate passed. If `build.py` reports a missing cross toolchain, re-run with `./build-sdk.sh test` after `python3 vendor/mpc-plugin-builder-sdk/tools/build.py sdk/plugins/Noisestorm --toolchain docker` is confirmed available (`docker` is on PATH); do not proceed to Task 6 without a green gate.

---

### Task 6: Replace the repository with a fresh one-commit `.git`

**Files:**
- Move: `.git` → `../.Noisestorm-git-backup-2026-12-08`
- Delete: `.gitmodules`, `vendor/mpc-plugin-builder-sdk/` (re-cloned immediately)
- Create: a new `.git`, a new `.gitmodules` with one entry, one commit

**Interfaces:**
- Consumes: identity/URL/SHA from Task 1 Step 1.
- Produces: `git submodule status` → one line at `febd2ca`; `git log` → one commit.

- [ ] **Step 1: Move the old `.git` out of the repository**

```bash
mv .git ../.Noisestorm-git-backup-2026-12-08
ls -d ../.Noisestorm-git-backup-2026-12-08 && echo GIT_MOVED
```

Expected: `GIT_MOVED`. The directory sits outside the repo so `git add -A` cannot commit it.

- [ ] **Step 2: Drop the old submodule manifest and the stale checkout**

```bash
rm .gitmodules
rm -rf vendor/mpc-plugin-builder-sdk
```

Rationale: the old `.gitmodules` names `third_party/vst3sdk`; the vendor checkout's `.git` is a *file* pointing into the moved `.git/modules/`, so it is dead weight. Both are recreated below.

- [ ] **Step 3: Initialise the new repository**

```bash
git init -b master
git config user.name "Dream Static Sounds"
git config user.email "dreamstaticbooking@gmail.com"
```

- [ ] **Step 4: Re-add the SDK submodule and pin it**

```bash
git submodule add https://github.com/inmusic-software/mpc-plugin-builder-sdk.git vendor/mpc-plugin-builder-sdk
git -C vendor/mpc-plugin-builder-sdk checkout febd2ca5bd9eb16c4a412837196e145566bc981b
git add vendor/mpc-plugin-builder-sdk
```

Expected: `git submodule status` prints ` febd2ca5bd9eb16c4a412837196e145566bc981b vendor/mpc-plugin-builder-sdk (febd2ca)` — leading space, no `+`. The fresh clone is pristine; `build-sdk.sh` re-applies the display patch on its next run (that is what the ` M framework/mpc_plugin.h` in Task 1 was).

- [ ] **Step 5: Stage everything else**

```bash
git add -A
```

- [ ] **Step 6: Audit the staged set before committing**

```bash
git diff --cached --name-only | cut -d/ -f1 | sort -u
git diff --cached --name-only | grep -E '^(vst3/|user-data/|third_party/vst3sdk)' && echo BAD || echo CLEAN
git diff --cached --name-only | grep '^Screenshots/'
git ls-files -s vendor/mpc-plugin-builder-sdk
```

Expected top-level list: `.gitignore .gitmodules LICENSE README.md Screenshots build-sdk.sh docs pad sdk src test.sh third_party tools vendor vst`; `CLEAN`; exactly one `Screenshots/1.1.28/CAPTURE_20261128_172646.png`; mode `160000` for the submodule. **Do not commit until all four match.**

- [ ] **Step 7: Commit once**

```bash
git commit -m "Initial commit: Noisestorm 1.1.28 (MPC VST Gen 1 armv7 + Gen 2 aarch64)"
git remote add origin https://github.com/dreamstaticsounds/Noisestorm.git
```

- [ ] **Step 8: Verify the history is genuinely fresh**

```bash
git log --oneline
git rev-list --all --count
git status --porcelain
```

Expected: one line of log; `1`; empty status.

---

### Task 7: Final verification and report

**Files:** none.

**Interfaces:**
- Consumes: the fresh repo from Task 6.
- Produces: the before/after numbers for the user.

- [ ] **Step 1: Re-run the engine harness against the fresh clone's submodule**

Run: `./test.sh && echo HARNESS_OK`
Expected: `HARNESS_OK` — proves the re-cloned SDK and the new `.git` did not disturb the build inputs.

- [ ] **Step 2: Re-run the full build gate**

Run: `./build-sdk.sh test && echo BUILD_OK`
Expected: `BUILD_OK` with the `host_sim` PASS (19/19). This is the real proof that a clean clone of the new repo builds — the submodule is now a pristine checkout, not the previously patched one.

- [ ] **Step 3: Confirm submodule and manifest health**

```bash
git submodule status
cat .gitmodules
```

Expected: exactly one submodule line at `febd2ca`; `.gitmodules` contains only `path = vendor/mpc-plugin-builder-sdk` and its URL.

- [ ] **Step 4: Leave the repo clean (one commit only)**

```bash
git status --porcelain
```

Expected: empty. If regenerated files (`vst/params.json`, `vst/layout.conf`, `sdk/plugins/Noisestorm/src/{Params,Programs}.h`, `pad/grid.png`) show as modified, fold them in and keep it a single commit:

```bash
git add -A && git commit --amend --no-edit
git rev-list --all --count   # must still print 1
```

- [ ] **Step 5: Confirm the README image link resolves inside the repo**

```bash
grep -n 'Screenshots/1.1.28' README.md
test -f "$(grep -o 'Screenshots/1.1.28/[A-Za-z0-9_.]*\.png' README.md | head -1)" && echo LINK_OK
```

Expected: `LINK_OK`.

- [ ] **Step 6: Report the before/after size**

```bash
du -sh . ; du -sh ../.Noisestorm-git-backup-2026-12-08
git log --oneline ; git submodule status
```

Expected: repo ≈ 60–70 MB (vs 2.7 GB), one commit, one submodule. Present these numbers to the user and remind them the old history lives in `../.Noisestorm-git-backup-2026-12-08` until they delete it, and that publishing to GitHub will require a force-push.
