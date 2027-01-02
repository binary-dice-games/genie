# 60_tilemap_ambient_occlusion -- contact darkening from the tile grid

Status: implemented. Steps: [PLAN.md](PLAN.md).

Builds on [../57_one_tilemap_model/DESIGN.md](../57_one_tilemap_model/DESIGN.md)
(faces, levels), [../53_view_directions/DESIGN.md](../53_view_directions/DESIGN.md) (wall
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
along the edges and corners where they meet another face of the same map;
every view direction, pitch and ground perspective; both backends and the GLES
profile.

Not in scope: occlusion between maps (3.3); tile sprites, sprites, particles
and text as receivers or occluders.

It is unrelated to spec 50's *light occlusion*, which blocks a light's rays.
Ambient occlusion has no light, direction or range.

## 2. Design goals

1. **Free when off.** No render target, texture, pipeline, cache, vertex or
   per-tile work unless a map enables it.
2. **Cheap when on.** Only tiles touching a crease cost anything. No new
   render pass, and no new batch breaks.
3. **No shader changes.** The GLSL exists twice and is kept in step by hand
   (spec 07, "Shaders").
4. **Continuous.** No seams between neighbouring tiles or chunks, for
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

**Blocks with a shape** (`spec/71_block_shapes/DESIGN.md`) fit this rule where
they fill their cell's sides. Elsewhere:

- A painted side, or a top, that the shape does not fill lies on the shape and
  not at the cell's border, so it bounds nothing.
- **On a floor**, only thin walls and blocks that fill all four sides use the
  rule. Every other shape standing there is followed along its outline by
  **rings** (3.4): a column darkens a circle, a slab a low square.
- Flat shapes, shapes upside down and shapes off the ground make no ring, and
  so does one that is not seen or whose tiles are all `None` (3.2).

Special cases:

- **Ramps** use only the two edges along their slope, and no corners. Their
  ends meet floors, and their surface leaves the level's plane. A ramp does
  not occlude other faces, since its contact line is slanted.
- A **raised** tile receives nothing: it is the top of a block, or wall art.
- A wall painted on one side only occludes only the side it is seen from,
  as it is drawn. Block walls painted with *Sides* work all round. Where a
  one-sided wall ends, the outer corner may stop at the tile border on the
  unpainted side; painting both sides (as for a wall seen from both) fixes it.
- A block in the air has an underside, which no face can hold: it darkens what
  is below it only where the floor of its level is painted.

### 3.2 Which tiles occlude

A new built-in tile property, `ambient_occluder` (`Key`):

| Value | Floor tile | Wall face |
|---|---|---|
| `Auto` (default) | raised if its `occluder` is `Full` | occludes |
| `Full` | raised | occludes |
| `None` | flat, and does not bound the cell above or below it | does not occlude (a fence, a window) |

`Auto` follows `occluder` rather than `collision`: water and pits collide but
do not stand up. Tilesets that already block light work unchanged.

### 3.3 One map at a time

`"ambient_occlusion"` (section 5) enables the effect on a `TilemapComponent`.
The map's faces are darkened by the faces of the **same map** only. A scene
that keeps its floor and its walls in separate maps gets no darkening where
the two meet; to use the effect there, build both in one map from one tileset.

The rule reads the grid, not the view, so turned, side and isometric views
(`spec/61_isometric_view/DESIGN.md`) darken the same edges. Mirrored and subdivided maps need nothing special: the rule
works on cells, before the map's transform. A `TileSpriteComponent` ignores
the field: its tiles are upright cards.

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
corner may be darker than its bands because no other open cell touches it.

**Rings.** For a shape that does not fill its cell, each edge of its outline
(`block_shape::foot`) becomes one band, from the outline outwards by `r`:

- At the outline it has occlusion `s * min(1, h / r)`, with `h` the shape's
  height just inside that point, and 0 at the outer end. A low slab darkens
  less than a wall, and the low end of a wedge hardly at all. An edge of
  varying height is cut in four.
- Neighbouring bands meet in a mitre, like the outer corner of a cube. Where
  the outline turns by more than a right angle, two triangles fill the turn.
- Where the next cell's block goes on with the outline, the ring ends along
  that border, an edge shared with it has no band, and the cube's outer corner
  there is dropped: a row of blocks darkens as one.
- The bands are cut at the cells they cross, and each floor tile draws its own
  part (3.5). A triangle is a band that doubles a corner.

The shape's **own upright sides** have a band at their foot, `r` high, where
they stand on a floor: one for each facet of a column, so it follows the
curve. Sloping sides have none.

Two small steps remain at cell borders: between neighbours of unequal height,
and in a corner where three such shapes meet, whose rings overlap.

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
   `render.ambient_occlusion` is off or the map has not enabled it, it draws
   as today.
2. The map's cache is checked against a **map stamp**: its `revision()` and
   its tileset's identity and revision, and the radius, which the rings depend
   on. Equal is the normal case and ends the check.
3. If it differs, a chunk is rebuilt when next drawn, if its **chunk stamp**
   changed: the revisions of the chunk and its eight neighbours, on every face
   and level that has them. Painting a tile therefore rebuilds only the chunks around it.
4. Each tile or wall quad is followed by the bands of its mask.

The cache holds 256 masks (256 bytes) per *drawn* chunk of each face and
level, and the rings of the floor cells that have any. It hangs off the component, allocated on first use and released when
the map is next drawn with the feature off. Masks depend on tile ids only, not
on animation frames or on the view.

## 5. Public API contract

`TilemapComponent`, category "Ambient Occlusion":

| Field | Type | Default | Meaning |
|---|---|---|---|
| `"ambient_occlusion"` | bool | false | Darken this map's creases. |
| `"ao_strength"` | float 0-1 | 0.5 | How much of the surface colour an edge loses. |
| `"ao_radius"` | float 0.05-0.5 | 0.35 | Width of the darkening, in cells. |

A `TileSpriteComponent` ignores all three. Out-of-range values are
clamped. The fields are reflected, so the Inspector, scripts, MCP, animation
and prefabs reach them with no extra code.
Old scenes load with the feature off and look the same.

| Surface | Change |
|---|---|
| Tile property `ambient_occluder` | new built-in (3.2), paintable in the Tileset Editor |
| Config `render.ambient_occlusion` | bool, default true: turns it off everywhere, e.g. from a settings menu |
| Performance counter `ao_quads` | bands drawn this frame |

New internal header `src/scene/tilemap_ao.hpp`, with no renderer dependency:

```cpp
using ao_mask = uint8_t; // edges: up, right, down, left; then outer corners

/// The rule of section 3.1, uncached.
ao_mask tile_ao_mask(const tilemap_component& map, const tileset_asset& tileset, tile_coord cell, face_ref at);

struct ao_band {
  std::array<vec2, 4> at;          // unit square of the face, (0, 0) top left
  std::array<float, 4> occlusion;
};
/// The bands of section 3.4; returns how many of @p out are used.
size_t ao_bands(ao_mask mask, float radius, float strength, std::array<ao_band, 8>& out);
/// Appends the rings of section 3.4 on the floor of one cell, for strength 1.
void tile_ao_rings(const tilemap_component& map, const tileset_asset* tileset, tile_coord cell, int32_t level,
    float radius, std::vector<ao_band>& out);
```

Failure behaviour: an enabled map whose tileset is not loaded draws without
occlusion.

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
  multiply atlas size and painting work.
- **D6. Within one map only.** Several demo scenes keep floor and walls in
  separate maps and gain nothing from this. Supporting them means matching
  maps by lattice, level, layer and visibility every frame, and caches that
  depend on other maps: most of the feature's complexity. Rejected as not
  worth it; one map can hold both.
- **D7. Off by default, per map.** Existing scenes keep their look, and a
  scene pays only for the maps that opt in.
- **D8. Shapes darken along their outline, not by cell.** Counting a painted
  side of a column as a wall drew a dark square around a round thing and left
  the floor it stands on bright. The outline is exact, already known to
  physics and light occlusion, and costs bands only around such shapes.

## 7. Constraints and invariants

- With every map off, or the config off, a frame's runs, vertices, passes and
  targets are identical to those before this project, and no cache exists.
- Bands never change coverage of opaque texels, normals, emissive or facing.
- A band is always drawn directly after its own tile, with the same batch key.
- Masks are the same in every view direction and pitch.
- Collision, navigation, light occlusion and shadows do not read any of this.

## 8. Integration boundaries

Reads tilemaps (30, 57). Draws inside `append_tile_quads()` and `append_wall_quads()` (07, 53).
Post-processing effects see the darkened albedo with no change (34); the aux
pass receives the bands as ordinary quads and writes the same values twice.
Sight fading (52) applies through `append_geometry_quad()`. No bison or wish
change.

## 9. Testing

- **Rule** (`test_tilemap_ao.cpp`): floor around one block (3.1's figure);
  room corners; wall ends; a one-sided wall; wall bottom, top and side edges;
  raised floors; ramps; `ambient_occluder` values; `Auto` against water.
- **Continuity**: for every pair of neighbouring floor cells in a random map
  of blocks, the bands' occlusion agrees along the shared border.
- **Shapes**: a column darkens a circle, painted or not; rows darken as one;
  low shapes less; flat and unseen ones nothing; shading agrees along borders
  in random maps of shapes.
- **Cache**: an edit rebuilds only the touching chunks, across chunk borders;
  masks equal the uncached rule after random edits; switching off
  releases it.
- **Rendering** (`test_tilemap_render.cpp`, mock renderer): off is identical to
  the baseline; on adds quads and no draw call; oversized and undersized
  images; turned views; perspective.
- **Pixels** (GL): the edge loses `strength` of its albedo, the tile centre
  and the normal target do not change, transparent texels stay transparent.
- **Demo**: a screenshot of the new scene on both backends.

## 10. Future work

- Sprites: a contact blob under objects standing on a tilemap.
- Occlusion between maps that share a lattice (D6).
- A tint colour, and stepped falloff to match low-resolution pixel art.
- Contact lines along ramps.
