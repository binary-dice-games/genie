# 36_asset_packages — implementation plan

Implements [DESIGN.md](DESIGN.md). Steps run in order; each ends with its
tests green. Rendering tests run headless on both backends (`sdl3_gpu` on
lavapipe, `sdl3_gl` on llvmpipe, as in `tests/test_demo_lighting.cpp`). Do
not run tests that open windows or abort dialogs on the user's desktop.
Tests that write packages, catalogs or build directories use a per-test
temporary directory named after the gtest test name. Update this plan
before diverging from it and tag each step with its result.

## Step 1 — `vfs` over disk, every reader migrated

**Goal.** Every engine reader goes through `vfs` (DESIGN sections 3.5 and
4.3), with only the disk backend, and behaviour is unchanged.

**Deliverables.**
- `src/packaging/vfs.hpp/.cpp`: `vfs`, `file_reader`, a disk backend;
  `open`, `read_all`, `exists`, `list`, `native_path`; mount table as a
  `bison::synchronized` snapshot (empty for now). Sandbox checks reuse
  `file_service::resolve_path()`'s rules.
- `genie::context::vfs`, created before the managers attach.
- `asset::load_contents(vfs&, path)` in every asset class; shader and
  post-effect sub-files through `vfs`.
- `scene::load`, `prefab_manager::read_file`, `input_manager`,
  `tileset_asset`, fonts, scripts, sketch symbols and metadata reads via
  `read_all`; renderer texture loads and `scene_loader` decode via
  `stbi_load_from_memory`; `audio_manager` via an `ma_vfs` adapter;
  `video_manager` via an `AVIOContext` adapter.
- A grep check (test or CMake script) listing the remaining direct
  `std::ifstream`/`fopen`/`stbi_load(`/`ma_sound_init_from_file` uses in
  session-content readers; the allowed exceptions (config, project
  manifest, embedded resources, editor-only write paths) are listed in it.

**Tests.** `vfs` disk backend: reads, seeks, `list`, sandbox escapes
rejected. Existing asset, scene, audio, video, input and scripting tests
pass unchanged. Audio streams and video seeks work through the adapters.
The demo screenshot tests are unchanged on both backends.

**Status: done.** Deviations: the per-session object is
`genie::context::files` (a `file_system`) rather than `context::vfs`; readers
keep `load_contents(path)` and call the `vfs::` free functions, which route an
absolute path under a registered session root to that session's
`file_system` (newest, longest root wins) and read disk otherwise. This
avoided changing every asset class's signature and every caller, and lets
code without a context (toolchains, tests) keep working. `native_path` was
not needed. The grep check is the ctest `genie_no_direct_file_reads`
(`tests/check_direct_file_reads.cmake`); its allowed list adds
`src/sketch/` (`genie_sketch` is a pure library without bison, so symbol SVGs
still read from disk; packaged sketch symbols are a follow-up).
`PostProcessingRenderTest.EveryBuiltinEffectRenders` failed before this step
too (its effects are not in the test sandbox) and still does.

## Step 2 — Package archive reader and writer

**Goal.** Read and write `.package` zip files (DESIGN sections 3.2 and
3.6), independent of the engine.

**Deliverables.**
- `src/packaging/package_archive.hpp/.cpp`: parse the central directory
  with miniz into an immutable index; per-reader file handle; stored entries
  read in place, deflated entries inflated with `tinfl`; backwards seeks in
  deflated entries restart them; CRC checked at end of entry; process-wide
  archive cache by canonical path holding `weak_ptr`s.
- Zip-slip rejection at open (`..`, absolute paths, backslashes, duplicate
  names).
- `src/packaging/package_writer.hpp/.cpp`: add a file (store or deflate),
  copy a raw entry from an existing archive
  (`mz_zip_writer_add_from_zip_reader`), write `.genie/package.json` last,
  finish to a temp file and rename.
- Compression choice by extension (DESIGN D5).
- CMake: `genie_core` links miniz from wish.

**Tests.** Round trip of stored and deflated files; seeks in both; many
threads reading one archive; corrupt CRC detected; zip-slip archives
rejected; a zip made by Python's `zipfile` reads; a raw-copied entry is
byte-identical and not recompressed; an interrupted write leaves the old
file intact.

