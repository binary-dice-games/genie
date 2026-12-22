# 59_tilemap_ambient_occlusion -- contact darkening from the tile grid

Status: proposed, not started. Steps: [PLAN.md](PLAN.md).

Builds on [../57_one_tilemap_model/DESIGN.md](../57_one_tilemap_model/DESIGN.md)
(faces, levels), [../56_scene_grid/DESIGN.md](../56_scene_grid/DESIGN.md)
(one lattice for every map),
[../53_view_directions/DESIGN.md](../53_view_directions/DESIGN.md) (wall
drawing), [../28_unified_deferred_rendering/DESIGN.md](../28_unified_deferred_rendering/DESIGN.md)
(blended G-buffer, painter's order) and
[../07_rendering/DESIGN.md](../07_rendering/DESIGN.md) (runs, batching).
Project-wide decisions:
[../01_core_architecture/DESIGN.md](../01_core_architecture/DESIGN.md).

## 1. Purpose and scope

Screen space ambient occlusion (SSAO) darkens creases: where a floor meets a
wall, and in corners. It finds them by sampling a depth buffer, which genie
does not have. For tilemaps the search is unnecessary: the grid already says
which cell borders are creases. This project draws the same look from that
information.

In scope: floors, raised floors, ramps and wall faces of tilemaps darkened
along the edges and corners where they meet another face; occlusion between
maps of one scene (floor and walls are usually separate maps); every view
direction, pitch and ground perspective; both backends and the GLES profile.

Not in scope: sprites, particles and text as receivers or occluders; hexagonal
maps; occlusion between maps whose cells differ in size (section 10).

It is unrelated to spec 50's *light occlusion*, which blocks a light's rays.
Ambient occlusion has no light, direction or range.

## 2. Design goals

1. **Free when off.** No render target, texture, pipeline, cache, vertex or
   per-tile work unless a map enables it.
2. **Cheap when on.** Only tiles touching a crease cost anything. No new
   render pass, and no new batch breaks.
3. **No shader changes.** The GLSL exists twice and is kept in step by hand
   (spec 07, "Shaders").
4. **Continuous.** No seams between neighbouring tiles, chunks or maps, for
   walls painted on every side that can be seen.

## 3. Key abstractions

### 3.1 The rule: what bounds a cell

Every face looks into the open cell in front of it, its **front cell**: a
floor of level `L` at cell `c` looks into `(c, L)`; a side face of block `b`
looks into the cell next to `b` on that side, at the same level. A face is
darkened where its front cell is closed off.

`bounded(cell, level, direction)` answers that for six directions:

| Direction | Bounded when |
|---|---|
| North, east, south, west | The neighbour on that side has a side face at `level` turned toward this cell, or its level-`level` floor tile is a *raised* tile (3.2). |
| Down | The cell holds a `floor` face at `level`. |
| Up | The cell holds a `floor` face at `level + 1`. |

For a face with front cell `f`, and `u`, `v` two perpendicular directions in
the face's plane:

- **Edge** `u` is occluded when `bounded(f, u)`.
- **Corner** `(u, v)` with both edges occluded is an **inner** corner.
- **Corner** `(u, v)` with neither edge occluded is an **outer** corner when
  `bounded(f + u, v)` or `bounded(f + v, u)`: a neighbour's edge ends there.

The outer rule is stated in terms of the neighbours' edges so that a band
always continues into the next cell instead of stopping at the tile border
(goal 4). The result per face is 8 bits, `ao_mask`: four edges, four outer
corners. Inner corners follow from the edges.

```
 floor cells around a block #, seen from above

   o  e  o        e  edge along the block
   e  #  e        o  outer corner touching it
   o  e  o        .  untouched floor: nothing is drawn
```

Special cases:

- **Ramps** use only the two edges along their slope, and no corners. Their
  ends meet floors, and their surface leaves the level's plane. A ramp does
  not occlude other faces, since its contact line is slanted.
- A **raised** tile receives nothing: it is the top of a block, or wall art.
- A wall painted on one side only occludes only the side it is seen from,
  as it is drawn. Block walls painted with *Sides* work all round. Where a
  one-sided wall ends, the outer corner may stop at the tile border on the
  unpainted side; painting both sides (as for a wall seen from both) fixes it.

### 3.2 Which tiles occlude

A new built-in tile property, `ambient_occluder` (`Key`):

| Value | Floor tile | Wall face |
|---|---|---|
| `Auto` (default) | raised if its `occluder` is `Full` | occludes |
| `Full` | raised | occludes |
| `None` | flat, and does not bound the cell above or below it | does not occlude (a fence, a window) |

`Auto` follows `occluder` rather than `collision`: water and pits collide but
do not stand up. Tilesets that already block light work unchanged.

### 3.3 Which maps occlude each other

`"ambient_occlusion"` (section 5) means the map **takes part**. A
`TilemapComponent` that takes part receives and occludes. A
`TileSpriteComponent` that takes part only occludes, since its tiles are
upright cards with no contact edges of their own.

A receiving map always sees its own tiles. It also sees the other maps that
take part when all of these hold:

- same scene, both visible, in layers with the same `camera_distance` and
  neither of them `screen_space` (otherwise they slide over each other);
- both orthogonal, with the same cell size, unrotated and not mirrored;
- their lattices coincide. Maps on the scene grid always do (spec 56 3.4). A
  tile sprite moves freely, so it counts only while its cells lie on the
  lattice, within 1/16 of a cell. Enable it on sprites that rest, not on
  ones that move.

A source is then an integer cell offset (difference of `grid_origin()`) and a
level offset (difference of `grid_level()`), and `bounded()` is the OR over
the sources. An isometric map uses the same rule in its own lattice, with
itself as the only source.

### 3.4 Bands

The mask becomes at most 8 quads in the face's unit square. With radius `r`
(a fraction of a cell, at most 0.5, so opposite bands never overlap) and
strength `s`:

| Piece | Where | Occlusion at its vertices |
|---|---|---|
| Edge band | along the edge, `r` deep, shortened by inner corners at its ends | `s` on the edge, 0 inside |
| Inner corner | `r` x `r` | `1 - (1 - s)^2` at the corner, `s` at both edge ends, 0 inside |
| Outer corner | `r` x `r` | `s` at the corner, 0 at the other three |

Corner quads start at the corner vertex. `append_geometry_quad()` splits quads
along vertices 0-2, so the split runs from the corner inward: the shape is
symmetric, and its borders match the neighbouring bands exactly. An inner
corner may be darker than its bands because only one receiver touches it.

The falloff is linear. It is a pixel-art-scale effect, and a curve would need
either more quads or a shader.

### 3.5 Drawing a band

**A band redraws part of its own tile, darker, right after the tile.** It uses
the tile's pipeline, textures, projection and interpolated vertex data (uv,
`w`, height, upright flag, normal signs). Only the tint differs:
`rgb = 0`, `a = map alpha * occlusion * (1 - emissive)`. With the G-buffer's
"over" blend:

