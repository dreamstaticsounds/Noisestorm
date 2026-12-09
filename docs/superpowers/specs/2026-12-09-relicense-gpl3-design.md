# Relicense to GPL-3.0-only and correct the 1.1.28 release notes — Design

Date: 2026-12-09
Status: awaiting approval

## Intent

The project is currently MIT; the owner wants **GPL-3.0-only** instead. In the same pass, the
published 1.1.28 release notes must be corrected so every instruction they give is true of the
artifacts that actually shipped.

## Goals

- `LICENSE` becomes the verbatim GNU GPL v3.0 text; `sdk/plugins/Noisestorm/plugin.json`'s
  `"license"` field changes from `MIT` to `GPL-3.0`.
- The v1.1.28 release notes stop making three false claims (Critical + two Important findings).
- The tag `v1.1.28` is re-pointed so the release's downloadable source archive carries the GPL
  license rather than MIT.
- `master` is pushed, so the remote default branch matches the tag.

## Non-goals / anti-goals

- **The three zips are not touched** — no rebuild, no re-upload, no `--clobber`. Explicitly
  instructed, and it leaves the Critical's artifact-side cause unfixed by choice (see Risks).
- No README / sdk-README content edits (`55` → `54`, the `plugin-meta.xml` claim at
  README:88, `next to the .so` at README:103) — content changes were ruled a non-goal for this
  release; they are logged as a follow-up.
- No repository visibility change.
- No `LICENSE` line added to README (not requested; offered below as optional).

## Decisions (made by the human partner)

- **GPL-3.0-only**, not "or later". `plugin.json` → `"GPL-3.0"`.
- **Move the tag** as well as committing to master.
- **Fix the notes, leave the zips alone** for the Critical.

## What changes

1. `LICENSE` — replace the 1,076-byte MIT text with the verbatim GPL-3.0 text (taken from the
   system's canonical copy at `/usr/share/common-licenses/GPL-3` if present, otherwise fetched
   from `https://www.gnu.org/licenses/gpl-3.0.txt`); the file must start `GNU GENERAL PUBLIC
   LICENSE` and be ~35 KB.
2. `sdk/plugins/Noisestorm/plugin.json` — `"license": "MIT"` → `"license": "GPL-3.0"`.
3. One commit on `master`, pushed (`git push origin master`) — this also clears the Important
   finding that `origin/master` sat behind the tag.
4. Release notes rewritten and applied with `gh release edit v1.1.28 --notes-file …`:
   - **Critical:** the per-arch zips are described as legacy-installer packages (`.so` at the
     folder root, `plugin-meta.xml`, `install.sh`, `INSTALL.md`) whose route is the one in their
     own `INSTALL.md`; the combined zip is the one for the documented `VST2 Plugins` route. No
     instruction is given that an artifact cannot satisfy.
   - **Important:** the `plugin-meta.xml` sentence is scoped to the per-arch zips, and the
     combined zip is stated to require MPC OS 3.10.1+ (its own `INSTALL.txt` says older versions
     ignore the folder entirely).
   - **Important:** `55-preset library` → **54** (verified: 54 `.xpl` files, `gen_programs:
     54 programs`).
   - **Minor (folded in, costs nothing while rewriting):** the user-data path is corrected to
     `Content/noisetables/` (runtime calls `mpc::contentPath("noisetables")`), and a short
     license line is added naming GPL-3.0-only for Noisestorm's own source while noting bundled
     third-party components keep their own licenses.
5. `git tag -f v1.1.28 <new HEAD>` and `git push -f origin v1.1.28`, then re-verify that the
   remote peeled SHA equals local HEAD and re-read the release from the API.

## Risks

- **The Critical's artifact cause stays unfixed by instruction.** The two per-arch zips still
  fail `validate.py` with 2 errors and still only work via their legacy route; the notes now say
  so honestly instead of promising the documented route. Correcting this later needs either a
  `classic_zips.py` change plus asset replacement, or dropping those two assets.
- **No zip carries any license file** (never did). GPL's distribution obligations are not
  satisfied by the shipped binaries as they stand; adding a license file to the zips would
  require rebuilding them, which is out of scope here. Flagged for the owner's decision.
- **Moving a tag** is normally avoided; accepted here because the repo is private, the release
  is minutes old and has no consumers. GitHub may serve a cached source archive briefly after
  the move.

## What's left to the builder

Execute the five steps above, then verify: `LICENSE` starts with the GPL header, `plugin.json`
says `GPL-3.0`, `git status` clean, `origin/master` == tag == HEAD, and `gh release view`
shows the corrected notes with no `55` and no unscoped `plugin-meta.xml` claim.
