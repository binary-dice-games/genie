# genie

The genie 2D game engine: the editor and the game player in one program.
Make a game with it as it is: no compiler and no genie source code needed.
Full guide: `docs/releases.md` in the genie repository.

## What is here

| File | What it is |
|---|---|
| `genie` (`genie.exe`) | The editor and the player |
| `genie_asset_processor` | The asset baker; the editor runs it for you |
| `projects/demo/` | The demo project: one scene per engine feature |
| `tools/pack_project.py` | Packs a built game into one file for the browser player |
| `tools/serve.py` | Serves the browser player on your machine |
| `tools/import/` | Importers for Aseprite, Tiled and 3D models, run for `.meta` files with an `"import"` section |
| `resources/`, `licenses/`, `*.dll` | Files the engine needs; keep them beside `genie` |

## Make a game

```sh
genie --new_project=path/to/my_game      # create it and open it in the editor
genie --project=path/to/my_game          # open it again later
```

In the editor, add scenes (File > New Scene, then Save Scene As) and build
your levels. Put images, sounds, fonts and scripts in the project's
`assets/` folder, each with a `.meta` file naming the toolchain that bakes
it, e.g. `scripts/player.meta` for `scripts/player.py`:

```json
{"toolchain": "script", "sources": [{"role": "script", "path": "player.py"}]}
```

The editor bakes them when the project opens and from the Assets panel; the
demo's `assets/` has an example of every kind. Play (Ctrl+P) runs the scene
in the editor; to run the game alone:

```sh
genie --project=path/to/my_game --mode=game
```

Ship it: File > Build (or `genie --project=path/to/my_game --build`) writes
the game to `my_game/build/`; anyone with this engine plays it with
`genie --project=my_game/build`.

## Play it in a browser

The genie web player is published on the genie GitHub Pages site. Pack the
built game into one file and put it on any web server that allows the
player's site to fetch it (CORS, `Access-Control-Allow-Origin`):

```sh
python3 tools/pack_project.py path/to/my_game/build -o mygame.data
```

Then open `https://<pages site>/?package=https://your.site/mygame.data`.
Use the player of the same version as this engine (`/vX.Y.Z/` on the site).

## Requirements

- Linux x86-64 (glibc 2.39 or newer, e.g. Ubuntu 24.04) or Windows 10/11
  x86-64.
- A Vulkan driver (the default renderer) or OpenGL 3.3 (`--renderer=sdl3_gl`).
- Only for shader and post-effect assets: `glslc` on `PATH` (Linux:
  `apt install glslc`; Windows: the Vulkan SDK).
- Only for `tools/*.py`: Python 3; to import art also `pip install Pillow`,
  for 3D models `pip install bpy numpy Pillow OpenEXR`.

`genie --help` lists every option.
