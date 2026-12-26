# 62_glb_import -- design

Importing 3D models (`.glb`, `.gltf`) as genie sprites and tilesets: every
view, direction and animation frame is rendered to images the existing
toolchains bake, with colour, normal and depth, optionally with baked light.

Builds on: `spec/30_tilemaps/DESIGN.md` (tilesets, stamps),
`spec/53_view_directions/DESIGN.md` and `spec/57_one_tilemap_model/DESIGN.md`
(faces and levels), `spec/61_isometric_view/DESIGN.md` (projection, draw
order), `spec/07_rendering/DESIGN.md` (normal maps, `emissive`).

## 1. Scope

- `tools/import/glb_import.py`: an offline importer that writes asset
  **sources**, like the Tiled and Aseprite ones. The engine never loads a
  model.
- Two outputs from one render: **sprites** (atlas + animated prefab, any
  number of directions) and a **tileset** whose stamps paint the object onto a
  tilemap's volume, tile by tile, animated or not.
- **Block stamps**: a stamp that covers three sides of a box of cells, which
  an object seen in an isometric view needs (section 5).
- A fix of the tile toolchains for sliced animations (section 6).

Not in scope: realtime 3D, turning a painted object with the camera
(section 8), editing models.

## 2. Renderer

Blender as a Python module (`bpy`, Cycles on a GPU when it finds one, else
the CPU; `--device`), about 1 GB installed.

| Considered | Why not |
|---|---|
| `pyrender` | Unmaintained since 2021. |
| `moderngl` or a renderer of our own | glTF skinning, morph targets, material extensions, shadows and ambient occlusion would all have to be written. |
| Blender's EEVEE | Needs a GPU context; seconds per frame on a software one. |