**Status: done.** The writer lives in `package_archive.*` (no separate
`package_writer.*`), split into `finish()` (to `<file>.tmp`) and `commit()`
(rename), so the builder can replace every package only after all
succeeded.

## Step 3 — Declarations and file assignment

**Goal.** From a project, know every package and the files it owns
(DESIGN sections 3.1 and 3.2).

**Deliverables.**
- `src/packaging/package_declaration.*`: parse `<name>.package.meta`
  (`exclude`, `include`, `compression`, `description`), name rules.
- `assign_files()`: reads the asset cache's outputs, maps each baked file
  to the nearest enclosing package directory, applies `include`/`exclude`,
  drops thumbnails, `.info` sidecars, the cache and `private/`.
- `asset_processor` skips `*.package.meta`.
- `project`: `startup_package`, `build_dir`, `packaged`, `packages_dir`
  (DESIGN section 6.3).
- `package_lookup` (path -> declared package) usable by the editor without
  a build.

**Tests.** Nested declarations carve out subtrees; include/exclude globs;
a file claimed twice and invalid names are errors; editor-only files are
never assigned; `asset_processor` ignores package metas; manifest keys
parse with their defaults.

**Status: done.** `scene` keeps a `packages()`/`set_packages()` pair over
the hidden `"packages"` field.

## Step 4 — Scene links and link checking

**Goal.** Scenes carry linked packages and the build can check them
(DESIGN sections 3.4 and 5.3).

**Deliverables.**
- `scene` field `"packages"` (string array, persisted).
- `visible_set(scene path)`: own package, startup package, linked packages.
- `check_scene_links()`: scratch-load the scene, run spec/35's dependency
  discovery, report every dependency outside the visible set (scene,
  object path, file, package), dependencies in no package, unknown linked
  names, and unused links (warning). Same check for the startup package's
  input maps and loading scene against the startup package alone.

**Tests.** A prefab whose material lives in an unlinked package fails;
linking it passes; an unused link warns; an unknown link fails; a scene
using its own package and the startup package needs no links; save/load
round-trips `"packages"`.

**Status: done.** `discover_used_files()` and `check_scene_links()` are
separate (`src/packaging/package_links.*`); `check_scene_links()` is pure.
Issues name the scene, the file, the dependency that led to it ("via") and
the package; spec/35's discovery does not track object paths, so the object
path is not reported.

## Step 5 — Build pipeline and incremental packing

**Goal.** `package_builder` writes packages, catalog and player manifest,
incrementally, cancellable, with progress (DESIGN sections 5 and 6.5).

**Deliverables.**
- `src/packaging/package_builder.*`: steps 1-7 of DESIGN section 5.1 on a
  worker thread; bake via the `genie_asset_processor` subprocess; packages
  written in parallel on the toolchain `thread_pool`; progress callback
  with stage, fraction, detail and log lines; cancel between files.
- Build cache `.genie_package_cache.json`: package signatures, per-file
  `(size, mtime, crc32)`, cached link-check results (DESIGN section 5.2).
- Unchanged packages skipped; changed packages copy unchanged entries raw;
  CRC mismatch falls back to recompression; deleted declarations delete
  their packages; `clean` ignores the cache.
- `catalog.json` and the player `genie.project`, written by temp file and
  rename.
- `app/`: `--build` and `--clean_build` (DESIGN section 6.4).

**Tests.** First build writes all packages and a valid catalog; a second
build writes nothing; touching one file rewrites only its package,
compresses one file and reuses the rest; removing a file drops it;
deleting a declaration deletes its package; `clean` recompresses all;
cancel mid-build leaves the previous packages and catalog valid; a link
error fails the build without touching `packages_dir`; `--build` exit
codes.

**Status: done.** Packages are written on plain worker threads
(`package_build_options::workers`) instead of the toolchain `thread_pool`,
which lives in `genie_toolchains`. The catalog records each package's size
and `build_id`, not a CRC of the whole file (computing one costs a full read
of every package at startup); step 6 validates size, `build_id` and the
format. `--clean_build` implies `--build`. The ctest
`genie_app_build_needs_startup_package` checks the failure exit code; the
success exit code is checked with the demo project in step 13.

