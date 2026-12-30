# 36_asset_packages — packing game content into mountable package files

Status: in progress; see [PLAN.md](PLAN.md) for each step's result.

Builds on [01_core_architecture](../01_core_architecture/DESIGN.md),
[03_assets](../03_assets/DESIGN.md), [04_scene_graph](../04_scene_graph/DESIGN.md),
[05_server](../05_server/DESIGN.md),
[13_asset_toolchains](../13_asset_toolchains/DESIGN.md),
[21_editor_ux](../21_editor_ux/DESIGN.md),
[26_genie_app_and_demos](../26_genie_app_and_demos/DESIGN.md) and
[35_async_loading](../35_async_loading/DESIGN.md).

## 1. Purpose and scope

Ship a game's baked content as a few **package files** (`<name>.package`,
zip format) instead of a loose `resources/` tree, like Unity asset bundles
or Godot `.pck` files. A package is declared by a package `.meta` in a
directory of the project's `assets/`; a **build** step writes one package
per declaration. The **player** (`genie --mode=game` on a built project)
mounts packages into a per-session virtual file system and reads every
engine file through it, as if the files were on disk. Scenes name the
packages they need, so loading a scene mounts them and unloading it
unmounts them. A **startup package** is mounted at launch and holds the
first scene.

The editor keeps working on loose files in `assets/` and `resources/`; it
never mounts packages. It gets a **Build** button and menu item that run
the build with a modal progress window (progress bar plus a log of every
packed file). The build is **incremental**: unchanged packages are not
rewritten, and unchanged files inside a changed package are not
recompressed (section 6.3).

Out of scope:

- exporting a standalone player (copying the executable, installers,
  platform bundles). The build produces a directory that the existing
  `genie` binary runs (section 6.5);
- patches, DLC and updating a shipped catalog (versioning is a format
  number and a build id; on-demand downloads are section 4.5);
- encryption, signing and obfuscation;
- asset memory budgets and eviction (as in spec/35);
- mounting packages in the editor or in editor play mode.
- wish widgets that read files through wish's `file_service` (e.g.
  `Image::src`): they keep reading the session sandbox on disk and do not
  see mounted packages. Game content drawn by genie components is
  unaffected.

Owns `src/packaging/` (new: virtual file system, package reader and
writer, build pipeline, `package_manager`). Changes `src/assets` (every
`load_contents()`), `src/scene` (scene file reading, `"packages"` field),
`src/server` (`project`, `genie_context`, `scene_manager`, `prefab_manager`),
`src/loading/scene_loader`, `src/render` (texture reads), `src/audio`,
`src/video`, `src/input`, `src/scripting`, `src/toolchains/asset_processor`
(ignore package metas), `src/editor` (Build button, Build window, Assets
panel package marker), `app/` (flags, player startup), `projects/demo`,
`docs/packages.md` (new).

## 2. Design goals

1. Engine code reads a file the same way in the editor (loose files) and in
   the player (packages); no reader knows where its bytes come from.
2. A built player reads no file from `assets/` or `resources/`.
3. A scene uses only packages linked to it. The editor keeps authors
   inside the links, play mode rehearses them, and a use outside them is a
   **build** error, not a runtime surprise in the shipped player.
4. Rebuilding after a small change costs time proportional to the change:
   unchanged packages are skipped, unchanged files are copied without
   recompression.
5. Packages are plain zip files: any zip tool can list and extract them.
6. Same behaviour on Linux, MSYS2, MSVC and wasm (player only on wasm).

## 3. Key abstractions

### 3.1 Package declaration (`<name>.package.meta`)

A JSON file in a directory under `assets/`. The package covers that
directory recursively. Package name = file stem (`forest.package.meta` ->
`forest`), unique in the project, `[A-Za-z0-9_.-]`.

