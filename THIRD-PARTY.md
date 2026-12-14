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

The full text of each MIT-style license ships in this folder as
`LICENSE.mpc-plugin-builder-sdk` and `LICENSE.mpc-vst-plugins`, and lives beside its own
source in the repository (`vendor/mpc-plugin-builder-sdk/LICENSE`,
`third_party/mpc-vst-plugins/LICENSE`).

Noisestorm contains **no Steinberg VST SDK code** ("VST" is a trademark of Steinberg
Media Technologies GmbH).
