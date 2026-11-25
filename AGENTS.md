<!--
SPDX-FileCopyrightText: 2008-2026 Ingo Ruhnke <grumbel@gmail.com>
SPDX-License-Identifier: GPL-3.0-or-later
-->

# Agent notes — galapix

## Intent

**galapix** is a zoomable **image collection viewer**: large libraries and
gigapixel images, multi-scale tiles, interactive layout. It is a GUI app
(SDL viewer), not a thumbnail library.

Durable multi-resolution **pixels** for shared use across *too apps belong in
[thumtoo](https://github.com/Grumbel/thumtoo). Galapix owns workspace, OpenGL
rendering, layout tools, and (historically) its own SQLite tile tables.

## Related repositories

| Project | Role |
|---------|------|
| [thumtoo](https://github.com/Grumbel/thumtoo) | Size index + ladder + Phase 4 grid tiles (256² JPEG) |
| [biltoo](https://github.com/Grumbel/biltoo) | Qt viewer; primary thumtoo ladder consumer |
| [dirtoo](https://github.com/Grumbel/dirtoo) | File manager; checksums, archives, Thumbnailer1 client |
| [wst](https://github.com/WindstilleTeam/wst) | `wstdisplay` module: OpenGL window, Device, Renderer, Canvas (SDL) |
| [surfcpp](https://github.com/grumbel/surfcpp) | SoftwareSurface, JPEG/PNG load |

## Handoff

Latest session notes and tip bundles: top of [TODO.md](TODO.md).

## Documentation map

| File | Purpose |
|------|---------|
| [README.md](README.md) | Feature overview, dependencies |
| [TODO.md](TODO.md) | Historical backlog + **thumtoo integration** checklist |
| [docs/THUMTOO.md](docs/THUMTOO.md) | Build flags, CLI, pure mode, threading |
| [docs/DEPENDENCIES.md](docs/DEPENDENCIES.md) | Dep audit / what thumtoo does not replace |
| [docs/DEVELOP_VS_MASTER.md](docs/DEVELOP_VS_MASTER.md) | develop vs master feature gap / merge |
| [docs/TILE_LOADING.md](docs/TILE_LOADING.md) | Viewport-first tile load strategy |
| [docs/CACHE4_VS_THUMTOO.md](docs/CACHE4_VS_THUMTOO.md) | cache4 tiles/resource vs thumtoo; removal phases |
| [docs/THUMTOO.md](docs/THUMTOO.md) | thumtoo flags; **future** URI/blob retrieval + live PDF tiles |
| [docs/STATUS_REPORTING.md](docs/STATUS_REPORTING.md) | Console + ImGui status overlay (F1) |
| [docs/OVERVIEW.md](docs/OVERVIEW.md) | Fast overview layer (≠ grid tiles) |
| [docs/ECS_REWRITE.md](docs/ECS_REWRITE.md) | Tile bug findings; plan: tiles on `thumtoo::lod`, workspace as ECS (EnTT) |
| [NEWS.md](NEWS.md) | Release notes |
| thumtoo [INTEGRATION_GALAPIX.md](https://github.com/Grumbel/thumtoo/blob/master/INTEGRATION_GALAPIX.md) | Library-side mapping |
| thumtoo [TILES.md](https://github.com/Grumbel/thumtoo/blob/master/TILES.md) | Scale/tile conventions |

## Architecture (viewer path)

```
CLI (files / http(s) URLs; optional leading "view")
  → ViewerCommand
      → Database (resource cache4.sqlite3 only; no cache4_tiles)
      → thumtoo::Client when HAVE_THUMTOO
      → ImageOpener → Workspace (entt::registry: Source, Transform, ImageSize, Tiles, Selected)
  → System::launch_viewer (SDL) + ImGui Status/Help
      → Workspace::prepare_tiles / draw → ImageTiles (thumtoo::lod TileSession / shared TileLoader)
      → TileProvider::create_backend → thumtoo request_tile_cells / JobManager
```

**Tip bundles:** galapix-055 + thumtoo-024 — see [TODO.md](TODO.md) session handoff.

**TileProvider** implementations:

| Class | Backend |
|-------|---------|
| `ThumtooTileProvider` | `thumtoo::lod::ClientTileBackend` (`request_tile_cells`), loader shared per URI |
| `ZoomifyTileProvider` | Zoomify ImageProperties.xml, `JobTileBackend` |
| `MandelbrotTileProvider` | Procedural, `JobTileBackend` |

Tile state lives in thumtoo's tile LOD core (thumtoo `docs/TILE_LOD.md`):
one `TileLoader` per source owns every cell (Missing → Queued → Ready /
Failed / Unavailable), the `TileScheduler` is the only issuer and is pumped
from `Viewer::draw` (`tile_lod::pump_if_due`). `ImageTiles` publishes the
visible region (`TileSession::set_viewport`), uploads Ready cells as
textures and draws the draw plan. Every backend must answer each cell
exactly once. See docs/ECS_REWRITE.md for why the old ImageTileCache /
ImageOverview path was replaced.

Scale convention matches historical Galapix and thumtoo Phase 4: **scale 0 =
full resolution**, tile size **256**.

## Session handoff (2026-09-07)

Continue from **galapix-035** + **thumtoo-006** bundles (or newer). See TODO.md
“Session handoff”. Thumtoo is vendored as a git subtree in `external/thumtoo`
(see “Vendored libraries”). ImGui overlay is F1; status also key `l`.
CLI has no subcommands (viewer is default).

## thumtoo integration (status 2026-09-07)

Built with `-DWITH_THUMTOO=ON` (`THUMTOO_DIR` defaults to the vendored
`external/thumtoo`; the Nix flake enables this). Defines `HAVE_THUMTOO=1`.

| Behaviour | Detail |
|-----------|--------|
| Default | `Options::use_thumtoo` true when `HAVE_THUMTOO` |
| Opt out | `--no-thumtoo` → historical SQLite tiles |
| Cache root | `--thumtoo-cache` or `$XDG_CACHE_HOME/thumtoo` |
| Pure view | No `cache4_tiles.sqlite3`; file tiles via thumtoo only |
| Threading | `ThumtooCallbackQueue` + Executor; pumped in `Viewer::draw` |
| Size probe | `request_size` + `drain` + `pump` before provider construct |

Sources under `src/thumtoo/`:

- `thumtoo_tile_provider.{hpp,cpp}` — `TileProvider` adapter
- `thumtoo_uri.{hpp,cpp}` — Galapix URL → thumtoo Location URI
- `thumtoo_callback_queue.{hpp,cpp}` — main-thread callback marshal

Do **not** call thumtoo completion callbacks on the worker thread without
posting through the queue (or an equivalent GUI Executor).

`surf::SoftwareSurface` is **not** contextual-bool; use `std::optional` (or
size checks) after decode.

## Workspace (ECS)

Images are entities in the Workspace's `entt::registry` with the plain-data
components of `src/galapix/components.hpp` (`Source`, `Transform`,
`ImageSize`, `Tiles`, tags `Visible`, `Selected`, `ScaleIsNative`). The
registry is main-thread only; workers post results elsewhere (tile loader
inbox, size probe). `Workspace::images()` is the display order, which sorting
and layout use. Layouters are pure functions over `LayoutItem` (native size +
`Transform`). New URLs go through `ImageOpener`. `test/workspace_test.cpp`
covers the workspace without GL or thumtoo.

Touch: `AppViewer::process_finger_event` feeds direct-touch `SDL_FINGER*`
events to `Viewer::on_finger_*` → `TouchGesture` (pure, per-move deltas of
centroid / spread / angle) → `ViewerState::pinch`, which keeps the content
under the fingers including view rotation. SDL's touch-emulated mouse
events (`SDL_TOUCH_MOUSEID`) only reach ImGui; fingers that land on an ImGui
window (`ImguiOverlay::hit_test`) are not tracked. `test/touch_gesture_test.cpp`.

Tools are data: `ToolKind` + one `ToolDrag` slot per mouse button and held
key (`src/tools/tools.hpp`), run by plain functions; a tool set is three
`ToolKind`s. Keyboard shortcuts live in one `KeyBinding` table
(`AppViewer::make_key_bindings`) that also renders the Help panel — add new
keys there, not in a switch. `test/tools_test.cpp` drives the tools through
a `Viewer` without a window.

## OpenGL / SDL notes

- wstdisplay (from [wst](https://github.com/WindstilleTeam/wst)) records
  draws into a `wstdisplay::Canvas`; `Viewer::draw` renders it with the
  view transform as `RenderPass::world_matrix` (grid in `Space::Screen`).
  A frame is `Renderer::begin_frame` → `Viewer::draw` → `end_frame` →
  ImGui → `swap_buffers` (`AppViewer::draw_frame`).
- GPU resources belong to the window's `wstdisplay::Device`. Tile and LQIP
  textures are `TextureSurfacePtr` (owns a `Unique<Texture>` + `Surface`);
  uploads take a `Device&` (`prepare_tiles` → `ImageTiles::update`). Release
  them before the window goes away (`~AppViewer` clears the cache).
- World-space outlines (selection, tools, tile debug) pass `1 / zoom` as
  the Canvas line width, lines are quads in canvas units.
- Window events must reach `wstdisplay::OpenGLWindow::handle_event`; on
  `sig_resized` call `Viewer::reshape`.
- wstdisplay keeps its glad loader private; the few raw GL calls in Galapix
  (ImGui icons) use `<GLES2/gl2.h>` when `HAVE_OPENGLES2`, else `<GL/gl.h>`.
- **GLES2 vs desktop OpenGL:** CMake option `USE_OPENGLES2` (flake sets ON).
  When ON, links `libGLESv2`, defines `HAVE_OPENGLES2` + `IMGUI_IMPL_OPENGL_ES2`,
  and forces `OpenGLWindow::Api::GLES2`. Desktop GL 3.3 remains available with
  `-DUSE_OPENGLES2=OFF` (needs `find_package(OpenGL)` / libGL + optional GLU).
- **Legacy Raspberry Pi (`/opt/vc`, `bcm_host.h`):** only used when pkg-config
  `glesv2` is missing. If `bcm_host.h` is found and GLES was not requested,
  CMake forces `USE_OPENGLES2` and may add `/opt/vc` include/lib for the
  proprietary stack. Modern mesa GLES (Nix, current Pi OS) never gets those
  paths, so `/opt/vc` cannot shadow system `GLES2/gl2.h`.
- Tile textures have the cell's exact size (edge cells smaller), clamped
  and linear, level 0 only.
- `ThumtooTileProvider` max_scale must match thumtoo (until image fits in one
  256² tile), not ImageEntry’s ≤8px pyramid depth.
- **Texture arrays / atlas batching** (one draw call for many tiles) is a
  worthwhile future optimization (wstdisplay batches draws by texture); not required
  for correctness. Prefer fixing seams/filters first.

## Vendored libraries

All libraries are **git subtrees** (squashed) in `external/`, built with
CMake `add_subdirectory()` (see `build_dependencies()` in CMakeLists.txt).
The flake only has `nixpkgs` and `flake-utils` as inputs; thumtoo's system
dependencies come from `external/thumtoo/flake.nix` (`lib.mkBuildInputs`).

| Prefix | Upstream |
|--------|----------|
| `external/tinycmmc` | https://github.com/grumbel/tinycmmc.git |
| `external/geomcpp` | https://github.com/grumbel/geomcpp.git |
| `external/logmich` | https://github.com/logmich/logmich.git |
| `external/sexp-cpp` | https://github.com/lispparser/sexp-cpp.git |
| `external/priocpp` | https://github.com/grumbel/priocpp.git |
| `external/strutcpp` | https://github.com/grumbel/strutcpp.git |
| `external/xdgcpp` | https://github.com/Grumbel/xdgcpp.git |
| `external/babyxml` | https://github.com/grumbel/babyxml.git |
| `external/surfcpp` | https://github.com/grumbel/surfcpp.git |
| `external/uitest` | https://github.com/grumbel/uitest.git |
| `external/wst` | https://github.com/WindstilleTeam/wst.git |
| `external/entt` | https://github.com/skypjack/entt.git (tag v3.16.0) |
| `external/thumtoo` | https://github.com/Grumbel/thumtoo.git |

`external/imgui` is a plain copy (see its README.galapix.md).

Update one: `git subtree pull --prefix external/<name> <url> master --squash`.
Changes needed by Galapix are made in the subtree and upstreamed in batches
(`git subtree push` or a topic PR); do not carry `patches/*.patch` +
`pkgs.applyPatches`. Local changes not yet upstream:

- `external/priocpp`: `PRIO_INSTALL` option (no install/export rules as a
  subdirectory, like logmich/sexp-cpp/surf).

**Local thumtoo while developing both:** `galapix-run` / `galapix-configure`
pass `-DTHUMTOO_DIR` from env `THUMTOO_SOURCE_DIR`, defaulting to the
vendored `external/thumtoo`. If the CMake cache still points at another
tree, `galapix-build` reconfigures automatically. Printout:
`galapix-run: THUMTOO_DIR=…` on stderr.

Interactive `request_tile` only builds the requested scale (upstream thumtoo
as of the single-scale change). Full pyramids: `request_tile_pyramid` /
`thumtoo-prepare`.

## Version

`VERSION` holds the base (e.g. `0.3.0-dev`). CMake and the flake append
`.${revCount}+g${shortHash}` for `-dev` builds (same scheme as biltoo). The
string is written to generated `galapix/version.hpp` (`GALAPIX_VERSION_STRING`)
so only TUs that include it rebuild on version change. Nix packages pass
`-DPROJECT_VERSION_FULL=…`.

## Build

```bash
# Nix package (thumtoo enabled in flake)
nix build

# Dev shell (out-of-tree Debug + helpers)
nix develop
galapix-configure   # cmake -G Ninja -DWITH_THUMTOO=ON …
galapix-build
galapix-run /tmp/*.jpg --verbose --debug
# galapix-run-gdb …   # gdb --args galapix
# Override: GALAPIX_BUILD_DIR=… THUMTOO_SOURCE_DIR=… CMAKE_BUILD_TYPE=…

# Manual
cmake -B build -DWITH_THUMTOO=ON -DTHUMTOO_DIR=/path/to/thumtoo …
cmake --build build
```

Packaged run:

```bash
result/bin/galapix /path/to/images… --verbose --debug
# or force SQLite tiles:
result/bin/galapix --no-thumtoo …
```

## Coding conventions

- Prefer small, task-focused commits; no drive-by refactors.
- New files: project license (GPL-3.0-or-later); short copyright header
  consistent with existing Galapix sources (or SPDX where already used).
- Author: Ingo Ruhnke \<grumbel@gmail.com\>
- Document ongoing work in `TODO.md` / `docs/THUMTOO.md` so a interrupted
  session can resume from the tree alone.
- No feature removal or silent behaviour change without discussion.
- Avoid hacks; if complexity grows, call out a refactor first.

## Handoff / git bundles

Use numbered **git bundles** (`galapix-001`, …) only for web chat handoffs.
Include the full history and use `HEAD` as the ref. Each bundle stacks on the
previous tip. Do not reuse bundle numbers after resets.

CLI clients such as Codex and Claude Code can commit directly in the repository
after finishing the requested work, without waiting for additional confirmation.

## Commits

Author: Ingo Ruhnke \<grumbel@gmail.com\>

Write a concise, imperative subject, then leave a blank line and add a body
explaining what changed and why. Wrap body prose at 72 characters per line.
Include relevant behavior changes or tradeoffs when they help a future reader
understand the commit.

For agent-authored work, add a `Co-Authored-By: <model name> <email>` trailer
after a blank line. Use the name of the model that actually did the work and
its provider's co-author email address. If the exact model variant is unknown,
use the most specific model name available.