| Key | Type | Default | Meaning |
|---|---|---|---|
| `exclude` | string[] | `[]` | Globs, relative to the directory, of baked files left out. |
| `include` | string[] | `[]` | Extra resource-relative files or globs outside the directory (e.g. a shared font) added to this package. |
| `compression` | string | `"auto"` | `auto`, `store` or `deflate` (section 7, D5). |
| `description` | string | `""` | Shown in the Build window and the catalog. |

A nested declaration carves its subtree out of the enclosing package: every
baked file belongs to the nearest package directory above it. A file
claimed twice (through `include`) is a build error.

`asset_processor` skips `*.package.meta`: it is not a toolchain meta.

### 3.2 Package contents

Packages hold **baked** files (the `resources/` side), at their
resource-relative paths, because that is what the engine reads. The build
maps a package directory `assets/<d>` to its baked files through the asset
cache (`resources/.genie_asset_cache.json`): the outputs of every toolchain
`.meta` under `assets/<d>` (excluding nested package directories), plus
`include`, minus `exclude`. Never packed: thumbnails (`*.thumbnail.png`,
`.thumbnails/`), `.info` sidecars (spec/31), the asset cache and anything
under `private/`.

Each package also contains `.genie/package.json` (written last):

| Key | Meaning |
|---|---|
| `format` | package format, `1` |
| `name`, `description` | from the declaration |
| `build_id` | unique id of the build that wrote the package |
| `engine_version` | genie version that built it |
| `files` | array of `{path, size, crc32}` |

### 3.3 Catalog (`catalog.json`)

Written by the build next to the packages; read by the player before any
mount. It answers "which packages does this scene need" without reading
the scene, which itself lives in a package.

| Key | Meaning |
|---|---|
| `format`, `build_id` | as above |
| `startup_package` | name |
| `packages` | array of `{name, file, size, crc32, build_id}` |
| `scenes` | array of `{path, packages}`: every packed `.scene` and its visible set minus the startup package, its own package first |
| `files` | array of `{path, package}`, for error messages and `find_package()` |

### 3.4 Scene `"packages"` field: linked packages

`scene` gains `"packages"` (string array, persisted, default empty): the
packages **linked** to the scene. They are edited by hand in the editor
(section 6.6), never computed. A scene's **visible set** is:

1. the package that contains the scene file (implicit, always linked);
2. the startup package (always mounted in the player);
3. the packages in `"packages"`.

The visible set is the whole contract between a scene and its content: the
editor only offers assets from it, play mode only reads files from it
(section 4.4), the build checks every asset the scene uses against it
(section 5.3), and the player mounts it. Linking is not transitive: a
scene that uses a prefab from package `enemies` whose atlas lives in
`common` links both.

### 3.5 `vfs` — the virtual file system (C++ only)

Per-session `file_system` (`genie::context::files`, created before the
managers attach), used by every engine reader instead of
`std::ifstream`/`fopen`/file paths. Readers do not take it as a parameter:
they call the `vfs::` free functions with the absolute path they already
have, and `vfs::` routes a path under a registered session root to that
session's `file_system` (the newest, longest matching root wins) and reads
disk otherwise, so toolchains, tests and code without a context keep
working unchanged. Paths are sandbox-relative inside the `file_system`,
already checked by the existing sandbox rules (`file_service::resolve_path()`'s
lexical check).

- `vfs::open(path) -> file_reader_ptr` (`read`, `seek`, `tell`, `size`;
  null if not found);
- `vfs::read_all(path) -> std::optional<std::string>`, `read_prefix`,
  `exists`, `file_size`;
- `file_system::list(dir)` (mounted entries merged with disk) and
  `source_of(path)` (the package serving a path, or disk).

Resolution order: mounted packages, newest mount first, then the sandbox
directory on disk. In the player the sandbox directory is the writable
per-session directory, so files a game writes at runtime are still found.
`vfs` is safe for concurrent use: the mount table is a
`bison::synchronized<>` snapshot (`std::shared_ptr` swapped on mount and
unmount), so readers never block on each other.

### 3.6 `package_archive`

