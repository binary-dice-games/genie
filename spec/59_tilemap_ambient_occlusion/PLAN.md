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
- `src/scene/tilemap_ao.hpp/.cpp`: `ao_source`, `tile_ao_mask()` (3.1) with a
  map as its own only source, and `ao_bands()` (3.4).

**Tests:** new `src/scene/tests/test_tilemap_ao.cpp`: the *Rule* and
*Continuity* groups of section 9; band geometry at radius 0.5 and with inner
corners. `test_tilemap_component.cpp`: defaults, clamping, save and load.

## Step 2: drawing

**Goal:** a map that takes part darkens its own creases.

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

## Step 3: occlusion between maps

**Goal:** a wall map darkens the floor map under it, and the reverse.

**Deliverables:**
- `gather_ao_sources()`: participants gathered once per scene and frame, on
  the first receiver, then filtered per receiver by the rules of 3.3.
- Tile sprites as occluders while aligned to the lattice.

**Tests:** the *Between maps* group of section 9.

## Step 4: cache

**Goal:** an unchanged scene does no mask work.

**Deliverables:**
- The per-component cache with map and chunk stamps (section 4), allocated on
  first use and released when the feature is off. `memory_collector` reports
  its bytes with the tilemap's.
- Measurements in this step's result: frame time and `ao_quads` of the demo
  scene with the feature off, on, and while painting.

**Tests:** the *Cache* group of section 9.

## Step 5: editor, demo and documentation

**Goal:** the feature can be found, authored and seen.

**Deliverables:**
- Tileset Editor: value list and overlay for `ambient_occluder`, as for
  `occluder`.
- Demo scene `projects/demo/assets/scenes/tilemap_ambient_occlusion.scene`
  with its `.meta`, authored in the editor or through MCP
  (`docs/demo_content.md`): a floor map and a separate wall map with a room, a
  pillar, a raised floor and a ramp; a key toggles the effect.
- `docs/tilemaps.md`: an "Ambient occlusion" section with the setup of
  floor and wall maps, the tile property, the settings and the limits.
  `docs/occlusion.md`: one line telling the two features apart. `README.md`:
  a mention under "Tilemaps".
- `spec/07_rendering/DESIGN.md` (geometry pass), `spec/30_tilemaps/DESIGN.md`
  (built-in properties) and the `spec/INDEX.md` status updated.

**Tests:** `test_tileset_editor.cpp` paints the property;
`tests/test_demo_lighting.cpp` renders the scene on both backends and checks
that floor beside the wall is darker than open floor.

## Completion criteria

- The invariants of DESIGN section 7 hold and are covered by tests.
- The demo scene looks the same on `sdl3_gl` and `sdl3_gpu`, facing all four
  directions and with ground perspective on.
- Existing demo screenshots do not change.
- Linux, MSVC, MSYS2 and `wasm` builds are green, or the unverified ones are
  named in the index.