## Step 6 — `package_manager`, mounting and the packaged player

**Goal.** A built project runs from packages only (DESIGN sections 3.7,
4.1 and 6.1).

**Deliverables.**
- `package_manager` (`"__GeniePackageManager"`): catalog load, `mount`,
  `unmount`, `mounted`, `packaged`, `find_package`, `scene_packages`;
  reference counts with holders; pending-unmount list processed at the
  frame boundary; validation against the catalog (size, `build_id`,
  format).
- `vfs` package backends: newest mount first, then the sandbox directory.
- Packaged startup: fresh writable sandbox, startup package mounted with a
  permanent reference, no rebake; `--mode=editor` on a packaged project is
  exit code 2; missing or too-new catalog is exit code 2.
- Missing-file errors name the package that holds the path (from the
  catalog).

**Tests.** Mount order and shadowing; disk fallback for runtime-written
files; unmount with an open stream keeps it readable; reference counting
and the pending list (zero then re-acquire in one frame keeps it open);
the startup reference cannot be dropped; a mismatched package is refused.
The demo, built and started packaged with `--exit_after_frames
--screenshot`, reads no file under `assets/` or `resources/` (checked by
running from a copy of `build_dir` only).

**Status: done.** `package_manager` lives in `src/server/`. Holders are
strings (`startup`, `script`, `scene:<id>`, `job:<id>`); a packaged session
keeps its own fresh sandbox and `server::on_session_created()` calls
`configure()`, which mounts the startup package. A packaged project runs
in game mode by default (`app::apply_packaged_project()`); an explicit
`--mode=editor` or `--build` is exit code 2, and `--list_scenes` lists the
catalog. Missing-file errors get the package hint through
`file_system::set_missing_hint()` / `vfs::describe_missing()`. Python
namespace packages inside archives needed `vfs::is_directory()` (entry
prefixes). Verified by hand: the demo with one all-in package, built with
`--build` and run from a copy of `build/` only (source project hidden),
renders the hub with no errors; the automated version of that check comes
with the demo's packages in step 13.

## Step 7 — Scene load and unload integration

**Goal.** Scenes mount and release their packages with acquire-before-
release ordering (DESIGN section 4.2).

**Deliverables.**
- `acquire_scene`/`release_scene` in `scene_manager::load`, `unload`,
  replacement, and in `scene_loader`'s `reading` stage and terminal states.
- Load jobs hold references until they end; failure and cancel release
  only their own.
- Loose-file mode keeps counts without mounting.

**Tests.** Switching between scenes sharing a package never unmounts it,
for synchronous load, async load, load over the active name, and unload
then load in one frame; a music stream from a shared package plays
through the switch; a package used only by the old scene unmounts at the
next frame boundary; a failed async load leaves other scenes' packages
mounted; dormant scenes keep their packages.

**Status: done.** `scene_manager::load()` acquires into a temporary
holder before reading and `publish_loaded(name, sc, from)` transfers it to
the scene's holder (`package_manager::transfer()`, which drops the replaced
scene's references only afterwards); `unload()` releases; `create()`/`add()`
drop the replaced scene's references. The loader acquires `job:<id>` when a
job starts reading (on the pump thread: opening an archive is one
central-directory read), transfers it on completion and releases it on
failure or cancel. In loose-file mode scenes take no references (only
explicit mounts are counted); step 10's filter uses the declarations.
The music-stream case is covered by an open reader surviving the switch.

## Step 8 — Script API

**Goal.** Scripts can mount packages for content chosen at run time
(DESIGN section 6.1).

**Deliverables.** `genie.packages.mount(name)`, `unmount(name)`,
`mounted()` in the scripting module; references owned by the session and
dropped at session end; `docs/scripting.md` section.

**Tests.** A script mount keeps a package mounted after its scene unloads;
unmount of an unmounted package raises a script error; loose-file mode
counts only.

**Status: done.** `genie.packages` is a small Python wrapper in
`genie_module.py` over the manager's scriptable `mount`/`unmount`/
`find_package` and `mounted_json` (bison arrays reach scripts as opaque
refs, so `mounted()` returns parsed JSON rows). `docs/scripting.md` links
`docs/packages.md`, written in step 13.