An opened `.package`: the zip central directory parsed once (with miniz,
already vendored by wish) into an immutable `path -> {offset, sizes,
method, crc32}` map. Each `file_reader` opens its own file handle, so
concurrent readers share no state; stored entries are read and seeked in
place, deflated entries are inflated (`tinfl`) as they are read, and a
backwards seek in a deflated entry restarts it. Archives are cached
process-wide by canonical path and shared between sessions; a reader holds
a `shared_ptr` to its archive, so unmounting never invalidates an open
stream (music, video).

### 3.7 `package_manager`

Per-session manager (`"__GeniePackageManager"`, `genie::context`), section
4. Mounts are reference counted: the startup package holds a permanent
reference, each loaded scene and each in-flight load job one reference
per package in its catalog entry, each explicit `mount` one more. Unloading
a scene only drops references (section 4.2).

### 3.8 `package_builder`

The build pipeline (section 5), in `genie_core` because computing scene
dependencies needs the engine's classes and spec/35's dependency discovery.
Runs on its own worker thread, cancellable, reporting progress through a
callback. Used by the editor's Build window and the `--build` command-line
mode.

## 4. Runtime

### 4.1 Player startup

A project runs **packaged** when its manifest has `"packaged": true`
(written by the build, section 6.5). Then:

1. `project::open()` reads `packages_dir` and `catalog.json`; a missing
   catalog or a format newer than the engine knows is exit code 2.
2. The session sandbox is a fresh writable directory (as for a socket
   client), not `resources_dir`.
3. `package_manager` mounts the startup package (permanent reference). The
   build guarantees it holds the startup scene, the `input_maps`, the
   loading scene (`loading.scene`, spec/35) and everything they need.
4. Startup continues as in spec/26 section 3.3 (no rebake), reading
   through `vfs`.

### 4.2 Scene load and unload: reference-counted mounts

Unloading a scene never unmounts a package directly; it only drops the
scene's references. A package is unmounted only when no holder references
it any more.

**Holders.** Each holder takes one reference per package:

- each loaded scene (active or dormant, spec/35), for every package in its
  catalog entry;
- an in-flight async load job, from its `reading` stage until it ends;
- each explicit `mount` call (scripts, RMI), until the matching `unmount`;
- the session, for the startup package (permanent).

**Order: acquire before release.** Every path that replaces one scene with
another takes the new scene's references before it drops the old ones:

1. `scene_manager::load(path, name)` and `scene_loader::load_async`
   (spec/35 `reading` stage) call `package_manager.acquire_scene(path)`:
   look up the scene in the catalog and add one reference to each listed
   package, mounting it if it was not mounted. A scene not in the catalog
   in packaged mode fails the load naming the path. Opening an archive is
   cheap (one central-directory read), so this runs on the loader's worker.
2. The old scene is unloaded or replaced (`scene_manager::unload(name)`,
   a load over the same name, the previous scene freed by the game):
   `release_scene()` drops its references.
3. A package that is still referenced by the new scene therefore never
   reaches zero, and is never closed or reopened during the switch.

**Deferred unmount.** A package whose count reaches zero is not closed at
once: it moves to a pending-unmount list processed at the next frame
boundary, after spec/35's scene switch. An `acquire` before then takes it
back off the list. This also covers the order a game cannot control, such
as a script that unloads the current scene and loads the next one in the
same frame, or `genie.scene.load()` over the active name (which releases
the old instance and acquires the new one inside one call).

**Failure.** A failed or cancelled async load releases exactly what its
job acquired; the scenes still loaded keep their references, so their
packages stay mounted.

Assets already loaded from a package stay cached after the package is
unmounted (no eviction, as in spec/35); a later *new* load of a path from
an unmounted package fails like a missing file.

In loose-file mode (editor, game mode on an unbuilt project) the counts are
kept the same way, but mounting and unmounting do nothing: `vfs` reads
disk. A scene's references there come from the declarations: its own
package before it is read, its linked packages once it is
(`package_manager::acquire_links()`), standing in for the catalog.

