# 65_import_pipeline -- imports as a step of the asset pipeline

Builds on: [../13_asset_toolchains/DESIGN.md](../13_asset_toolchains/DESIGN.md)
(`.meta` files, `asset_processor`, the bake cache) and
[../62_glb_import/DESIGN.md](../62_glb_import/DESIGN.md) (the GLB importer).
Importer usage: [../../docs/importing.md](../../docs/importing.md).

## 1. Purpose and scope

The importers in `tools/import/` (Tiled, Aseprite, GLB) turn a file of another
tool into asset **sources**. Run by hand, their options are recorded nowhere, so
a `.meta` gets an `"import"` section saying what to import and
how, and `genie_asset_processor` runs it before baking, when a file the import
used has changed.

```
art/hero.aseprite --import--> assets/textures/hero/*.png --bake--> resources/textures/hero.atlas
                              assets/textures/hero.meta
                              assets/prefabs/hero.prefab, .meta
```

In scope: the section, change detection, running importers, protecting hand
edits, CLI, editor and release integration.

Not in scope: new formats, importers supplied by a project (section 9), an
"Import file..." dialog, watching files while the editor is open, imports that
read another import's output.

Changes: `src/toolchains` (`asset_meta`, `asset_processor`, `import_pipeline`,
`importer`, `import_lock`, `import_merge`, `meta_merge`, `file_hash`), `tools/asset_processor`, `tools/import`,
`src/editor` (`asset_window`, `asset_files`, `inspector_window`),
`src/packaging/package_builder`, `app/main.cpp`, `cmake/Release.cmake`.

## 2. Goals

1. Editing an art file and rebuilding is enough; no command to remember.
2. An import runs only when its result could differ: never because of a fresh
   clone, a new timestamp, a deleted `resources/` or a forced bake. A GLB
   import can take minutes.
3. Whoever has the generated sources can build without Python, Blender or the
   art files.
4. An automatic import never destroys a hand edit silently.
5. Opening a project never runs a command the project chose.

## 3. The `"import"` section

```json
{
  "import": {
    "importer": "aseprite",
    "sources": ["../../art/hero.aseprite", "../../art/slime.aseprite"],
    "options": {"no_prefab": true}
  }
}
```

| Key | Meaning |
|---|---|
| `"importer"` | Required. A name in the importer registry (section 6). |
| `"sources"` | Required, not empty. The importer's input files, relative to the `.meta`. They may lie outside `assets/`, but inside the project (the folder of `genie.project`). |
| `"options"` | The importer's command-line options, with `_` for `-`: `true` is a flag, an array several values. Unknown ones are an error. |

- The imported asset's name is the `.meta`'s stem. `name`, `assets`, `force`
  and `device` are not options here: the first three belong to the pipeline,
  the last to the machine.
- A `.meta` has at most one section and is that import's **owner**. One
  import writes several assets; the others are ordinary `.meta` files without
  a section.
- `"toolchain"` and `"sources"` become optional when there is an `"import"`.
  You write a file with only the section; if the importer generates that same
  `.meta` (`textures/hero.meta` above), it fills in the rest and the section
  stays. Otherwise (a GLB with several views gives `hero-top`,
  `hero-isometric`) the owner remains import-only and is not baked.
- Convention: the owner is `textures/<name>.meta`, the art lives in `art/`
  beside `assets/`.

## 4. Order of work

`asset_processor::run()` gets a phase in front:

1. **Find** the `.meta` files with a section, and read their locks (section 5).
2. **Import** the stale ones, one at a time in path order: run into a staging
   folder, merge into `assets/` (section 7), write the lock.
3. **Scan again and bake**, as today.

**Every import finishes before any toolchain starts.** The two are phases of the
whole run, not steps of each asset: one import may write the sources of several
assets, whose `.meta` files say nothing about it, so a toolchain started earlier
could bake a prefab or tileset that an import is about to replace. The second
scan is needed because imports create, change and remove `.meta` files.

