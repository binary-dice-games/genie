# genie — Importing assets

Importers turn files of other tools (sprite sheets, Aseprite, Tiled, 3D models) into genie
asset **sources**. Describe an import once in a `.meta` file; from then on every
build runs it again when the art changed. Sounds need no importer
([below](#sounds-wav-mp3-flac-ogg)).

## Setting up an import

1. Put the art inside the project but outside `assets/`, by convention in
   `art/`: `my_game/art/hero.aseprite`.
2. Write `assets/textures/<name>.meta`, where `<name>` is the asset to make:

   ```json
   {
     "import": {
       "importer": "aseprite",
       "sources": ["../../art/hero.aseprite"],
       "options": {"no_prefab": false}
     }
   }
   ```

3. Install what the importer needs (below) and open the project, or rebuild its
   assets. The importer writes its images, `.meta`, `.info` and prefab files
   under `assets/`, and they are baked in the same run.

| Key | Meaning |
|---|---|
| `"importer"` | `sheet`, `aseprite`, `tiled` or `glb`. |
| `"sources"` | The input files, relative to the `.meta`. |
| `"options"` | Optional. The importer's options from the tables below, with `_` for `-`: `true` is a flag, an array gives several values (`"view": ["isometric", "top"]`). Options naming a file are relative to the `.meta`. Not `--name`, `--assets`, `--force` or `--device`. |

One import may make several assets. All imports run before anything is baked.

### When an import runs again

When its section, the importer's version or the **content** of a file it read
changed, including files the source refers to (a map's `.tsx` tilesets and
images, a `.gltf`'s buffers and textures), or when a file it made is missing. Not
because of a new timestamp, a forced rebuild or a deleted `resources/`.

The state is in `<name>.import.lock` beside the `.meta`. **Commit it together
with the files the import made**: whoever has them builds without Python, the
importers' modules or the art.

### Editing imported assets

Edits of the generated files are kept. In a `.meta`, such as an atlas with
colliders or named points added in the Inspector, they are merged with what a new
import brings. Any other file that was both edited and changed by the import is
a **conflict**: the import fails, changes nothing and names the file. Then
revert the edit, discard it (*Reimport and Discard Edits*, or
`--overwrite_edits`), or detach the import. Put gameplay components on
instances, or on a prefab that nests the imported one.

An imported asset cannot be renamed or deleted, since the next import would
bring it back. *Detach* removes the import and leaves its files as ordinary
assets.

A `.meta` for files imported earlier by hand takes them over if they are
identical to what the import makes; otherwise they are conflicts, and
`--overwrite_edits` settles it once.

### In the editor

Changed imports run in the background after a project opens, with the Assets
panel's progress bar, and whenever assets are refreshed (the panel's refresh
button, which also bakes new and changed assets) or rebuilt. Rebuild > *Reimport
Selected* runs one even if nothing changed. The Inspector shows an imported
asset's importer, sources and state, with *Reimport*, *Reimport and Discard
Edits* and *Detach*.

### On the command line and in CI

`genie --build`, `genie --mode=game --rebake` and `genie_asset_processor` run
changed imports. The processor's options:

| Option | Meaning |
|---|---|
| `--imports=run\|skip\|check` | Run changed imports (default); skip them with a warning; or fail if there is one, for CI: it needs neither Python nor Blender. |
| `--force_imports` | Import again even if nothing changed. |
| `--overwrite_edits` | Discard edits of the generated files. |
| `--only_meta=<file>` | Only this asset, or the import that makes it. |
| `--project_dir` | The project, if not the folder above `--assets_dir`. |
| `--python`, `--importers_dir` | The Python and the importer scripts to use. |

Python is `--python`, else the environment variable `GENIE_PYTHON`, else
`python3` or `python` on the `PATH`. Set `GENIE_PYTHON` for 3D models, whose
`bpy` module wants a certain Python version. If Python, a module or the art is
missing, a changed import is a warning and the files there are baked; it is an
error if they do not exist yet.

### Running an importer by hand

Every importer is also a script, for a one-time conversion: the commands below.
It writes no lock, and **replaces** the files it made before, edits included
(existing `.info` files are kept); build or rebake the project afterwards. An
engine release has the scripts in `tools/import/` too.

## Sounds (`.wav`, `.mp3`, `.flac`, `.ogg`)

genie plays these files as they are, compressed ones included, on every
platform. Put the file in `assets/` with a `.meta` that copies it:

```json
{"toolchain": "copy", "sources": [{"role": "file", "path": "theme.ogg"}]}
```

| Format | Use it for |
|---|---|
| Ogg Vorbis (`.ogg`) | Music and long ambience: a seventh to a tenth of the WAV's size, and it loops without a gap. |
| WAV | Short, frequent effects: the cheapest to play. |
| FLAC | Lossless; typically 15-50% smaller than the WAV. |
| MP3 | Existing files. Encoders pad the ends, so loops may have a short gap. |

An `.ogg` file must hold a single Vorbis stream. Convert anything else (Opus,
AAC/M4A, WMA, ...) once with the ffmpeg CLI:

```sh
ffmpeg -i in.m4a -vn -c:a libvorbis -q:a 4 out.ogg
ffmpeg -i in.m4a -vn -c:a pcm_s16le out.wav
```

## Tiled maps and tilesets (`.tmx`, `.tsx`)

```sh
pip install Pillow
python tools/import/tmx_import.py path/to/Dungeon1.tmx --assets my_game/assets
```

| Output under `assets/` | Contents |
|---|---|
| `textures/<name>/`, `<name>.meta`, `.info` | Atlas sources: one sheet per Tiled tileset (sliced into tiles), plus animation frames and flipped tiles. |
| `tilesets/<name>.tileset.json`, `.meta`, `.info` | One genie tileset holding the tiles of every Tiled tileset. |
| `prefabs/<name>.prefab`, `.meta`, `.info` | Maps only: an object with one `TilemapComponent` child per tile layer. |

Place the map by instantiating the prefab ([prefabs.md](prefabs.md)). In a
project that uses [packages](packages.md), put the new assets in one the
scene links.

Several maps in one command, or in one `"sources"` list, share the atlas and the
tileset `<name>`, and make a prefab each, named after its file.

| Option | Meaning |
|---|---|
| `--name` | Asset name (default: the first input's file name). |
| `--view top\|side` | The map lies on the floor (default), or [stands up](#maps-for-a-side-view). |
| `--thickness N` | With `--view side`: how many cells deep the blocks are (default 1). |
| `--force` | Overwrite assets this tool did not create. |

### How Tiled content maps

| Tiled | genie |
|---|---|
| Tile | A loose tile whose id is its first-import gid. Fully transparent tiles are dropped. |
| Horizontal, vertical, diagonal flips | Extra tiles with flipped images. |
| Corner Wang set (terrain) | One terrain group per color name (equal names merge across sets and tilesets); tiles get its corners, so genie paints transitions. |
| Tile and terrain probability | Tile `weight` (tile probability times that of each terrain in it). |
| Tileset image | A stamp group named after the tileset, laid out like the image; drag over it in the Tiles panel to paint any rectangle of it. A terrain tile appears in the stamp as a copy. |
| Tile animation | An animated tile; one frame rate per tile, so longer frames are repeated. |
| Tile custom properties | Tile properties; `collision`, `occluder`, `ambient_occluder` (string), `one_way` (bool), `nav_cost` and `ramp_heights` set the built-ins. |
| Tile collision shapes | `collision: Full` (the shape itself is not kept). |
| Layer name, offset, opacity, tint, visibility | Child object name, pose position, tilemap color, object visibility. Group layers are flattened. |
| Finite and infinite maps | Cell coordinates are kept, including negative ones. |

Tiles that are only later frames of an animation are left out unless the map
uses them. Mirrored tiles are loose: they join no stamp or terrain.

### Maps for a side view

`--view side` makes the ground of a [side-scroller](tilemaps.md#side-view-platformers)
from a map drawn as one sees it in Tiled. The map's lowest row is level 0 (in an
infinite map, the row above y = 0). Every tile becomes a block whose front shows
the tile, solid if the tile's `collision` is not `None`.

| In Tiled | Effect |
|---|---|
| Tile property `top` (string) | The tile shown on the top of its blocks; without it, the front again. |
| Tile property `side` | The same for left, right and bottom. |
| Tile property `one_way` (bool) | A plank: only a front, and a top if it has one, to jump up through. |
| Layer property `thickness` (int) | Depth of the layer's blocks in cells, instead of the option's. 0: only pictures, no blocks; they are not solid (the tilemap's *Collision* is off). |
| Layer property `collision` (bool) | Whether the layer is solid where its tiles are, e.g. `true` for a flat ground with `thickness` 0, `false` for scenery made of blocks. Works for maps seen from above too. |
| Layer property `depth` (int) | The depth row of the layer's front, 0 by default. Negative rows are farther away: scenery that moves more slowly under [perspective](perspective.md). |

`top` and `side` name tiles by their id in Tiled: `5` in the same tileset,
`floors:5` in the map's tileset called `floors`, and `floors:0,1,2` for one of
several, picked by cell. Hidden sides get no tile. Tiles with a ramp have only a front.

### Using Tiled as the map editor

Edit the map in Tiled, save and rebuild (or run the command again): instances of the prefab update with it. Group ids are positions, so adding
terrains or tilesets can renumber the stamps scripts refer to.

Layer data may be XML, CSV or base64 (uncompressed, zlib or gzip).

Not imported: isometric, staggered and hexagonal maps (genie's grids are
orthogonal; see the [isometric view](perspective.md#isometric-view)); object and
image layers; edge Wang sets and Wang tiles with unset corners; parallax factors;
tile offsets; zstd data.

## 3D models (`.glb`, `.gltf`)

```sh
pip install bpy numpy Pillow OpenEXR
python tools/import/glb_import.py art/fox.glb --assets my_game/assets --height 2
```

Renders a model, animations included, into images. `bpy` is Blender as a Python
module (about 1 GB; it wants Python 3.13 and needs no display). Every frame is
written as colour, normal map and depth (16 bit, not used by genie yet).

| Output under `assets/` | Contents |
|---|---|
| `textures/<name>/`, `.meta`, `.info` | Atlas of upright sprite frames, all with one canvas and the model's origin as pivot. |
| `prefabs/<name>.prefab`, `.meta`, `.info` | An object, animated if the model is. Its images are named `<clip>-<direction>` (`walk-down-left`); it plays the set `<clip>`, so the engine shows the side each view sees ([directional sprites](perspective.md#directional-sprites)). Turn it with its pose's `facing`. |
| `textures/<name>-tiles/`, `.meta`, `.info` | The same frames cut into tiles; not for the isometric view. |
| `tilesets/<name>.meta`, `.info` | A tileset with a [stamp](tilemaps.md#painting-a-map) per clip and direction, to paint in the Tiles panel. |

Use the prefab for what moves, the stamps for scenery: the tiles of a map share
one animation clock. Isometric scenery is a [building](#as-a-building).

| Option | Meaning |
|---|---|
| `--output both\|sprite\|tileset\|building` | What to write (default both): a prefab, tiles, or a [building](#as-a-building). |
| `--view isometric\|top\|side\|overhead` | The genie view to render for, one or more (default `isometric`); several get a set each, `<name>-<view>`. `top` looks down at 45 degrees, `overhead` straight down. |
| `--directions 1\|4\|8\|16` | Ways the model faces (default 4 if animated, else 1). In the isometric view 1 and 4 are the diagonals its cells run along. |
| `--height`, `--cells-per-meter` | The model's height in cells, or a scale (default 1 cell per metre). |
| `--tile-size`, `--cell-size` | Pixels per cell (32, 64, ...) and world units per cell (the scene's Cell Size). 64 on a 32 unit cell doubles the detail. |
| `--isometric-width` | Of a building: pixels across one cell's diamond (default twice the tile size). |
| `--fps`, `--animations` | Frames per second (default 12); only these clips. |
| `--bake albedo\|ao\|lit` | Light in the colours, below (default `ao`). |
| `--shadow` | Also render the shadow on the ground, as a child of the prefab. |
| `--match-grid` | Stretch heights so that one metre up is exactly one level at the same scale. Without it objects keep their natural proportions. |
| `--center` | Stand the model on the middle of its bounds instead of its origin. |
| `--filter`, `--supersample`, `--samples` | Atlas filter, edge quality, light quality. |
| `--device auto\|gpu\|cpu` | What renders: a GPU if Blender finds one (`auto`, default; OptiX, CUDA, HIP, oneAPI or Metal), a GPU or fail, or the CPU. |
| `--name`, `--force` | As for the other importers. |

### Light

A GLB seldom has lights of its own, so the light is chosen here.

| `--bake` | Colours | Set on the object |
|---|---|---|
| `albedo` | The plain base colour; genie's lights do the rest. | Nothing. |
| `ao` | Darkened in creases. Suits any light. | Nothing. |
| `lit` | Lit and self-shadowed for good. | `emissive` 1 (the prefab has it), so genie does not light it again. Lower it to blend with genie's lights. |

`lit` and `--shadow` use a sun: `--sun AZIMUTH ELEVATION` in degrees, the azimuth
from the viewer and negative to the left. `--lights model` takes the lights in the
file, which turn with it, and `--lights rig.json` your own, fixed to the viewer:

```json
{"sky": {"color": [0.7, 0.8, 1.0], "strength": 0.4},
 "lights": [{"type": "sun", "azimuth": -50, "elevation": 45, "strength": 3, "color": [1, 0.95, 0.85], "angle": 8},
            {"type": "point", "position": [1, 2, 1.5], "strength": 100, "color": [1, 0.6, 0.3], "radius": 0.1}]}
```

Positions are metres to the right, toward the viewer and up from the model's
origin. On a tilemap `emissive` belongs to the whole map: paint `lit` stamps on
a map of their own.

### Painting the stamps

| View | Stamp |
|---|---|
| `top`, `side` | A wall: choose the **Wall** surface; its rows go up a level each. |
| `overhead` | A floor stamp. |

They need a map that takes walls ([Cell Divisions](tilemaps.md#the-scene-grid) 1),
except `overhead`.

Tiles of 64 pixels on a 32 unit cell log a warning that they do not divide the
cell; they are drawn at the cell's size, as wanted.

### As a building

```sh
python tools/import/glb_import.py art/mill.glb --assets my_game/assets --output building --view isometric top --height 3
```

writes one tileset with one [building](tilemaps.md#buildings): its box holds the model,
and every `--view` gets a picture per direction (4, or 1 with `--directions 1`), with
its pivot. Heights are stretched to the grid, as by `--match-grid`. It can have one
animation (`--animations`). Importing again keeps what you added to the tileset's
`.meta`, such as `solid`. To have several models in one tileset, move their images to one
atlas and their entries to one `"buildings"` list.

Transparent materials get a hard edge at half opacity, and glowing materials
glow only in `lit` images.

## Sprite sheets (`.png`)

```sh
pip install Pillow
python tools/import/sheet_import.py Idle.png Run.png --frame 32 32 --name hero --assets my_game/assets
```

For images with the frames of an animation side by side, all of one size, as
most asset packs have them. A `_` in a sheet's name becomes `-` in the atlas (`gem_green` is
`textures/gems.atlas#gem-green`): `_` separates name, animation and frame number. In a `.meta`:

```json
{
  "import": {
    "importer": "sheet",
    "sources": ["../../art/hero/Idle.png", "../../art/hero/Run.png"],
    "options": {"frame": [32, 32], "animations": ["idle", "run"], "frame_rate": 20, "pivot": [16, 32]}
  }
}
```

| Output under `assets/` | Contents |
|---|---|
| `textures/<name>/`, `<name>.meta`, `.info` | One atlas with every frame. |
| `prefabs/<sprite>.prefab`, `.meta`, `.info` | An object playing the sprite's first animation; the `.info` lists them all. |

| Option | Meaning |
|---|---|
| `--frame W H` | Size of a frame in pixels. Needed. |
| `--animations NAME...` | The name of each file's animation (default: the file name), or, for one file, of each of its rows. |
| `--frame-rate` | Frames a second (default 12). |
| `--pivot X Y` | The point of the frame placed at the object's position, in pixels (default: the middle). `16 32` is the feet in a frame of 32 x 32. |
| `--name` | Atlas name, and the sprite's (default: the first file name). |
| `--no-prefab` | Write the atlas only. |
| `--force` | Overwrite assets this tool did not create. |

- Blank frames at the end of a row are dropped. A file with several rows and one
  name is one animation, read row by row.
- **Several sprites in one atlas:** name animations `sprite/animation`, such as
  `ruby/idle ruby/spin emerald/idle`. Each sprite gets a prefab.
- The frame rate is the prefab's, for all its animations; change it where an animation is
  played if one needs another.

## Aseprite sprites (`.aseprite`, `.ase`)

```sh
pip install Pillow
python tools/import/aseprite_import.py art/hero.aseprite art/slime.aseprite --assets my_game/assets --name actors
```

The files are read directly, so Aseprite is only needed for editing. Each
file is one sprite, named after it, in a shared atlas.

| Output under `assets/` | Contents |
|---|---|
| `textures/<name>/`, `<name>.meta`, `.info` | One atlas holding every frame of every input file. |
| `prefabs/<sprite>.prefab`, `.meta`, `.info` | An object playing the first tag (a plain sprite if the file has one frame); the `.info` lists the animations and frame rate. |

| Option | Meaning |
|---|---|
| `--name` | Atlas name (default: the first file name). |
| `--no-prefab` | Write the atlas only. |
| `--force` | Overwrite assets this tool did not create. |

### How Aseprite content maps

| Aseprite | genie |
|---|---|
| Canvas | Every image has the canvas size; the mesh is that many world units. |
| Tag | An animation of the sprite. Reverse and ping-pong are written out as frames; the repeat count is ignored (use the component's `loop` and `iterations`). |
| No tags | Several frames become the animation `default`; one frame is a still image. |
| Frame duration | One `frame_rate` per sprite, shared by all its animations; longer frames are repeated. Steps are at least 10 ms. |
| Visible layers, groups, tilemap layers | Flattened per frame, with opacity, cel position and z-index. Hidden and reference layers are left out. |
| Layer or group named `normal` | The normal map, even when hidden. Unpainted pixels are flat. |
| Slice with a pivot | The image pivot (the slice named `pivot`, else the first one with a pivot; its first key). |
| RGBA, grayscale, indexed | RGBA. |

Layer blend modes Normal, Multiply, Screen, Overlay, Darken, Lighten, Hard
Light, Soft Light, Difference, Addition and Subtract are applied, approximately
for partly transparent pixels; others are drawn as Normal with a warning. Group
blend modes, user data and slice bounds are not imported.

### Using Aseprite as the sprite editor

Edit the sprite, save and rebuild. By hand, run the same command again with every
file of the atlas: images of files left out are removed, their prefabs are not
(an `"import"` section removes both).

In a project that uses [packages](packages.md), put the new assets in one the
scene links.