### 4.3 Readers that change

Every reader in the engine goes through `vfs`:

| Reader | Change |
|---|---|
| `asset::load_contents()` (all asset classes) | takes `(vfs&, path)` instead of a resolved `std::filesystem::path`; shader/post-effect sub-files resolve relative to the manifest's path through `vfs` |
| `scene::load`, `prefab_manager::read_file`, `input_manager` maps, `tileset_asset` | `vfs::read_all` |
| `sdl3_gpu`/`sdl3_gl` texture load, `scene_loader` decode | `stbi_load_from_memory` |
| `audio_manager` | a miniaudio `ma_vfs` over `vfs` (streaming kept) |
| `video_manager` | `ogg_video_decoder` reads a `file_reader` into `ogg_sync_state` (FFmpeg's `AVIOContext` before spec/16_video moved to Ogg Theora) |
| fonts, scripts, sketch symbols, metadata reads | `vfs::read_all` |

Files outside the session's content (engine `resources/embedded`, `genie:`
built-ins, `genie.json` config, the project manifest, script save data in
the user store) do not go through packages.

### 4.4 Visible-set enforcement in the editor

The editor reads loose files, but in **play mode** `vfs` refuses what the
player would not have mounted: a file whose package (looked up from the
declarations, no build needed) has no reference -- no loaded scene links
it, no script mounted it, it is not the startup package -- fails, and the
Log names the file and its package and says to link it in the scene's
Inspector. Since loose-mode references follow scene loads and unloads
(section 4.2), a scene loaded from play mode (`genie.scene.load`) brings
its packages exactly as in the player. Entering play mode first refreshes
every loaded scene's references from its current links (they may have
changed since it loaded). Files in no package are readable but logged once
as a warning ("not in any package: it will not ship"), but not names that no
file has, which an import may look for; engine files under
`genie/` are exempt. Edit mode is not filtered, so editor tooling and
thumbnails keep working; Stop removes the filter.

### 4.5 On-demand downloads

A packaged project with a `packages_url` (manifest key, or `--packages_url`)
need not ship every package: a missing one is downloaded from
`<packages_url>/<file>?build=<build_id>` into `packages_dir`. The catalog is
not downloaded: it ships with the game and defines which files are right.

- **Who waits.** Only asynchronous paths. `scene_loader` gains a
  `downloading` stage before `reading`: it starts what the scene lacks and
  polls it from `pump()`, taking the first half of the progress bar. The app
  does the same for the startup package and the first scene before the client
  opens them. `acquire()` (synchronous scene loads, `mount`) never blocks: it
  throws naming the package, because it may run on the render thread and, in
  the browser, that thread cannot wait for a download.
- **Ahead of need.** `download` / `download_status` (RMI, and
  `genie.packages` in scripts). A download mounts nothing and keeps no
  reference; once on disk a package stays.
- **`package_fetcher`** (`src/packaging`): process-wide, non-blocking, writes
  to a `.part` file and renames, so a package on disk is complete. Natively
  libcurl (already built by wish; HTTP and HTTPS only, one thread per file);
  under Emscripten the fetch API, with requests made from the main thread so
  their callbacks are delivered. Android has neither yet.
- **Validation** is the catalog's size and build id. A file that fails it
  counts as missing and is downloaded again. There is no signature, so the
  address should be HTTPS.

## 5. The build

### 5.1 Steps

1. **Bake.** Run `genie_asset_processor` on the project (as the editor's
   Rebuild does), so `resources/` and the asset cache are current. A bake
   failure stops the build.
2. **Declarations.** Scan `assets/` for `*.package.meta`; validate names,
   globs, the startup package (`genie.project` `"startup_package"`).
