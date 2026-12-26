# 65_import_pipeline -- implementation plan

Implements [DESIGN.md](DESIGN.md). Section numbers below refer to it.

**Ordering.** Follow the steps in order; each keeps the build and the existing
tests green. Nothing changes for a project without `"import"` sections. Update
this plan before diverging from it and tag each step's result when done.

## Step 1: importers take a request [DONE]

**Result:** The GLB tests also ran with a real `bpy` (5.3.1).

**Goal:** the three importers can be driven by a request file and report what
they read (section 6), and still work by hand.

**Deliverables:**
- `tools/import/import_request.py`: reads the request, turns `options` into the
  script's arguments, rejects `name`, `assets`, `force` and `device`, resolves
  options that name a file against `base_dir`, collects the inputs, writes the
  report, maps errors to the exit codes (3: a Python module is missing).
- `--request` in `aseprite_import.py`, `tmx_import.py` and `glb_import.py`.
  Modules such as Pillow are imported so that a missing one gives code 3.
- Reported inputs: `.tmx` with its `.tsx` files and images; `.gltf` with buffers
  and textures; the `lights` file.
- `tools/import/importers.json`, every version 1.

**Tests:** in the existing `test_*_import.py`: same files through `--request`
as by hand; reported inputs; unknown and reserved options; exit codes. The
`.gltf` input list is tested without `bpy`.

## Step 2: the `"import"` section [DONE]

**Goal:** a `.meta` may hold an import, alone or with a toolchain (section 3).

**Deliverables:**
- `asset_meta::import` (importer, sources, options), with `"toolchain"` and
  `"sources"` optional beside it, and errors naming the file and key.
- `asset_processor` skips import-only files when baking.
- The other callers of `parse_asset_meta()` accept them: `asset_window`,
  `inspector_window`, `thumbnail_generator`.

**Tests:** `test_asset_meta.cpp`: valid with and without a toolchain, each
malformed key, no toolchain and no import still an error.
`test_asset_processor.cpp`: an import-only file is neither baked nor failed.

## Step 3: lock file and change detection [DONE]

**Result:** `check_import()` is the function called `import_state()` below, which is its result type.

**Goal:** decide whether an import is stale, without running anything
(section 5).

**Deliverables:**
- `src/toolchains/import_lock.hpp/.cpp`: reading, writing, settings hash,
  content hash with CRLF as LF for text formats, `import_state()` giving
  up to date or the reason it is stale.
- The file hashing in `asset_processor.cpp` moves to a shared internal header.
- The per-machine cache `.genie_import_cache.json`.
- Path checks: inputs inside the project, outputs inside `assets/`, links
  leading out refused.

**Tests:** new `test_import_lock.cpp`: round trip and stable order; each stale
rule; touched file, CRLF change, edited output and lost cache are not stale;
unknown format is stale; bad paths.

## Step 4: merging [DONE]

**Goal:** bring a staging folder into `assets/` without losing edits
(section 7).

**Deliverables:** `src/toolchains/meta_merge.hpp/.cpp` (recursive three-way
merge of `.meta` documents) and `import_merge.hpp/.cpp`, which first plans
every write, deletion, conflict and warning, then applies the plan by
write-then-rename.

**Tests:** new `test_import_merge.cpp`: every row of the table in section 7; a
conflict writes nothing; unchanged files keep their timestamp; unlisted files
survive; `.info` only when missing; first import over identical and different
files; discarding edits keeps `"import"`. For `.meta`: a new pivot point does not
freeze the ground pivot, a painted stamp property survives a new stamp, a
deleted key stays deleted, entries that are not unique compare whole.

## Step 5: the import phase [DONE]

**Result:** The phase is a file of its own, `import_pipeline.hpp/.cpp`, tested in `test_import_pipeline.cpp`. The end-to-end Aseprite import is in `tools/import/test_aseprite_import.py` (`GENIE_ASSET_PROCESSOR` set), where the test art is made.

**Goal:** `genie_asset_processor` runs stale imports, all of them before any
toolchain (sections 4, 6).

**Deliverables:**
- `src/toolchains/importer.hpp/.cpp`: the registry, finding Python and the
  scripts, staging, running the process and forwarding its lines.
