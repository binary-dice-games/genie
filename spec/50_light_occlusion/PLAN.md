# 50_light_occlusion — implementation plan

Implements [DESIGN.md](DESIGN.md): occluders (sprites, tiles, polygons) that
block light from reaching ground points, via a per-light CPU-built visibility
map sampled by the lighting pass. Section references ("DESIGN 3.3") point into
that document.

**Ordering.** Follow the steps in order. Steps 1-3 touch no rendering. Until
step 5 nothing is drawn differently; a scene with no `"occlusion"` light
renders exactly as before throughout (DESIGN 7). Every step keeps the native
build, the `wasm` preset and existing tests green, and rendering steps land on
both `sdl3_gpu` and `sdl3_gl`. Update this plan before diverging and tag each
step's result (`[done]`, `[done, deviated: ...]`). Do not run the full ctest
(it opens GUI abort dialogs) and keep build parallelism low.

## Step 1: pure occlusion map

**Status: [done, deviated: sorted-hit depth sweep instead of two passes so
shapes union; `cull_mode` applies to open outlines only; `quad_tree` check
moves to step 2]**

**Goal:** the visibility rows exist as a tested pure function (DESIGN 3.1, 3.3).

**Deliverables:**
- `src/render/occlusion_map.hpp`: the edge type (segment, polygon id,
  closed/open, winding, mask), `build_point_row()`, `build_directional_row()`,
  16-bit `encode()`/`decode()`, `cull_mode` and "light inside polygon" handling,
  edge cap.
- Confirm the `quad_tree` of segments approach against `layer`'s existing
  `quad_tree<mesh_cell_ref>`; record the finding here.

**Tests:** `src/render/tests/test_occlusion_map.cpp` as listed in DESIGN 8
(analytic distances, closed vs open, cull, inside-light, touching shapes,
masks, encode round trip, wrap at +-pi, directional, cap).

## Step 2: occluder component and index

**Status: [done, deviated: no persistent per-layer index; `gather_occluder_edges()` gathers per frame and `hash_edges()` is the row-cache key]**

**Goal:** objects and layers know their occluder edges (DESIGN 3.2, 3.6, 5.1).

**Deliverables:**
- `src/scene/occluder_component.{hpp,cpp}`: fields of 3.2, registered (category
  "Occlusion", `DisplayName`/`Description` attributes), cached accessors,
  `world_edges()`; `Footprint` and `Image` sources (no free-form polygon source); `Auto` resolution against
  the sibling sprite.
- `src/scene/occluder_index.{hpp,cpp}`: per-layer edge store (quad tree), change
  tracking on transform/field/image changes, revision counter, range query with
  mask filter.
- Confirm whether an object can hold two components of a type; if so, allow
  several polygons per object and update DESIGN 3.2.

**Tests:** component defaults/round trip/clone/accessors, source resolution,
footprint geometry, rotation and scale, index revisions and queries.

## Step 3: tile occluders

**Status: [done, deviated: each chunk outline is closed on its own; the row sweep merges touching chunks]**

**Goal:** tilemaps produce merged outlines (DESIGN 3.2 "Tilemaps").

**Deliverables:**
- Tile property `occluder` (`None`/`Full`/`Collision`) in `tileset_asset` and
  the `.tileset` source/baked form. Confirm whether tile properties are a
  generic key map; if not, extend `src/baked/tileset_definition.*` and bump the
  baked version per spec 40.
- `tilemap_occluder_edges()` next to `tilemap_chunk_collision()`: merge,
  shared-edge cancellation across chunk borders, collinear merge; isometric and
  hex cells; `Collision` reuse.
- `TilemapComponent` fields `"occlusion"`, `"light_mask"`; chunk cache and dirty
  tracking shared with collision; chunks registered in the occluder index.
- Tileset editor dropdown; `docs/tilemaps.md` property row.

**Tests:** geometry cases of DESIGN 8 (wall, L, ring, seams, iso, hex, ramps,
toggle, dirty on edit/page/mirror).

## Step 4: light fields and atlas image occluders

**Status: [done, deviated: the image occluder is a box or circle like the collider (no polygons or open lines: nobody types coordinates), drawn and dragged in the sprite preview, with a "Fit Occluder To Opaque Pixels" button instead of a polygon trace]**

**Goal:** the remaining data model (DESIGN 3.2.1, 3.7).

**Deliverables:**
- `light_component` fields of 3.7 and accessors; `docs/lights.md` row.
- Atlas `.meta` `"occluders"`: parse, validate, bake as binary
  `atlas_image_entry::occluder`; `Image` source in `occluder_component`.
- Editor: sprite editor occluder box/circle with handles in the preview, like
  the collider, and **Fit Occluder To Opaque Pixels** (alpha bounds); undoable via
  the existing sprite-meta commands.

**Tests:** light defaults/round trip; toolchain bake/readback and bad entries;
trace output on a fixture image; `Image` source follows animation frames.

## Step 5: lighting pass on both backends