3. **Assign files.** Map every baked file to its package (section 3.2).
4. **Check scene links.** For every packed `.scene`: load it into a
   scratch scene (not registered, as thumbnails do), run spec/35's
   dependency discovery, and check each dependency against the scene's
   visible set (section 5.3). The startup package's input maps and
   loading scene are checked against the startup package alone.
5. **Validate.** Errors: a scene using a file outside its visible set
   (naming the scene, the file, the dependency that led to it and its package), a
   dependency in no package, an unknown package in a `"packages"` field, a
   file claimed twice, a package with no files. Warnings: a linked package
   the scene uses nothing from (by discovery; scripts may still use it),
   baked files in no package (listed once, with counts by directory),
   packages no scene links.
6. **Write packages**, incrementally (section 5.2), in parallel on the
   toolchain `thread_pool`, each to `<name>.package.tmp` then renamed over
   the old file, so a cancelled or failed build never leaves a torn
   package.
7. **Write** `catalog.json`, the player manifest (section 6.5) and the
   build cache, in that order, each through a temporary file and rename.

Each step logs; step 6 logs one line per file (`packed`, `reused` or
`skipped package (up to date)`). Progress is weighted by bytes: steps 1-5
take 0.3, step 6 0.65, step 7 0.05.

### 5.2 Incremental packing

The build cache `<build_dir>/.genie_package_cache.json` holds, per package,
a **signature** and, per file, `{path, size, mtime, crc32}` as packed. The
package signature is a hash over: the declaration file's content, the
sorted list of `(path, size, mtime)` of every assigned file, the
compression settings and the package format. Then, per package:

- **Unchanged** (signature equal, the `.package` exists with the cached
  size and the same `build_id` in its manifest): not written. Its
  `build_id` and entries carry over into the new catalog.
- **Changed**: a new zip is written. A file whose `(size, mtime)` matches
  the cache entry is copied from the previous `.package` as its raw
  compressed bytes (miniz `mz_zip_writer_add_from_zip_reader`: no
  decompression, no recompression). Only new and changed files are read
  from `resources/` and compressed. Removed files are simply not copied.
- **No previous package, a corrupt one, or `Clean Build`**: every file is
  compressed.

`(size, mtime)` is the same staleness test `asset_processor` uses (spec/13);
the CRC stored in the zip is checked on reuse, and a mismatch falls back to
recompressing that file. Scene dependency discovery (step 4) is also
cached, keyed by the scene's `(size, mtime)` and the signatures of the
dependency files it found last time; an unchanged scene skips the scratch
load. Packages of deleted declarations are deleted from `packages_dir`.

### 5.3 Checking a scene's links

The build never adds a link; it checks them. Every file in the scene's
dependency closure (spec/35's discovery: atlases and pages,
shaders, tilesets, prefabs and their contents, post effects, fonts,
sounds, videos, attached scripts, followed transitively) must be in the
visible set, else the build fails. This catches what the editor's
filtering cannot, e.g. a link removed after the asset was placed, or a
prefab edited to use an atlas from a package the scene does not link.

Assets that scripts name in code are not discovered. They are checked at
run time instead, in editor play mode (section 4.4), where a read outside
the visible set fails with the same error the player would give. A script
that loads another scene (`genie.scene.load(...)`) needs no link: that
scene mounts its own visible set.

## 6. Public API contract

### 6.1 `package_manager` (bison methods)

| Method | Parameters | Result and failure |
|---|---|---|
| `mount` | `name` | Mounts the package (reference +1). Throws if unknown in the catalog, the file is missing, its size or `build_id` differs from the catalog, or its format is newer than the engine. |
| `unmount` | `name` | Reference -1; unmounted at zero at the next frame boundary. Throws if not mounted. The startup package's permanent reference cannot be dropped. |
| `mounted` | | array of `{name, references}` |
| `packaged` | | bool: the session reads from packages |
| `find_package` | `path` | the package containing `path`, or none |
| `scene_packages` | `path` | the catalog's package list for a scene |
| `download` | `name` | Starts downloading (section 4.5); returns `value`: JSON `{state, progress, error}`. Throws if unknown. `ready` when unpackaged. |
| `download_status` | `name` | The same, starting nothing. |

