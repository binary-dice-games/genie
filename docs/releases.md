# genie — Releases

A genie release is the engine, ready to use: download it, make a game in
the editor and play it, natively or in a browser, without building genie.
Releases are made by GitHub Actions from a version tag.

## The release files

| File | What it is |
|---|---|
| `genie-X.Y.Z-linux-x86_64.tar.gz` | The engine for Linux x86-64 (glibc 2.39+, e.g. Ubuntu 24.04) |
| `genie-X.Y.Z-windows-x86_64.zip` | The engine for Windows 10/11 x86-64 (MSVC runtime included) |
| `genie-X.Y.Z-web.zip` | The browser player with the demo, published on GitHub Pages under `/vX.Y.Z/` |
| `SHA256SUMS` | Checksums of the above |

An engine archive unpacks to one folder; keep its files together, the
engine finds them beside its executable (`app/install_layout.hpp`):

```
genie-X.Y.Z-<platform>/
  genie[.exe]                   editor and player (the full build, editor included)
  genie_asset_processor[.exe]   asset baker, run by the editor and --build
  resources/sketch/             built-in sketch symbols and fonts
  projects/demo/                the demo project, sources and baked
  tools/pack_project.py         packs a built game for the browser player
  tools/serve.py                serves the browser player locally
  tools/import/                 importers for Aseprite, Tiled and 3D models
  licenses/                     third-party licenses
  README.md, LICENSE            (Windows: the DLLs it needs)
```