## Step 9 — Editor: linking and filtered assets

**Goal.** Authors link packages to scenes and only see linked content
(DESIGN section 6.6, linking and Assets panel items).

**Deliverables.**
- `set_scene_packages_command` (undoable, labelled), refused on locked
  content like other scene edits.
- Inspector scene section: visible set with fixed rows dimmed, remove
  buttons, **Link Package...** picker; unlinking a used package asks first
  and lists its users.
- Assets panel: visible-set filter, "not packaged" marker, **Packages**
  dropdown with **All packages** (dimmed, package name), drop of an
  unlinked asset links its package in the same undo step, **Link Package**
  context item, package folder icon and name, **Create Package Here**,
  **Package Settings**.
- Inspector asset pickers filtered the same way; prefab edit mode uses the
  opening scene's visible set.
- Icon for packages in the genie icon set (spec/21 section 9).

**Tests.** Link/unlink undo and redo; the Assets panel lists only the
visible set (widget tree via automation); dropping an unlinked asset links
and undoes as one step; Create Package Here writes a declaration; a
screenshot of the panel in both views.

**Status: done, with simplifications.** `set_scene_packages_command` and
`objects_using_package()` live in `src/editor/package_commands.*`; the
Inspector's scene section has the package rows, the **Link Package...**
combo and an inline "Unlink anyway" confirmation. The Assets panel filters
by the edited scene's visible set (`edited_scene()`: the editor's active
scene), marks files in no package with `*` and a tooltip, and has the
**Linked Packages / All Packages** dropdown. Deviations: wish has no
per-tile context menu here, so **Link Package** is a toolbar button for
the selected file and **Create Package Here** a toolbar button for the
current folder; dropping an unlinked asset links its package without a
prompt (logged, one undo step, `drop_link_scope`) on the Inspector and the
Hierarchy; **Package Settings**, filtered Inspector pickers and the
prefab-mode visible set are not done. The screenshot moves to step 13,
once the demo declares packages.

## Step 10 — Play-mode visible-set enforcement

**Goal.** Play mode rehearses the player's package boundaries (DESIGN
section 4.4).

**Deliverables.** `vfs` filter installed on entering play mode from the
active scene's visible set plus explicit mounts, updated on scene switches
and removed on Stop; failing reads log the file, package and scene with a
**Link package** action; files in no package log one warning each.

**Tests.** A play-mode script read from an unlinked package fails with the
link error; a read from the scene's own package succeeds; a scene loaded
in play mode switches the filter; Stop removes it; edit mode and
thumbnails are unaffected.

**Status: done.** Implemented with references rather than a separate
visible-set snapshot: in loose mode a scene now holds its own package
(`scene_packages()` from the declarations) and its links
(`acquire_links()` in `scene_manager::publish_loaded()`), and
`package_manager::set_play_filter()` refuses files of packages with no
reference. `editor_manager::play()` refreshes each loaded scene's holder
from its current links, then turns the filter on; `stop()` turns it off.
The refusal is a Log error naming the file and package with the fix in
words; wish's Log has no clickable actions, so there is no **Link
package** button.

## Step 11 — Editor Build window and commands

**Goal.** Build from the editor with progress and a log (DESIGN section
6.6, build items).

**Deliverables.**
- `package_manager` `build`, `cancel_build`, `build_status`; events
  `package_build_progress`, `package_build_finished` (DESIGN section 6.2).
- Toolbar **Build** button; **File > Build** (Ctrl+B), **Build and Run**
  (Ctrl+Shift+B, child process on success), **Clean Build**; disabled while
  building, in play mode and in the wasm editor.
- Unsaved-changes prompt (Save / Build Without Saving / Cancel).
- wish `ProgressBox` driven by the events: determinate bar with detail,
  one log line per file, warnings and errors, summary; Cancel calls
  `cancel_build`; stays open on failure.

**Tests.** A build from the editor emits monotonic progress and a finish
event with correct counts; Cancel ends in `cancelled` with packages
intact; a second build while running is refused; the Build window
screenshotted mid-build through automation on both backends.