`mount`/`unmount` let a game preload a package before a scene needs it
(e.g. behind a loading screen) and are exposed to scripts as
`genie.packages.mount(name)` / `unmount(name)` / `mounted()`. A package mounted this way joins the visible set for play-mode filtering (section 4.4). In loose-file
mode `mount`/`unmount` only count references.

### 6.2 `package_builder` (bison methods on `package_manager`, editor and CLI)

| Method | Parameters | Result |
|---|---|---|
| `build` | `clean` (bool, default false), `run` (bool, default false) | starts a build job; throws if one is running or the project is packaged |
| `cancel_build` | | no-op when idle |
| `build_status` | | `state` (`idle`/`running`/`succeeded`/`failed`/`cancelled`), `progress`, `stage`, `error`, `log_since` |

Events on `event_manager`: `package_build_progress` (`progress`, `stage`,
`lines`), `package_build_finished` (`state`, `error`, `packages_written`,
`packages_skipped`, `files_compressed`, `files_reused`, `seconds`).

### 6.3 Project manifest additions (`genie.project`)

| Key | Type | Default | Meaning |
|---|---|---|---|
| `startup_package` | string | required to build | Package mounted at launch. |
| `build_dir` | string | `"build"` | Build output directory (player project). |
| `packaged` | bool | `false` | Written `true` only in the built player manifest. |
| `packages_dir` | string | `"packages"` | Relative to the manifest; set in the player manifest. |
| `packages_url` | string | `""` | Where missing packages are downloaded from (section 4.5); the build copies it to the player manifest. |

### 6.4 Command line

| Flag | Meaning |
|---|---|
| `--build` | Build packages for `--project` headlessly and exit (0 ok, 1 build error). No window. For CI. |
| `--clean_build` | With `--build`: ignore the build cache. |
| `--packages_url` | Overrides the manifest's `packages_url` (section 4.5). |

### 6.5 Build output

```
<build_dir>/
  genie.project            player manifest: name, version, startup_scene,
                           input_maps, settings, startup_package,
                           "packaged": true, "packages_dir": "packages"
  packages/
    catalog.json
    <name>.package ...
  .genie_package_cache.json
```

`genie --project=<build_dir> --mode=game` runs it. `--mode=editor` on a
packaged project is exit code 2. The wasm player downloads `<build_dir>`
packed into one file (`spec/20_webassembly/DESIGN.md`) as `/project`.

### 6.6 Editor

- **Build** toolbar button (next to Play) and **File > Build** (Ctrl+B),
  **File > Build and Run** (Ctrl+Shift+B; starts `genie --project=<build_dir>
  --mode=game` as a child process after a successful build), **File > Clean
  Build**. Disabled while a build runs, in play mode, and in the wasm
  editor (no subprocesses, no persistent disk).
- Starting a build saves nothing implicitly; with unsaved scene changes it
  first asks Save / Build Without Saving / Cancel, since the build packs the
  files on disk.
- The **Build window** (`src/editor/build_window.*`) is modelled on wish's
  `ProgressBox` (modal, progress bar, scrolling log, Cancel) but is its own
  form, since `ProgressBox` is driven by its client over RMI; it follows
  `package_build_progress`: determinate
  bar with `detail` "packing 312/1040 files, 84 MB", one log line per
  packed file (`+ textures/hero.atlas (deflate, 1.2 MB -> 0.4 MB)`,
  `= audio/theme.ogg (reused)`, `skip forest (up to date)`), warnings and
  errors. On failure it stays open with the error. The summary line names
  packages written/skipped and files compressed/reused.