- **Albedo** becomes `albedo * (1 - occlusion)`.
- **Normal, emissive and facing** are blended with the same values they hold,
  so they do not change (beyond 8-bit rounding).
- **Holes** stay clear: the fragment's alpha is multiplied by the texel's, so
  transparent texels are discarded and nothing darkens what is behind.
- **Batching** is unaffected: the batch key equals the tile's, so tile and
  bands join one run. The only extra draw calls come from runs that exceed
  `kMaxQuadsPerBatch`.
- **Overlap** is right by painter's order: whatever covers the tile later
  covers its bands too.

The `(1 - emissive)` factor keeps glowing maps from being darkened. Partly
transparent texels darken what shows through them slightly; this is accepted.

A tile image may be larger than its cell (spec 30 6.5). The bands are placed on
the cell's part of the image, never on the overhang. An image smaller than its
cell gets no bands, since their uvs would leave its atlas rectangle.

Ramp images are turned so their top points uphill. The mask is expressed in
the face's own frame (up is the image's top), so the renderer needs no special
case.

## 4. Data flow

1. The renderer reaches a tilemap cell in the layer walk. If
   `render.ambient_occlusion` is off or the map does not take part, it draws
   as today.
2. On the first receiver of a frame, the maps taking part are gathered once
   for the scene. Each receiver filters them into its sources.
3. The receiver's cache is checked against a **map stamp**: every source's
   identity, `revision()`, tileset revision and offset. Equal is the normal
   case and ends the check.
4. If it differs, a chunk is rebuilt when next drawn, if its **chunk stamp**
   changed: the revisions of the source chunks touching it, grown by one
   cell. Painting a tile therefore rebuilds only the chunks around it, on the
   receiving map and on the others.
5. Each tile or wall quad is followed by the bands of its mask.

The cache holds 256 masks (256 bytes) per *drawn* chunk of each face and
level. It hangs off the component, allocated on first use and released when
the map is next drawn with the feature off. Masks depend on tile ids only, not
on animation frames or on the view.

## 5. Public API contract

`TilemapComponent`, category "Ambient Occlusion":

| Field | Type | Default | Meaning |
|---|---|---|---|
| `"ambient_occlusion"` | bool | false | The map takes part (3.3). |
| `"ao_strength"` | float 0-1 | 0.5 | How much of the surface colour an edge loses. |
| `"ao_radius"` | float 0.05-0.5 | 0.35 | Width of the darkening, in cells. |

Strength and radius belong to the receiving map; a `TileSpriteComponent`
ignores them. Out-of-range values are clamped. The fields are reflected, so the
Inspector, scripts, MCP, animation and prefabs reach them with no extra code.
Old scenes load with the feature off and look the same.

| Surface | Change |
|---|---|
| Tile property `ambient_occluder` | new built-in (3.2), paintable in the Tileset Editor |
| Config `render.ambient_occlusion` | bool, default true: turns it off everywhere, e.g. from a settings menu |
| Performance counter `ao_quads` | bands drawn this frame |

