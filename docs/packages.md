# genie — Asset Packages

A shipped game reads its content from **packages**: zip archives
(`.package`) that the player mounts into its virtual file system. The editor
keeps working on the loose files in `assets/`; a **build** bakes the project
and packs `resources/` into packages plus a player project. Design:
[spec/36_asset_packages/DESIGN.md](../spec/36_asset_packages/DESIGN.md).

## Declaring a package

A file `<name>.package.meta` in a folder under `assets/` declares package
`<name>` (letters, digits, `_`, `.`, `-`). It covers that folder and every
subfolder, except a subfolder with its own declaration. Every baked file
belongs to the nearest declaration above it.

```json
{
  "description": "Forest levels and their tiles",
  "exclude": ["drafts/*"],
  "include": ["fonts/Karla.ttf"],
  "compression": "auto"
}
```

All keys are optional; `{}` is a valid declaration.

| Key | Meaning |
|---|---|
| `exclude` | Globs, relative to the folder, of baked files left out. |
| `include` | Resource-relative files or globs outside the folder added to this package (a file claimed twice is a build error). |
| `compression` | `auto` (store already-compressed formats such as PNG, deflate the rest), `store` or `deflate`. |
| `description` | Shown in the Build window and the catalog. |

`genie.project` names the **startup package**, mounted for the whole run.
It must hold the startup scene, the input maps and the loading scene:

```json
{ "startup_scene": "scenes/hub.scene", "startup_package": "core" }
```

## Linking packages to a scene

A scene may use files from its **visible set**:

1. the package that contains the scene file;
2. the startup package;
3. the packages **linked** in the scene's `"packages"` list.

Links are set by hand. In the Inspector's Scene section, drag a package
folder from the Assets panel onto **Add Package** (or onto a linked entry to
replace it); the delete button unlinks. Choose **All Packages** in the Assets
panel to see packages that are not linked yet. The Assets panel's
**Link Package** button links the selected file's package. The
Assets panel shows only the visible set (**Linked Packages**) unless **All
Packages** is chosen; files of unlinked packages are then dimmed, and files
in no package are marked `*`. Dropping one of them into the scene
links its package in the same undo step. Linking is not transitive: if a
prefab from `enemies` uses an atlas in `common`, the scene links both.

From an agent, set the scene's `"packages"` field with `set_fields`
([mcp.md](mcp.md)), or edit it in the editor's inspector.

## Building

- Editor: **Build** on the toolbar or **File > Build** (Ctrl+B); **Build
  and Run** (Ctrl+Shift+B) starts the player when the build succeeds;
  **Clean Build** recompresses everything. A modal window shows the progress
  and every packed file, with Cancel. With unsaved changes it first asks
  whether to save, because the build packs the files on disk.
- Command line: `genie --project=<dir> --build` (`--clean_build` to ignore
  the cache); exit code 0 on success, 1 on failure.
- Agents: the `build_packages` and `list_packages` MCP tools.

The build bakes changed sources first, and the open editor reloads the loaded
assets whose baked file is new.

Builds are **incremental**. A package whose declaration and files did not
change is not rewritten. A changed package copies its unchanged files from
the previous package without recompressing them, and compresses only new or
changed files.

The build fails when a scene uses a file outside its visible set (the error
names the scene, the file and its package), when a dependency is in no
package, or when a scene links an unknown package. It warns about baked
files in no package (they will not ship) and links a scene does not seem to
use. Only the assets a scene refers to are checked; files that scripts
open by name are checked in play mode (below).

Output, in the project's `build_dir` (default `build/`):

```
build/
  genie.project        player manifest ("packaged": true)
  packages/
    catalog.json       packages, their files and each scene's packages
    <name>.package
  .genie_package_cache.json
```

## Running packaged

```sh
genie --project=<project>/build --mode=game
```

The player mounts the startup package. Loading a scene mounts its packages,
and unloading it releases them. Mounts are reference counted, so a package
the next scene also uses stays mounted through a scene switch. A packaged
project cannot be opened in the editor.

## Downloading packages on demand

A built player can download each package the first time it is needed, so a
game starts with only its menu. Give it the address the packages are served
from: `"packages_url"` in `genie.project` (the build copies it into the player
manifest) or `--packages_url=<url>`.

Ship the player with `genie.project` and `packages/catalog.json`, and serve the
build's `packages/*.package` at that address:

```sh
genie --project=<shipped dir> --packages_url=https://example.com/mygame/
```

- At launch the startup package and the first scene's packages are downloaded
  before the window opens (any of them already in `packages/` is used as is).
- `genie.scene.load_async` downloads what the scene needs, then loads it; the
  loading screen's progress covers both.
- `genie.scene.load` and `genie.packages.mount` cannot wait: they raise until
  the package is there. Use `load_async`, or `download()` it beforehand.
- Downloads are stored in `packages/`, which must be writable, and reused while
  they match the catalog. A new build ships a new catalog.
- Use HTTPS: packages carry scripts, and only their size and build id are
  checked.

In the browser the same applies, with the page choosing the address; see
[building.md](building.md#webassembly-browser-build).

To split a game, give each level its own directory with its scene, its assets
and a `.package.meta`, put shared art in a package the levels link, and keep
the startup package to the menu, the loading screen and the input maps.

## Play mode in the editor

Play mode refuses to read a file the player would not have mounted, so
missing links show up before a build: the Log names the file, its package
and the scene to link it to. Files in no package are still read but logged
once as a warning. Edit mode is not filtered.

## Scripts

Content chosen at run time (DLC, a level picked from a menu) can be
mounted explicitly; see [scripting.md](scripting.md):

```python
genie.packages.mount("forest")     # one reference
genie.packages.unmount("forest")   # released at the next frame boundary
genie.packages.mounted()           # [{"name": ..., "references": ...}]
genie.packages.find_package("textures/oak.atlas")

# Fetch a level ahead of time (needs a packages_url; see above).
genie.packages.download("level2")          # returns at once
genie.packages.download_status("level2")   # {"state": ..., "progress": ...}
```

A script that loads another scene needs no link: that scene mounts its
own packages.

## The demo project

`projects/demo` ships five packages:

| Package | Folder | Linked by |
|---|---|---|
| `core` (startup) | `assets/` | every scene (startup) |
| `sfx` | `assets/audio/sfx/` | physics, triggers |
| `ambience` | `assets/audio/loops/` | audio |
| `video` | `assets/video/` | video |
| `tilesets` | `assets/tilesets/` | the four tilemap scenes |

Music stays in `core`: the demo's scripts choose tracks by name, which the
build cannot see. Each saved demo scene holds its own links (its
`"packages"` field). On this container the build of the demo takes about 4 s
clean (bake included), 0.1 s with nothing changed and 0.1 s after one
script changed.
