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
| Tile animation | An animated tile; one frame rate per tile, so longer frames are repeated. |
| Tile custom properties | Tile properties; `collision`, `nav_cost` and `ramp_heights` set the built-ins. |
| Tile collision shapes | `collision: Full` (the shape itself is not kept). |
| Layer name, offset, opacity, tint, visibility | Child object name, pose position, tilemap color, object visibility. Group layers are flattened. |
| Finite and infinite maps | Cell coordinates are kept, including negative ones. |

Layer data may be XML, CSV or base64 (uncompressed, zlib or gzip).

Not imported: isometric, staggered and hexagonal maps; object and image
layers; terrain (Wang) sets; parallax factors; tile offsets; zstd data.
