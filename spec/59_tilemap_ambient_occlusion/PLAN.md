# 59_tilemap_ambient_occlusion -- implementation plan

Implements [DESIGN.md](DESIGN.md). Section numbers below refer to it.

**Ordering.** Follow the steps in order. Each step keeps the native build and
the existing tests green. Update this plan before diverging from it and tag
each step's result when done.

## Step 1: fields, tile property and the rule

**Goal:** the grid answers which edges and corners of a face are occluded.

**Deliverables:**
- `TilemapComponent` fields `"ambient_occlusion"`, `"ao_strength"` and
  `"ao_radius"` with cached accessors that clamp (section 5).
- Built-in tile property `ambient_occluder` in `builtin_tile_properties()`,
  its parser and `tileset_asset::ambient_occluder(tile_id)` resolving `Auto`
  for floors and walls (3.2).
- `src/scene/tilemap_ao.hpp/.cpp`: `tile_ao_mask()` (3.1) and `ao_bands()`
  (3.4).

**Tests:** new `src/scene/tests/test_tilemap_ao.cpp`: the *Rule* and
*Continuity* groups of section 9; band geometry at radius 0.5 and with inner
corners. `test_tilemap_component.cpp`: defaults, clamping, save and load.

**Status: done.** `tileset_asset::ambient_raised()` answers whether a floor tile
stands up. The continuity test uses columns of blocks: a block in the air has
an underside no face can hold (3.1).

## Step 2: drawing

**Goal:** an enabled map darkens its creases.

**Deliverables:**
- `append_tile_quads()` and `append_wall_quads()` append the bands after each
  quad (3.5) through one shared helper that interpolates the base quad's
  corners before projection. It covers the plain, turned, perspective and wall
  paths, and passes nothing to the shadow records.
- Oversized and undersized images, ramp frames and isometric cells handled as
  in 3.4 and 3.5.
- Config `render.ambient_occlusion`; counter `ao_quads` in `src/perf` and the
  performance window.
- Masks are computed uncached in this step.

**Tests:** the *Rendering* and *Pixels* groups of section 9. The "off is
identical" test compares runs and vertices with the feature absent.

**Status: done**, with the cache of step 3 from the start. The pixel test is
`src/imgui/tests/test_tilemap_ao_gl.cpp`.

## Step 3: cache

**Goal:** an unchanged scene does no mask work.

**Deliverables:**
- The per-component cache with map and chunk stamps (section 4), allocated on
  first use and released when the feature is off. `memory_collector` reports
  its bytes with the tilemap's.
- Measurements in this step's result: frame time and `ao_quads` of the demo
  scene with the feature off, on, and while painting.

**Tests:** the *Cache* group of section 9.

**Status: done.** Measured in a container without a GPU (4 cores):

- CPU time to record a 1600x960 view with a stub renderer (renderer and rule at
  `-O3`), 100 x 60 floor cells of which every fifth is a block, a worst case:
  2.0 ms off (7,200 quads), 5.6 ms on (15,266 bands more), 5.4 ms while
  painting a tile per frame. A band costs about as much as a tile, 0.2 us; the
  rebuild of the masks does not show. The cache takes 15 KB.
- Demo scene, 1280x720 on Mesa's software rasterizer: 30-35 ms a frame off,
  35-36 ms on, within the runs' noise. Not measured on a GPU.

## Step 4: editor, demo and documentation

**Goal:** the feature can be found, authored and seen.

**Deliverables:**
- Tileset Editor: value list and overlay for `ambient_occluder`, as for
  `occluder`.
- Demo scene `projects/demo/assets/scenes/tilemap_ambient_occlusion.scene`
  with its `.meta`, authored in the editor or through MCP
  (`docs/demo_content.md`): one map holding a floor, a room, a pillar, a
  raised floor and a ramp, from one tileset with floor and wall tiles; a key toggles the effect.
- `docs/tilemaps.md`: an "Ambient occlusion" section with the need
  to keep floor and walls in one map, the tile property, the settings and the limits.
  `docs/occlusion.md`: one line telling the two features apart. `README.md`:
  a mention under "Tilemaps".
- `spec/07_rendering/DESIGN.md` (geometry pass), `spec/30_tilemaps/DESIGN.md`
  (built-in properties) and the `spec/INDEX.md` status updated.

**Tests:** `test_tileset_editor.cpp` paints the property;
`tests/test_demo_lighting.cpp` renders the scene on both backends and checks
that floor beside the wall is darker than open floor.

**Status: done.** The scene uses a new `tilesets/dungeon.tileset`, since no demo
tileset had both floor and wall tiles; T toggles the effect. The face behind a
ramp's high end is left unpainted there: ramps of level 0 are drawn as ground,
under every wall.

## Completion criteria

- The invariants of DESIGN section 7 hold and are covered by tests.
- The demo scene looks the same on `sdl3_gl` and `sdl3_gpu`, facing all four
  directions and with ground perspective on.
- Existing demo screenshots do not change.
- Linux, MSVC, MSYS2 and `wasm` builds are green, or the unverified ones are
  named in the index.