The bake needs no knowledge of imports: it sees changed sources. Files whose
content an import did not change are not touched, so only what really changed
is baked again.

Imports are not run in parallel: Blender alone takes all cores or the GPU, and
the 2D importers finish in well under a second each.

**Filters.** `only_meta`, `only_dir` and `only_toolchain` select an import when
they match its owner or any `.meta` it generated (known from the lock). All
assets of an import that ran are baked, in or out of the filter.

**In-process bakes** (`rebake()`, used by the editor after an edit) never
import: they bake one asset the editor just wrote.

## 5. Detecting changes

### Lock file

A finished import writes `<owner stem>.import.lock` beside the owner. It is
JSON, sorted, one file per line, and is **committed with the generated files**:

```json
{
  "format": 1,
  "importer": "aseprite", "version": 1,
  "settings": "5f1c0a9e33d2b871",
  "inputs": [
    {"path": "art/hero.aseprite", "hash": "b2aaed31bcd5796e"}
  ],
  "outputs": [
    {"path": "prefabs/hero.prefab", "hash": "91d0..."},
    {"path": "textures/hero.meta", "document": {"toolchain": "texture_atlas"}},
    {"path": "textures/hero/hero_color.png", "hash": "77ab..."}
  ]
}
```

- `inputs`: relative to the project; **every** file the importer read, not only
  the declared ones. A `.tmx` reads `.tsx` files and their images, a `.gltf`
  its buffers and textures, `lights` a JSON file. The importer reports them,
  as a compiler writes a depfile.
  An option may name a file that does not exist yet: its hash is empty, so the
  import runs again once it does.
- `settings`: hash of the section, keys sorted, and the asset's name.
- `outputs`: relative to `assets/`, as the importer made them. A `.meta` is
  kept whole, as the base of the merge in section 7.
- Hashes are the bake cache's FNV-1a over the bytes. In text formats CRLF
  counts as LF, since git may convert line ends on Windows.

### An import is stale when

1. it has no lock, or one of an unknown format;
2. `importer`, its `version` or `settings` differ;
3. an input's content differs;
4. an output is missing.

An **edited** output does not make it stale. Rule 4 also serves teams that
ignore the generated files in git: a clone then imports everything once.

The dependency list of the last run is enough: a new dependency can only
appear through a change of a file already listed.

Known inputs are hashed before the importer runs, so a file saved meanwhile is
imported again next time.

### Per-machine cache

Hashing large art on every build would be slow. The time and size of the inputs
last found unchanged go to `<output_dir>/.genie_import_cache.json`; while they
match, nothing is hashed. Losing this file costs one hashing pass, no import.

## 6. Running an importer

**Registry.** `tools/import/importers.json`, shipped with genie:

```json
{"importers": [
  {"name": "aseprite", "script": "aseprite_import.py", "version": 1},
  {"name": "sheet", "script": "sheet_import.py", "version": 1},
  {"name": "tiled", "script": "tmx_import.py", "version": 3},
  {"name": "glb", "script": "glb_import.py", "version": 1}
]}
```

`version` is the importer's counterpart of `toolchain::output_version()`: raise
it when the output changes, and every import made with it runs again. It is not
a hash of the script, or fixing a typo would render every model again.

**Call.** `<python> -u -X utf8 <script> --request <file>`, where the file holds:

```json
{"sources": ["<absolute path>"], "name": "hero", "options": {},
 "base_dir": "<the owner's folder>", "assets": "<staging folder>",
 "report": "<file to write>"}
```

- The request goes through a file, so no text of a project reaches a shell.
- A module shared by the importers, `tools/import/import_request.py`, turns it
  into their existing arguments, so options are declared and checked in one
  place. Options that name a file (`lights`) are resolved against `base_dir`.
- The report is `{"inputs": [...]}`. The outputs are whatever is in the staging
  folder.