- **Linking packages.** The Inspector's scene section lists the scene's
  visible set: its own package and the startup package (fixed, shown
  dimmed) and the linked packages as a list of drop slots, like a camera's
  effects, each with a remove button, plus an **Add Package** slot. A package
  is referenced by dragging its folder (tile or tree node) from the Assets
  panel (`AssetPackage|<name>`); other drop targets ignore it. A drop on a
  linked entry replaces it. Entries have no reorder or enable buttons: link
  order has no effect and a link cannot be disabled. Linking and unlinking
  are undoable editor commands (`set_scene_packages_command`). Unlinking or
  replacing a package the scene still uses asks first, listing the objects
  that use it.
- The **Assets panel** shows only files in the edited scene's visible set
  (and files in no package, marked "not packaged"). A **Packages**
  dropdown in its toolbar switches to **All packages**, where files of
  unlinked packages are shown dimmed with their package name; dragging one
  onto the Hierarchy or an Inspector field links the package first (one
  undo step with the drop, logged), and the toolbar's **Link Package**
  button links the selected file's package.
  Asset pickers in the Inspector (image, prefab, script, sound fields)
  apply the same filter. Folders holding a package declaration show a
  package icon and the package name. The editor creates no declarations:
  the `.package.meta` is written by hand, like any asset. Not yet done: **Package
  Settings** (the declaration in the Inspector).
- Prefab edit mode (spec/24) filters by the visible set of the scene it
  was opened from; a prefab opened from the Assets panel is unfiltered.

### 6.7 MCP

`list_packages` (declarations, files, size, last build state) and
`build_packages` (`clean`), returning the build status; edits to
declarations go through ordinary file write-back.

### 6.8 Reload after a build

A build bakes sources whose assets the editor may have loaded. When it ends,
`context::reload_built_assets()` (the next frame, or `build_packages` itself)
reloads in place the assets whose file was written since the build began
(`asset_manager::reload_all(since)`), so nothing keeps showing the old content.

## 7. Design decisions

- **D1. Packages hold baked files, declared beside sources.** The engine
  reads baked files, and packing sources would require baking in the
  player. Declaring in `assets/` keeps the declaration with the content the
  author organizes and under version control.
- **D2. A virtual file system under every reader, not extraction.**
  Extracting packages to a temp directory on mount was rejected: it doubles
  disk use, costs the copy time at every scene load and leaves the player
  reading loose files after all. Per-library adapters (`ma_vfs`,
  `AVIOContext`, `stbi_load_from_memory`) are standard hooks.
- **D3. A catalog outside the packages.** A scene's package list must be
  known before reading the scene, which is inside a package.
- **D3a. Scene packages are linked by hand, and the editor enforces the
  links.** Computing them from asset usage was rejected because scripts
  name assets in code the build cannot reliably see (scanning string
  literals misses paths built at run time). Explicit links make the
  scene's content boundary visible and stable; filtering the Assets panel
  and pickers keeps authors inside it, the build checks discovered usage,
  and play-mode filtering surfaces script reads outside it before
  shipping.
- **D3b. Play mode filters, edit mode does not.** Filtering edit mode would
  break thumbnails, the asset browser's "All packages" view and editor
  tools that read arbitrary files.
- **D4. One owner package per file.** Overlapping packages would make the
  file served depend on mount order. Shared content is a separate package
  that scenes list.
- **D5. Compression by file type.** `auto` stores already-compressed
  formats (`png`, `ogg`, `mp3`, `mp4`, `webm`, `spv`) and deflates the rest
  (JSON scenes, atlases, prefabs, scripts). Streamed media must be stored
  so seeks are direct; `deflate` on a streamed type is overridden with a
  warning.
- **D6. Incremental at two levels.** Skipping unchanged packages covers
  the common edit-one-level case; raw entry copy covers a changed package
  with mostly unchanged files without paying deflate again. Content hashes
  instead of `(size, mtime)` were rejected for the first test: hashing every
  file costs as much I/O as packing; the stored CRC guards reuse.