New internal header `src/scene/tilemap_ao.hpp`, with no renderer dependency:

```cpp
using ao_mask = uint8_t; // edges: up, right, down, left; then outer corners

struct ao_source {
  const tilemap_component* map;
  const tileset_asset* tileset;
  tile_coord offset;    // receiver cell + offset = source cell
  int32_t level_offset; // receiver level + level_offset = source level
};

/// The rule of section 3.1, uncached.
ao_mask tile_ao_mask(const std::vector<ao_source>&, tile_coord cell, face_ref at);

struct ao_band {
  std::array<vec2, 4> at;          // unit square of the face, (0, 0) top left
  std::array<float, 4> occlusion;
};
/// The bands of section 3.4; returns how many of @p out are used.
size_t ao_bands(ao_mask mask, float radius, float strength, std::array<ao_band, 8>& out);
```

Failure behaviour: a hexagonal map that takes part, or a tileset that is not
loaded, draws without occlusion. Hexagonal maps log one warning.

## 6. Design decisions

- **D1. The grid instead of a depth buffer.** Real SSAO needs a depth target
  (removed by spec 28), a sampling pass and a blur, at a cost for every pixel
  even where nothing is occluded. It would also see flat cards, not volumes.
- **D2. Redrawn bands instead of vertex colours.** Darkening the tile's own
  vertices looks cheaper, but the falloff would always span the whole cell.
  Limiting it means splitting the tile, and split tiles beside whole ones
  leave T-junction cracks under perspective. Bands leave the base quad whole,
  so a rounding gap in a band shows a slightly lighter pixel, not a hole.
- **D3. Not a shader variant.** Passing the mask to a fragment shader gives a
  smoother falloff, but adds vertex data to every quad or a second pipeline
  that breaks batches, in two hand-synchronized copies.
- **D4. It darkens the surface, not just ambient light.** Physically only
  ambient light is occluded. That needs a value per pixel in the lighting
  pass, and the G-buffer has no free channel: a fourth target would cost
  every scene, or need pipeline variants of every geometry shader. Darkening
  the albedo reads the same at these strengths. The consequence: a crease
  stays darker even in direct light, and the *Lighting* debug view (white
  albedo) does not show the effect; *Color Buffer* does.
- **D5. Not baked into tiles.** Edge and corner variants of every tile would
  multiply atlas size and painting work, and could not follow walls that
  belong to another map.
- **D6. Occlusion crosses maps.** A map has one tileset, so floors and walls
  drawn from different tilesets are separate maps; most demo scenes are built
  this way. Occlusion within one map only would miss the main case.
- **D7. Off by default, per map.** Existing scenes keep their look, and a
  scene pays only for the maps that opt in.

## 7. Constraints and invariants

- With every map off, or the config off, a frame's runs, vertices, passes and
  targets are identical to those before this project, and no cache exists.
- Bands never change coverage of opaque texels, normals, emissive or facing.
- A band is always drawn directly after its own tile, with the same batch key.
- Masks are the same in every view direction and pitch.
- Collision, navigation, light occlusion and shadows do not read any of this.

## 8. Integration boundaries

Reads tilemaps (30, 57), the scene grid (56) and layer visibility and parallax
(25). Draws inside `append_tile_quads()` and `append_wall_quads()` (07, 53).
Post-processing effects see the darkened albedo with no change (34); the aux
pass receives the bands as ordinary quads and writes the same values twice.
Sight fading (52) applies through `append_geometry_quad()`. No bison or wish
change.

## 9. Testing

- **Rule** (`test_tilemap_ao.cpp`): floor around one block (3.1's figure);
  room corners; wall ends; a one-sided wall; wall bottom, top and side edges;
  raised floors; ramps; `ambient_occluder` values; `Auto` against water.
- **Between maps**: a wall map beside a floor map with different origins and
  levels; each exclusion of 3.3; an aligned and a misaligned tile sprite.
- **Continuity**: for every pair of neighbouring floor cells in a random map
  of blocks, the bands' occlusion agrees along the shared border.
- **Cache**: an edit rebuilds only the touching chunks, across chunk borders
  and maps; masks equal the uncached rule after random edits; switching off
  releases it.
- **Rendering** (`test_tilemap_render.cpp`, mock renderer): off is identical to
  the baseline; on adds quads and no draw call; oversized and undersized
  images; turned views; perspective.
- **Pixels** (GL): the edge loses `strength` of its albedo, the tile centre
  and the normal target do not change, transparent texels stay transparent.
- **Demo**: a screenshot of the new scene on both backends.

## 10. Future work

- Sprites: a contact blob under objects standing on a tilemap.
- Occlusion between maps with different `"cell_divisions"` (a detail ground
  beside full-size walls).
- Hexagonal maps: six edges, bands on the hexagon.
- A tint colour, and stepped falloff to match low-resolution pixel art.
- Contact lines along ramps.