Running it needs a Vulkan driver (the default `sdl3_gpu` renderer) or
OpenGL 3.3 (`--renderer=sdl3_gl`). Baking shader and post-effect assets
needs `glslc` on `PATH` (Linux: `apt install glslc`; Windows: the
[Vulkan SDK](https://vulkan.lunarg.com/)); no other asset type does, and the
shipped demo is already baked. Importing art ([importing.md](importing.md))
needs Python 3 and the importer's modules.

## Making a game

```sh
genie --new_project=my_game     # creates my_game/ and opens it in the editor
genie --project=my_game         # opens it later (or run genie inside my_game/)
```

`--new_project` writes `genie.project`, an empty startup scene
(`assets/scenes/main.scene`), the startup package `main` covering all of
`assets/` ([packages.md](packages.md)) and a `.gitignore` for the baked
`resources/`, the `build/` output and `.genie/`, the saves of the played game. Without arguments `genie` opens the
demo project; its scenes show each feature.

In the editor, File > New Scene and File > Save Scene As add scenes; the
Hierarchy's Create menu and the Inspector build them. Assets are source
files in `assets/` with a `.meta` file beside them naming the toolchain that
bakes them ([spec/13_asset_toolchains](../spec/13_asset_toolchains/DESIGN.md));
the editor bakes new and changed ones when the project opens and from the
Assets panel. For example:

```json
{"toolchain": "texture_atlas", "sources": [{"role": "images", "path": "characters"}], "output_name": "characters", "filter": "nearest"}
{"toolchain": "script", "sources": [{"role": "script", "path": "player.py"}]}
{"toolchain": "copy", "sources": [{"role": "file", "path": "jump.wav"}]}
```

(`textures/characters.meta` packs the folder `textures/characters/` into an
atlas, `scripts/player.meta` a Python behaviour ([scripting.md](scripting.md)),
`audio/jump.meta` a sound.) The demo's `assets/` has a `.meta` for every
kind of asset. Play (Ctrl+P) runs the open scene inside the editor;
`genie --project=my_game --mode=game` runs the game alone.

To ship it, File > Build (or `genie --project=my_game --build`) writes the
playable game to `my_game/build/` ([packages.md](packages.md)): run it with
`genie --project=my_game/build` from the same engine version. Project C++
extensions ([extensions.md](extensions.md)) need a source build of genie;
everything else works with the release.

## The engine in the browser

`genie-X.Y.Z-web.zip` is the WebAssembly player ([building.md](building.md#webassembly-browser-build))
with the demo. `.github/workflows/pages.yml` publishes on GitHub Pages:

- at the site's root (<https://binary-dice-games.github.io/genie/>), a page
  that lists every game of [examples/](../examples/README.md), playable,
  built from `main` on each push;
- under `/vX.Y.Z/`, the player of each published release.

A new `examples/<game>/` with a `genie.project` appears there by itself: its
name and description come from the manifest, its picture from the browser test
(`tests/wasm/games_test.cjs`) that must pass before the site is deployed. To
build the site locally, after a native and a `wasm-release` build:

```sh
python3 tools/wasm/build_site.py games --genie build/app/genie -o build/games
python3 tools/wasm/build_site.py site --player build-wasm-release/app --games build/games -o build/site
node tests/wasm/games_test.cjs build/site --screenshots
python3 tools/wasm/serve.py build/site --port 8000
```

Playing over the network does not work in a browser, which has no UDP sockets.

Any other game plays from the address of its data file:

```sh
genie --project=my_game --build
python3 tools/pack_project.py my_game/build -o mygame.data
# upload mygame.data, then open
#   https://<owner>.github.io/genie/vX.Y.Z/?package=https://my.site/games/mygame.data
```

- `package` is a path on the player's site or an `http(s)` URL. A file on
  another site must be served with CORS (`Access-Control-Allow-Origin: *`
  or the player's origin); GitHub Pages and most object stores do this for
  public files. The player and the data file must come from the same engine
  version: link to the `/vX.Y.Z/` you packed with, since the root follows `main`.
- With `pack_project.py --on-demand`, upload `mygame.packages/` beside the
  data file; the player downloads levels from there as they load.
- The other query parameters are command-line flags
  (`&width=1600&height=900`, [examples.md](examples.md#flags)).
- Each game's scripts run in the player's page, sandboxed
  ([scripting.md](scripting.md)); save games of every game played on the
  site share its browser storage, kept apart by project name.
- GitHub Pages cannot send the COOP/COEP headers the player's threads need:
  `coi-serviceworker.js` adds them, and the page reloads itself once on the
  first visit.

To try a player locally: unzip `genie-X.Y.Z-web.zip` and run
`python3 tools/serve.py <dir> --port 8000`.

## Making a release

1. On `main`, set the version in `CMakeLists.txt`
   (`project(Genie VERSION X.Y.Z ...)`) and commit.
2. Tag that commit and push the tag:

   ```sh
   git tag vX.Y.Z
   git push origin vX.Y.Z
   ```

3. When the `release` run is green, open the draft release it made (linked
   from the run's summary), check its notes (generated from the merged pull
   requests) and files, and click **Publish release**. That starts the
   `pages` workflow, which adds its browser player. To drop a bad
   draft, delete it and its tag.

A tag that is not `v` plus the `CMakeLists.txt` version fails at once. A tag
`vX.Y.Z-<suffix>` makes a draft prerelease; Pages skips prereleases. Running
`release` by hand (Actions, "Run workflow") is a dry run: everything is
built and checked, the files are the run's `release-files` artifact, nothing
is published. `pages` can also be run by hand to redeploy.

| Job | Does |
|---|---|
| `check` | Tag = `CMakeLists.txt` version |
| `native` | Linux and Windows Release builds with `GENIE_RELOCATABLE=ON`, packed by `cpack` (`cmake/Release.cmake`), then `.github/scripts/release-smoke.sh` on the unpacked archive: `--version`, the demo found and already baked, `--new_project --build` with the archive's own baker, and (Linux) the new game played offscreen; Linux also packs the demo for the web |
| `web` | The `wasm-release` player, the site (`.github/scripts/web-site.sh`) and the browser smoke test (`tests/wasm/smoke_test.cjs`) |
| `release` | `SHA256SUMS`, the draft release with every file |

### One-time setup

- **Pages.** Settings > Pages > Source: **GitHub Actions**.
- **Submodules.** `extern/wish` and its `extern/bison` are public, so no
  secret is needed. If they become private again, add
  `GENIE_SUBMODULES_TOKEN`, a fine-grained token with Contents read access to
  them (`release.yml` uses it; `pages.yml` would need it too).

### Building a release archive locally

```sh
cmake -S . -B build-release -DCMAKE_BUILD_TYPE=Release -DGENIE_RELOCATABLE=ON -DGENIE_BUILD_TESTS=OFF
cmake --build build-release --config Release
cpack --config build-release/CPackConfig.cmake -C Release   # build-release/dist/genie-X.Y.Z-<platform>.*
```

`GENIE_RELOCATABLE` compiles in no path of the build tree (the demo, the
baker, the sketch resources, `glslc`): without it the archive's engine
would still use the build tree on the machine that built it.
`cmake --install build-release --prefix <dir>` lays out the same files
without archiving them.