- **D7. Reference-counted mounts; acquire before release; unmount at a
  frame boundary.** Unmounting on scene unload was rejected: consecutive
  levels usually share packages (common art, music, UI), and closing and
  reopening them would invalidate open streams and waste I/O. Counting
  references, taking the new scene's before dropping the old scene's, and
  deferring the close to the frame boundary keep a shared package mounted
  across any switch order.
- **D8. The build runs in the editor process**, because dependency
  discovery needs engine classes; baking stays a subprocess as in spec/26.
  `--build` reuses the same code headlessly.
- **D9. The build output is a project.** Reusing `genie.project` for the
  player keeps one startup path and lets the same binary run either form.

## 8. Constraints and invariants

- A reader never sees a partially mounted package: archives are opened and
  validated before being published in the mount table.
- `vfs` and archive readers hold no session lock; loader workers may read
  while the render thread mounts.
- The mount table changes only through `package_manager`, on the thread
  holding the session write lock or at the frame boundary.
- Sandbox rules are unchanged: package entries are looked up by the same
  normalized relative path; entries with `..`, absolute paths or
  backslashes are rejected when the archive is opened (zip-slip), and the
  archive is rejected as corrupt.
- The build never modifies `assets/` or `resources/` except through step 1
  (the bake).
- Build output files are replaced atomically (temp file + rename;
  `std::filesystem::rename` replaces on POSIX; on Windows close all readers
  of the target first, which the editor never mounts).
- Paths in packages and the catalog use `/` on every platform.
- wasm: the player only; archives are read from Emscripten's preloaded
  file system with the same code.

## 9. Integration boundaries

- **wish:** reuses `ProgressBox` and miniz as they are; no wish change.
  wish widgets that load files themselves (`Image::src` through
  `file_service`) do not read from packages (out of scope, section 1).
- **bison:** none expected.
- **libcurl:** linked from wish's build for section 4.5 (native only).
- **spec/35:** the loader's `reading` stage gains the mount step; its
  dependency discovery is reused by the build.
- **spec/13:** `asset_processor` ignores `*.package.meta`; its cache's
  output lists are the build's file assignment input.
- **spec/26:** the project manifest, startup sequence and exit codes gain
  the packaged mode; `--rebake` does not apply to packaged projects.
- **spec/31:** `.info` sidecars and thumbnails are editor-only, never
  packed.

## 10. Testing

- `vfs`: resolution order, newest mount first, disk fallback, concurrent
  reads during mount/unmount, unmount with an open reader.
- `package_archive`: stored and deflated reads, seeks, CRC mismatch,
  zip-slip entries rejected, files written by a plain zip tool readable.
- Build: file assignment with nested declarations, include/exclude,
  validation errors and warnings, link checks (a use through a prefab's
  atlas in an unlinked package fails; an unused link warns), startup
  closure.
- Editor: link/unlink are undoable; the Assets panel and pickers show only
  the visible set; dropping an unlinked asset links its package in the same
  undo step; a play-mode script read from an unlinked package fails with
  the link error, a read from the scene's own package succeeds.
- Incremental: a second build writes nothing; touching one file rewrites
  only its package, compresses one file and reuses the rest; deleting a
  declaration deletes its package; `clean` recompresses all; a cancelled
  build leaves the previous packages valid.
- Downloads: with a test fetcher, an async load waits, progresses and then
  loads; a failed download fails the load and is retried next time; a
  synchronous load names the missing package; a file from another build is
  refused. The curl fetcher is tested against a local HTTP server.
- Runtime: loading and unloading scenes mounts and unmounts the catalog's
  packages; switching between two scenes that share a package never
  unmounts it (synchronous load, async load, load over the active name,
  unload then load in one frame), and its open streams keep playing; a
  package used only by the old scene is unmounted at the next frame
  boundary; an explicit `mount` keeps a package mounted after its last
  scene unloads; a failed async load releases only its own references.
- The demo project, built and run with `--exit_after_frames
  --screenshot`, matches the loose-file screenshot on both backends; the
  editor Build window screenshotted mid-build through automation.