- Exit code 0: done; 3: a Python module is missing; anything else: failed.
- Output lines are passed on as they come, for the editor's log.

**Staging** is `<output_dir>/.genie_import/`, emptied before and after. The
importer finds an empty `assets` tree there, so its own "already exists" checks
never trigger; a failed or killed import has changed nothing.

**Finding things.** Scripts: `--importers_dir`, default the source tree's
`tools/import`, in a release `tools/import` beside the processor. Python:
`--python`, else the environment variable `GENIE_PYTHON`, else `python3` or
`python` on the `PATH`. `bpy` wants a certain Python version, so the variable
matters; it is per machine and never read from the project.

The scripts still work by hand, as documented; run that way they write no lock.

## 7. Merging the result

For each file, *base* is what the last import wrote (from the lock), *mine* what
is in `assets/`, *new* what is in staging:

| Case | Result |
|---|---|
| *mine* is missing | write *new* |
| *mine* = *new* | leave it untouched |
| *mine* = *base* | write *new* |
| *new* = *base* | keep *mine*: a hand edit the import does not affect |
| all differ, or no *base* | **conflict** |
| only in *base* (no longer generated) | delete if *mine* = *base*, else keep and warn |

- Any conflict fails the import before anything is written and names the
  files. The way out: revert the edit, discard it (`--overwrite_edits`, or the
  editor's button), or detach the import (section 8).
- Files that no lock lists are never deleted, such as a hand-made image added
  to a generated folder.
- `.info` files are written when missing and are otherwise the user's, as
  today. They are not in the lock, so the `.info` of an asset that is no longer
  generated stays.
- The lock is written last, each file by write-then-rename. After a crash in
  between, the next run finds *mine* = *new* and completes.

**`.meta` files merge by content.** The editor edits them all the time: named
pivots, colliders and occluders in an atlas, painted properties in a tileset.
Taking the file as a whole would make each such edit a conflict. So the rule
above applies recursively: to each key of an object, and to each entry of an
array of objects, matched by its `"image"`, `"name"` and `"role"`. Other values,
and arrays whose entries are not unique by those, are compared whole. Where all
three differ, *mine* wins with a warning naming the key, not a conflict.
Unlike a missing file, a key deleted by hand stays deleted.

This is also why the `"import"` section survives in a generated `.meta`: it is
a key only *mine* has. And a pivot must merge per entry: a point `fist` added in
the Inspector must not freeze the ground pivot, which moves when a changed
model needs a larger canvas.

**First import over existing files** (made by hand-run importers): there is no
*base*, so any difference is a conflict. If the old result is identical, the
import adopts it silently; otherwise `--overwrite_edits` decides once.

## 8. Interface

### `genie_asset_processor`

| Flag | Meaning |
|---|---|
| `--imports=run` | Default: run stale imports. |
| `--imports=skip` | Run none; name the stale ones and bake what is there. An asset whose source such an import has yet to make is counted as waiting, not as failed. |
| `--imports=check` | As `skip`, but a stale import is an error. For CI. |
| `--force_imports` | Run the selected imports even if up to date. |
| `--overwrite_edits` | Let the imports that run discard hand edits. An `"import"` section always stays. |
| `--project_dir` | Default: the parent of `--assets_dir`. |
| `--importers_dir`, `--python` | Section 6. |

`--force` still means baking only. Results gain a kind (import or bake); the
summary counts imports separately.

### When an import cannot run or fails

| Situation | Result |
|---|---|
| Up to date | Nothing is needed: no Python, no art files. |
| Stale, Python or a module is missing; or a file known to the lock is gone and the settings are unchanged. All outputs exist. | Warning; the existing files are baked. |
| The same, but an output is missing or there is no lock | Error, saying what to install. |
| The importer fails, a conflict, an unknown importer or option, a path outside the project, two imports with one output, an input that is another import's output | Error; `assets/` and the lock are unchanged. |

An import error does not stop the bake, but makes the exit code non-zero, so
`--build` and a CMake build fail.

### App and editor

- **Opening a project in the editor** bakes before the window appears, so it
  uses `--imports=skip`, then starts the stale imports as a normal background
  rebuild with its progress bar, unless `--rebake=false`. Until that ends, a baked
  file that is not there is a note in the log, not an error
  (`asset_manager::end_import_on_open()`). Everything else that bakes (`--mode=game
  --rebake`, `--build`, File > Build, CMake) uses `run`.
- **Refresh button:** runs the stale imports and bakes what is stale.
- **Rebuild menu:** each scope also runs its stale imports. New: *Reimport
  selected*, which forces the import behind the selected asset.
- **Inspector**, for any asset an import owns: the importer, its sources, whether
  it is up to date, *Reimport*, *Reimport and discard edits* (asks first) and
  *Detach*. The Assets panel runs these, so it must be open.
- **Detach** removes the section and the lock; the files become ordinary assets.
- **Rename and delete** of a generated asset or its owner are refused, with a
  hint to detach: the next import would bring the old name back.

## 9. Decisions

- **State beside the sources, not in `resources/`.** The bake cache is not
  committed, so keeping import state there would make every clone and CI run
  need Python and Blender. A separate file, because the `.meta` is written by
  people and the editor.
- **Inputs decide, never the outputs' bytes.** A GPU and a CPU render the same
  model slightly differently; comparing results would make machines import back
  and forth.
- **`"import"` in a `.meta`, not a file type of its own.** The pipeline already
  scans `.meta` files, and the settings sit with the asset they make.
- **Names from a registry, not commands.** Opening a project bakes it, so a
  command line in a `.meta` would let any downloaded project run code. Project
  importers would need an explicit consent by the user and are left out.
- **Importers stay Python subprocesses.** Rewriting them in C++ would gain
  nothing for GLB, which needs Blender.
- **A conflict is an error, not a warning.** Keeping the edit would leave art
  that never updates; taking the import would lose work.

## 10. Rules for the implementation

- No toolchain runs until the last import of the run has been merged or has
  failed (section 4).
- Importers only write into staging; only the merge writes into `assets/`.
- Every path of a section, lock, report or staging folder is checked: inputs
  inside the project, outputs inside `assets/`, no links leading out.
- `.meta` files are read and written with `nlohmann::ordered_json` here:
  bison's JSON loses key names and wide integers.
- Every caller of `parse_asset_meta()` must accept an import-only `.meta`, with
  no toolchain or sources: the processor, the Assets panel, the Inspector and
  the thumbnail generator.
- `src/toolchains` is also linked into the engine, so the import phase must not
  add dependencies to it.
- Linux, MSVC and MSYS2. The browser build bakes with the native processor.

## 11. Tests

- C++, with a fake importer script (skipped without Python): each stale rule and
  its absence (touched file, deleted `resources/`, `--force`); a dependency found
  only by the report; baking of generated assets in the same run; no toolchain
  starting before the last import, with an owner that sorts after the assets it
  generates; filters; every
  row of both tables above; paths leading out.
- C++, no Python: merge rules, `.meta` merge, lock round trip, CRLF.
- Python: each importer through `--request`, with the inputs it reports
  (`.tmx` with an external `.tsx`; `.gltf` with buffers); unknown options.
- Editor: refused rename and delete, detach, forced import.

## 12. Known limits

- An edited generated `.prefab` or `.tileset.json` conflicts as a whole. Put
  changes on an instance, or on a prefab nesting the generated one; set tile
  properties in Tiled.
- Generated files go to the importers' fixed folders (`textures/`, `prefabs/`,
  `tilesets/`), wherever the owner is.
- A changed file is noticed when the project is opened, refreshed, rebuilt or built, not
  while the editor is idle.
