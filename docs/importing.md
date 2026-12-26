# genie — Importing assets

Importers under `tools/import/` convert other formats into genie asset
**sources**; build or rebake the project afterwards as usual. Sounds need no
importer.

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

| Option | Meaning |
|---|---|
| `--name` | Asset name (default: the input file name). |
| `--force` | Overwrite assets this tool did not create. |

Re-importing replaces the generated files, so edits to them (or tiles
painted into the prefab itself) are lost. Existing `.info` files are kept.

### How Tiled content maps

| Tiled | genie |
|---|---|
| Tile | A loose tile whose id is its first-import gid. Fully transparent tiles are dropped. |
| Horizontal, vertical, diagonal flips | Extra tiles with flipped images. |
| Corner Wang set (terrain) | One terrain group per color name (equal names merge across sets and tilesets); tiles get its corners, so genie paints transitions. |
| Tile and terrain probability | Tile `weight` (tile probability times that of each terrain in it). |
| Tileset image | A stamp group named after the tileset, laid out like the image; drag over it in the Tiles panel to paint any rectangle of it. A terrain tile appears in the stamp as a copy. |
| Tile animation | An animated tile; one frame rate per tile, so longer frames are repeated. |
| Tile custom properties | Tile properties; `collision`, `nav_cost` and `ramp_heights` set the built-ins. |
| Tile collision shapes | `collision: Full` (the shape itself is not kept). |
| Layer name, offset, opacity, tint, visibility | Child object name, pose position, tilemap color, object visibility. Group layers are flattened. |
| Finite and infinite maps | Cell coordinates are kept, including negative ones. |

Tiles that are only later frames of an animation are left out unless the map
uses them. Mirrored tiles are loose: they join no stamp or terrain.

### Using Tiled as the map editor

Edit the map in Tiled, save, run the same command again and rebuild:
instances of the prefab update with it. Group ids are positions, so adding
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
| `prefabs/<name>.prefab`, `.meta`, `.info` | An object, animated if the model is. Animations are named `<clip>-<direction>` (`walk-down-left`). |
| `textures/<name>-tiles/`, `.meta`, `.info` | The same frames cut into tiles. |
| `tilesets/<name>.meta`, `.info` | A tileset with a [stamp](tilemaps.md#painting-a-map) per clip and direction, to paint in the Tiles panel. |

Use the prefab for what moves, the stamps for scenery: the tiles of a map share
one animation clock.

| Option | Meaning |
|---|---|
| `--output both\|sprite\|tileset` | What to write (default both). |
| `--view isometric\|top\|side\|overhead` | The genie view to render for, one or more (default `isometric`); several get a set each, `<name>-<view>`. `top` looks down at 45 degrees, `overhead` straight down. |
| `--directions 1\|4\|8` | Ways the model faces (default 4 if animated, else 1). In the isometric view 1 and 4 are the diagonals its cells run along. |
| `--height`, `--cells-per-meter` | The model's height in cells, or a scale (default 1 cell per metre). |
| `--tile-size`, `--cell-size` | Pixels per cell (32, 64, ...) and world units per cell (the scene's Cell Size). 64 on a 32 unit cell doubles the detail. |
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
| `isometric` | A [block stamp](tilemaps.md#block-stamps): three sides of a box of cells around the object. Paint it with any surface chosen. |
| `top`, `side` | A wall: choose the **Wall** surface; its rows go up a level each. |
| `overhead` | A floor stamp. |

They need a map that takes walls ([Cell Divisions](tilemaps.md#the-scene-grid) 1),
except `overhead`. Isometric stamps are drawn right only from the direction they
were rendered for, the default one; turning the camera takes them apart. An
object covers its whole box, so nothing passes under an overhang.

Tiles of 64 pixels on a 32 unit cell log a warning that they do not divide the
cell; they are drawn at the cell's size, as wanted.

Transparent materials get a hard edge at half opacity, and glowing materials
glow only in `lit` images.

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

Edit the sprite, save, run the same command again and rebuild. Pass every file
of the atlas each time: images of files left out are removed. Re-importing
replaces the generated files, including prefabs, so put gameplay components on
instances or on a prefab that nests the imported one. Existing `.info` files
are kept. Prefabs of removed sprites are not deleted.

In a project that uses [packages](packages.md), put the new assets in one the
scene links.