**Status: done, with one deviation.** `package_manager::build()` runs the
bake and `package_builder` on a worker thread, records the log and status
(`current_build()`, RMI `build_status` as JSON) and sends the two events;
`set_player_launcher()` (installed by `app/main.cpp`) starts the player
for Build and Run. The Build window is `src/editor/build_window.*`, its
own form modelled on wish's `ProgressBox`: `ProgressBox` is driven by its
client over RMI, while this window follows server-side events. The shell
has File > Build / Build and Run / Clean Build and a toolbar Build button
next to Play, disabled while building, in play mode, in a built project
and in the browser editor. The mid-build screenshot moves to step 13,
with the demo's packages.

## Step 12 — MCP tools

**Goal.** Agents can inspect and build packages (DESIGN section 6.7).

**Deliverables.** `list_packages` and `build_packages` in `src/mcp`;
`docs/mcp.md` entries.

**Tests.** Tool schemas; `list_packages` on the demo; `build_packages`
returns the final status.

**Status: done.** `src/mcp/tools_packages.cpp`. `build_packages` waits by
default (`wait`, `timeout_seconds`) while holding the session lock, which
the build worker never needs. The tests use a small fixture project
instead of the demo, which has no declarations until step 13.

## Step 13 — Demo project, documentation, wasm

**Goal.** The demo ships as packages and the feature is documented.

**Deliverables.**
- `projects/demo`: package declarations (startup package with the hub,
  input maps and loading scene; a common package; one package per demo
  scene where sensible), scene links, `startup_package` in
  `genie.project`.
- `docs/packages.md` (declarations, linking, build, player, scripts), a
  row in README's "Further Documentation" table, a short README feature
  paragraph, `docs/examples.md` build-and-run instructions.
- wasm: the player preloads `build_dir` at `/project`; packaged demo runs
  in the browser smoke test.
- Record build times of the demo (clean, no-op, one changed file) here.

**Tests.** Every demo scene, built and run packaged, matches its
loose-file screenshot on both backends; a no-op rebuild of the demo writes
no package; the wasm smoke test passes on the packaged demo.

**Status: done, except wasm and the editor screenshots.** The demo
declares five packages: `core` (the startup package, at `assets/`), `sfx`,
`ambience`, `video` and `tilesets`. Music stays in `core`, because the
demo's scripts pick tracks by name. The scenes' links come from
`tools/demo_content/scenes/genie_scene.py`'s `PACKAGES` table. `save()`
applies the table, and `link_packages.py` wrote it into the saved scenes.
Docs: `docs/packages.md`, a README paragraph and table row, and
`docs/examples.md` (build and run, `--build` flags).
`tests/test_demo_packages.cpp` builds a copy of the demo with `--build`
(exit 0, five packages; a second build rewrites none). It then renders
`tilemap` and `audio` packaged and loose on both backends.
Deviations:
- The screenshot comparison covers two still scenes, not every scene.
  Animated scenes drift with wall-clock time between any two runs, so
  even those two allow under 1% of pixels to differ. A missing package
  still fails the test, because the scene load fails.
- A manual run of hub, physics and video showed the same content packaged
  and loose, apart from animation timing.
- Not done: the wasm player preloading `build_dir`, and its browser smoke
  test. This environment has no Emscripten.
- Not captured: screenshots of the Assets panel's two views and of the
  Build window mid-build. The app's `--screenshot` cannot click or type,
  and a windowed `Session` cannot open a project. The widget-tree tests of
  steps 9 and 11 cover both. An editor screenshot shows the toolbar Build
  button.
- Demo build times on this container, with the 26 MB of assets, 187
  metas and 282 packed files:

| Build | Time |
|---|---|
| Clean, bake included | 4.1 s |
| No-op | 0.1 s (0 packages written) |
| One script changed | 0.1 s (1 package written; 1 file compressed, 244 reused) |

## Completion criteria

- All steps tagged done, tests green on both backends, `wasm` builds.
- The packaged demo runs from `build_dir` alone and matches the loose-file
  screenshots.
- A no-op rebuild writes nothing; a one-file change rewrites one package
  and recompresses one file.
- Switching between scenes that share packages never unmounts them.
- Editor play mode reports any read outside a scene's linked packages.
- `spec/INDEX.md` row and DESIGN status updated.
