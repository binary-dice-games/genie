# genie — Importing assets

Importers under `tools/import/` convert other formats into genie asset
**sources**; build or rebake the project afterwards as usual.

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
| `--depth`, `--depth-step` | Pose depth of the bottom layer (0.9) and the decrease per layer above it (0.005), for `Depth`-sorted layers. |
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

Not imported: isometric, staggered and hexagonal maps; object and image
layers; edge Wang sets and Wang tiles with unset corners; parallax factors;
tile offsets; zstd data.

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
| `prefabs/<sprite>.prefab`, `.meta`, `.info` | An animated object playing the first tag; the `.info` lists the animations and frame rate. |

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