Cycles gives what is needed without lights: base colour (through an AOV linked
to each material's colour input), normal and Z passes, at some hundredths of
a second per small frame. `bpy` is GPL; the importer is a separate offline
script and nothing of Blender ships in genie or a game.

Frames are rendered `--supersample` times larger with one sample per pixel and
reduced in numpy, weighting by coverage, so background never bleeds into
edges. Alpha is hard: a pixel at least half covered is opaque.

### Channels

| File | Contents |
|---|---|
| `_color` | sRGB base colour, or colour with baked light. |
| `_normal` | Camera space, `rgb = n * 127.5 + 128`, x right, **y down**, z to the viewer: genie's convention. |
| `_depth` | 16-bit grey, 0 far to 1 near, one range for the whole model. The atlas toolchain does not read it yet; it is kept for later use. |

## 3. Views

genie draws a point of the ground `g` screen units down per unit of depth and
`h` up per unit of height. An orthographic camera at elevation `atan(g / h)`
has those proportions up to a vertical stretch of `hypot(g, h)`.

| `--view` | `g`, `h` | Camera, natural | Camera, `--match-grid` | Used in genie's |
|---|---|---|---|---|
| `isometric` (default) | 1/2, 1 | 30 deg | 26.6 deg, stretched 1.12 | `Isometric` pitch |
| `top` | 1, 1 | 45 deg | 45 deg, stretched 1.41 | `Top` pitch, whose walls stand one cell per level |
| `overhead` | 1, 0 | 90 deg | same | `Top` pitch, seen straight down |
| `side` | 0, 1 | 0 deg | same | `Side` pitch |

**Proportions.** By default no stretch is applied, so objects keep their
natural shape. In the isometric view the ground is still 2:1, as genie draws it,
and heights are 13% shorter than genie's; in `top` ground and heights are both
drawn at 71%. `--match-grid` applies the stretch, for buildings whose floors
must meet the levels of the grid exactly.

**Directions.** The model is turned, not the camera, so a direction is where
the model faces on the screen: `down`, `down-right`, `right`, ... The
isometric view's four are the diagonals, which are the axes of its cells.

**Size.** glTF is in metres: `--cells-per-meter` (default 1) keeps models of a
project in proportion; `--height` sets a model's height in cells instead.

## 4. Light

A GLB rarely holds lights: they are the optional `KHR_lights_punctual`
extension. Light is therefore an input of the tool.

| `--bake` | Colour image | For |
|---|---|---|
| `albedo` | Base colour only | Engine lights do everything. |
| `ao` (default) | Base colour darkened in creases | Engine lights, with contact detail. No direction is baked, so nothing contradicts them. |
| `lit` | Fully lit, with self shadows and bounced light | Best looking; the light is fixed. |

`lit` takes `--lights sun` (a warm sun from `--sun AZIMUTH ELEVATION` and a sky),
`--lights model` (the file's own lights) or a JSON file. The sun stays put
as the model turns; the model's own lights turn with it. Prefabs of `lit`
sprites set `emissive` to 1, so the engine does not light them again; a
value between blends baked and live light. On a tilemap `emissive` belongs to
the whole map, so lit objects go on a map of their own.

`--shadow` renders the shadow on the ground as its own sprite with its own,
larger canvas, a child of the prefab: baked into the colour image it could not
lie under other objects. Tiles do not get one, since a shadow crosses cells
other tiles may own. The prefab's root then holds two children, `Shadow` and
`Sprite`, because a parent is always drawn before its children.

## 5. Tilesets

A tile is `--tile-size` pixels (32, 64, ...) and covers one map cell whatever
its size, so 64 on a 32 unit grid gives twice the detail.

**`top` and `side`.** The render is cut into tiles: one ordinary stamp, painted
on the **Wall** surface, whose rows rise a level each. **`overhead`** is an
ordinary floor stamp.

**`isometric`.** No flat stamp works: genie draws a tilemap's tiles as faces of
cubes. The object gets a box of `W x D x H` cells around it. The render is
projected back onto the three faces of that box the view shows, south,
east and top; drawing those faces reproduces the render exactly. The draw
order then handles the object as it does any block.

With `ground = (x - y, x + y) / sqrt(2)`, screen right is `u = ground.x` and
down is `v = ground.y / 2 - z`. Each face texel's `(u, v)` is looked up in the
supersampled render, so nothing is filtered twice. Normals stay in camera
space, since genie does not turn the normals of walls and raised floors there.

One box serves every clip of a direction, so clips can replace one another.

### Block stamps

A block stamp is a stamp whose layout is the box unfolded, with the field
`block_depth` = D > 0:

```
          W        D
      +--------+------+
   D  |  top   | empty|      size = [W + D, D + H]
      +--------+------+
   H  | south  | east |
      +--------+------+
```

The top's rows run north to south. The south face's columns run west to east
and the east face's **south to north**, so its first column joins the south
face at the corner; their rows go from the top level down.

Why a layout of an ordinary stamp rather than a new kind of group or a list of
placements: one sliced image, one animation, one entry in the Tiles panel with
a readable preview; ids, variants, weights, picking and the Inspector's tile
properties work unchanged; and the baked format gains one integer.

- `anchor` is a cell of the top face, i.e. of the footprint. Default: the front
  left one.
- The corner without a face must be empty: the bake fails otherwise.
- The importer anchors blocks at the middle of the footprint, where the
  model's origin is.
- `block_placement()` maps a layout cell to its cell, face and level;
  `place_wall_stamp()` uses it for a block whatever the heading, so the
  painting tools, MCP and scripts share it. A block ignores the painted
  surface (Floor, Wall, ...): it stands on the active level.
- A `region` (part of the stamp chosen in the panel) places only those pieces,
  where the whole block would have them.
- `find_block()` gives every piece of the intact block a face belongs to; the
  eraser removes it whole (Shift: one piece), as for flat stamps. With a block
  as the brush, the eraser takes the block standing over the hovered cell
  (`find_block_over()`) and spares the ground there.
- Blocks need a map that takes walls (Cell Divisions 1). Elsewhere placing one
  changes nothing, and MCP and scripts report it.

Baked format: `block_depth` per group, `kTilesetFormatVersion` 3.

## 6. Sliced animations

A piece of a sliced animation can be empty in some frames. The atlas
toolchain dropped those frames, leaving pieces with fewer frames that ran out
of step, and the tileset toolchain laid the stamp out from the first frame
only, losing pieces that appear later.

Now a piece is kept if it is opaque in **any** frame of its animation, and then
in all of them, and the layout is the union over the animation's frames.
Stills are unaffected.

## 7. Importer output

```
textures/<name>/             sprite frames (+ _normal, _depth, <name>-shadow)
textures/<name>.meta/.info
prefabs/<name>.prefab/...    plays the first clip
textures/<name>-tiles/       stamp sheets, one image per clip and direction
textures/<name>-tiles.meta/.info   with "slices"
tilesets/<name>.meta/.info   one stamp per clip and direction
```

- Several `--view`s give each its own set, named `<name>-<view>`.
- Sprite animations are `<clip>-<direction>`. Every sprite frame has one canvas
  and pivot, the model's origin on the ground, so changing clip or
  direction never shifts it.
- A tileset plays one animation per image name, so each clip and direction is
  its own image and stamp, `<name>-<clip>-<direction>`.
- A clip whose last pose equals its first is a loop, and that pose is not
  rendered twice; other clips keep it.
- It keeps the other importers' rules: refuses to overwrite assets it did not
  make without `--force`, replaces its own, and keeps existing `.info` files.

The code separates rendering (needs `bpy`) from planning, reduction,
projection and file output (numpy and Pillow), which are tested without it.

## 8. Limits

- Isometric tiles are right only for the camera direction they were rendered
  for. Covering all four needs west and north faces and per-heading images.
- An object sorts as its whole box, so nothing walks under an overhang.
- Animated tiles share the map's clock. Characters that move should use the
  prefab.
- Glow (`emissive` materials) is only in `lit` images.
- Partial transparency becomes a hard edge.