- The phase in `asset_processor::run()`: find, import in path order, merge, lock,
  scan again, bake. A changed input during the run is imported again next time.
- Errors for two imports with one output and for an input that is another
  import's output.
- `rebake()` and `bake_source_text()` never import.
- CLI: `--imports=run`, `--project_dir`, `--importers_dir`, `--python`, and
  `GENIE_PYTHON`; import lines and counts in the summary.

**Tests:** in `test_asset_processor.cpp`, with a fake importer script, skipped
without Python: generated assets of several folders baked in the same run; no
toolchain starts before the last import, with an owner that sorts after the
assets it generates; a dependency known only from the report; a forced bake and
a deleted `resources/` do not import; a failing importer changes nothing and the
rest still bakes; paths with spaces. One end-to-end Aseprite import, skipped
without Pillow.

## Step 6: filters, modes and missing tools [DONE]

**Goal:** the rest of the command line and the failure table (sections 4, 8).

**Deliverables:** filters selecting imports by owner or generated `.meta`, and
baking all assets of an import that ran; `--imports=skip|check`,
`--force_imports`, `--overwrite_edits`; the warning when an import cannot run
but all its outputs exist.

**Tests:** each filter; each mode, with its exit status; every row of the failure
table; an up-to-date import with neither Python nor the art files.

## Step 7: app, build and release [DONE]

**Result:** Checked with an unpacked `linux-x86_64` archive: `--imports=check`, `--mode=game --rebake` and `--build` after a change.

**Goal:** every place that bakes uses the right mode (section 8), also in a
release.

**Deliverables:**
- `app/main.cpp`: opening the editor bakes with `--imports=skip`; game mode and
  `--build` use `run`.
- `bake_project()` passes the project folder; File > Build uses `run`.
- `cmake/Release.cmake` installs the importer scripts and the registry under
  `tools/import`; the source tree's path is compiled in only when not
  `GENIE_RELOCATABLE`.

**Tests:** arguments passed for each way of baking; importer folder lookup in
both layouts. By hand: a stale import in an unpacked release archive.

## Step 8: editor [DONE]

**Result:** Checked in the running editor with a new project. Without an open Assets panel, *Reimport* logs a warning. `.genie_*` files in `resources/` (caches, staging) are no longer listed in the Assets panel or packed.

**Goal:** imports are visible and controllable in the editor (section 8).

**Deliverables:**
- After opening, stale imports start as a background rebuild with the existing
  progress bar; assets reload when it ends.
- Rebuild menu: *Reimport selected*.
- Inspector section of an imported asset: importer, sources, state, *Reimport*,
  *Reimport and discard edits* with a confirmation, *Detach*.
- `asset_files`: finding the import that owns an asset; rename and delete refused
  with a hint; `detach_import()`.

**Tests:** `test_asset_files.cpp`: owner lookup, refusals, detach, then rename
works. `test_asset_window.cpp` and `test_inspector_window.cpp`: the commands
started, the section shown only for imported assets, the confirmation.

## Step 9: documentation [DONE]

**Result:** The Aseprite steps were followed in a project made with `--new_project`.

**Goal:** a user can set up an import from the docs alone.

**Deliverables:** `docs/importing.md`: the section first, running by hand second,
lock files and what to commit, hand edits and conflicts, `GENIE_PYTHON`, CI with
`--imports=check`; `docs/building.md` and `docs/releases.md` for the new flags and
files; `packaging/README.md`; one sentence in `README.md`; the importer and
`.meta` sections of `spec/13_asset_toolchains/DESIGN.md` point here;
`spec/INDEX.md` status.

**Tests:** follow the documented Aseprite steps in a new project.

## Completion Criteria

- Editing an art file, or a file it refers to, and rebuilding updates every asset
  made from it, in one run.
- A fresh clone with committed sources and lock files bakes without Python, and
  runs no import.
- No sequence of editor edits and imports loses an edit without a warning or an
  error, unless discarding was chosen.
- Projects without imports bake as before, with the same cache.
- All tests pass on Linux; MSVC and MSYS2 results are recorded here.
  Linux (GCC, Debug): pass. MSVC and MSYS2: **not run yet**.