**Status: [done, deviated: the struct grew to 112 bytes (frame data for directional lights); the debug view is "Occlusion" (white = every light reaches, black = blocked) instead of a map image; the shader parts shared by both backends are one block of GLSL kept in step by hand; the screenshot end-to-end test is the demo test of step 8 and could not run in the Windows development container (no offscreen GL), so it runs on the Linux CI container]**

**Goal:** light is blocked in the rendered image (DESIGN 3.3-3.5, 5.2).

**Deliverables:**
- Row building in the light collection of `render_viewport_deferred()` with the
  cache key of 3.3; one `update_dynamic_texture()` per frame when a row changed;
  1x1 "none" texture otherwise.
- `gpu_light_uniform` (+16 bytes, update the `static_assert`), lighting shader
  with the map sampler, hard and PCF taps, contact-hardening width; GLSL for
  `sdl3_gpu` (SPIR-V) and the hand-ported `sdl3_gl` copy; directional lookup.
- Config keys `render.occlusion_quality`, `_resolution`, `_bias`, `_max_edges`
  in `genie::config`.
- Debug view `occlusion_map`.

**Tests:** recording-renderer tests of DESIGN 8 (no light -> no upload and 1x1
binding; static -> one upload; uniform contents); a GL screenshot test (wall
tile, torch) as the first end-to-end check.

## Step 6: perspective, layers and edge cases

**Status: [done, deviated: covered by shader-level GL tests (upright pixel looks up its base, directional frame), pass-level tests (16 rows, caching, moving walls, directional reach), tile tests (isometric, hex, moving maps) and the perspective demo scene instead of separate screenshot fixtures]**

**Goal:** the ground-position lookup holds in every setup (DESIGN 3.4, 3.1).

**Deliverables:** verify and fix under `perspective > 0`, isometric and hex
maps, parallax layers (light and occluder in one layer; none across layers),
upright sprites behind walls, light inside occluders, lights on wall edges
(bias), a tilemap that moves, cone lights, many lights (16 rows).

**Tests:** screenshot tests at `perspective = 0.3`, isometric and hex fixtures,
`tests/test_demo_occlusion.cpp` complete on both backends.

## Step 7: editor tooling

**Status: [done, deviated: the outline overlay shares the Collision toggle ("Collision & Occluders"); a red cross marks every occluding light inside an occluder instead of only the selected one; there is no polygon tool (shapes are boxes/circles drawn in the sprite preview, tiles, or footprints); Inspector hints were not added]**

**Goal:** occluders can be authored and checked in the editor (DESIGN 5.3).

**Deliverables:** Scene view overlay (gizmo category "Occluders"), Create menu
entry, sprite context menu "Add Occluder",
selected-light ray marker, Inspector hints (no footprint, both spec 33 and
occlusion on a map), MCP needs nothing beyond reflection (check `docs/mcp.md`).

**Tests:** gizmo hit-testing and edit commands with the existing editor test
patterns.

## Step 8: demo, docs, measurements

**Status: [done]** Demo scene `occlusion` (walled courtyard of the shadows demo, a circling soft torch, tree footprints, crate and barrel image occluders, a door that opens and closes, perspective 0.3), `walls` tiles have `occluder: Full`. Measured (this machine, one core): a point row with 256 edges and 1024 samples builds in 0.11 ms in an optimised build (0.8 ms in Debug), 16 rows in 1.8 ms; the upload is 1024 x 16 x 4 = 64 KB, only when a row changed; rows are cached, so a static scene costs one hash per light. Below the 0.3 ms threshold: GPU rows are not needed. The GPU lighting cost was not measured (no GPU in the development container).

**Goal:** shipped, documented and measured.

**Deliverables:**
- Demo scene `occlusion` in `projects/demo` (rooms with doors toggled by a
  script, a torch, a tree footprint, a crate `Image` occluder, a moving
  light, a perspective camera); demo tileset walls get `occluder: Full`.
- `docs/occlusion.md` (author guide), rows in `README.md` ("Further
  Documentation" and the lights/shadows blurb), `docs/lights.md`,
  `docs/shadows.md` (relation, DESIGN 3.8), `docs/tilemaps.md`.
- Update `spec/INDEX.md` status, `spec/07_rendering/DESIGN.md` note,
  `spec/33_2d_shadows/DESIGN.md` section 9 ("Polygon occluders" now exists).
- Measure row build time (256 edges, 16 lights, 1024 samples), per-frame upload
  and lighting-pass cost on `sdl3_gl` and `wasm`; decide on GPU rows if a row
  build exceeds ~0.3 ms.

**Tests:** demo scene loads and renders on both backends in the screenshot test.

## Completion Criteria

- A wall tile and a sprite footprint stop a Point and a Directional light; the
  pixel behind is dark and the same pixel without `"occlusion"` is lit, on both
  backends, orthographic and tilted.
- Existing scenes, tilesets and baked files behave exactly as before.
- All tests of DESIGN 8 pass; the existing lighting and shadow tests are
  unchanged.
- Docs, README and spec index are up to date; measurements recorded here.
