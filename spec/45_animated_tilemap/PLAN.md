# 45_animated_tilemap -- implementation plan

Implements [DESIGN.md](DESIGN.md). Follow the steps in order, and update this
plan before diverging from it. Each step leaves the build working and records
its result as a status tag.

Build with `-DBUILD_TESTING=ON` and `--parallel 2`, and run the named test
executables, or `ctest -E "genie_app_|[Dd]emo"`; app tests start `genie`.

## Step 1 -- Pages in `TilemapComponent`

Status: [done] `page_names` returns an indexed list; revisions are unique across pages.

**Goal.** A tilemap holds named pages and shows one.

**Deliverables** (`src/scene/tilemap_component.{hpp,cpp}`):
- Fields `"pages"` and `"page"`; `"chunks"` stays the default page `""`.
- `chunks_array()` returns the active page's chunks, and none for an unknown
  name (one warning).
- `get_tile`, `set_tiles`, `for_each_chunk`, `chunk_coords` and `bounds` take
  an optional page. Writing to an inactive page does not dirty the owner.
- `add_page`, `duplicate_page`, `rename_page`, `remove_page`, `page_names`,
  `set_page` (the `"page"` field's `ScriptSetter`), as bison methods; `page`
  parameters on `get_tile` and `set_tiles`.
- A page switch gives every chunk a new revision. `rebuild_index()` keeps the
  revisions of same-named chunk keys today, which would leave physics showing
  the old page.

**Tests** (`test_tilemap_component.cpp`): each page operation; empty, duplicate
and unknown names; reading and writing an inactive page; save/load and clone
with several pages; a map saved without pages; revisions change on a switch;
a raw write to `"page"`.

## Step 2 -- A page switch reaches every consumer

Status: [done, partly tested] Physics needs no page in `config_stamp` (unique revisions).
No dedicated tests for the navigation bake, a prefab override of `"page"` or a
property animation keying it.

**Goal.** Drawing, picking, collision, navigation and shadows follow the active
page, however it was changed.

**Deliverables:**
- `sync_tilemap_geometry()` mixes the page into its stamp, so raw writes (RMI,
  undo, property animation) rebuild the quad-tree entries.
- `physics_manager` mixes the page into `config_stamp`.
- `"page"` is `Replicated` and `Animatable`; check the network default fields,
  prefab overrides and persistence.

**Tests:** `test_tilemap_draw.cpp` (tiles of the new page after a raw write),
physics (bodies replaced on a switch), navigation bake, prefab override of
`"page"`, a property animation keying it.

## Step 3 -- Editing pages

Status: [done, partly tested] No `test_tile_tool.cpp` case for a stroke across a page
switch.

**Goal.** Pages are managed and painted in the Tiles panel.

**Deliverables:**
- `tile_palette_window`: page dropdown with add, duplicate, rename, delete.
  Each is one undo step; deleting restores the page's tiles on undo.
- Tile tool stroke commands and the MCP `paint_tiles` tool record the page in
  both redo and undo parameters; `paint_tiles` takes an optional `page`.
- Inspector: `"page"` as a dropdown; `"pages"` hidden.

**Tests:** `test_tile_palette_window.cpp`, `test_tile_tool.cpp` (undo after
switching page changes the painted page only), `test_inspector_window.cpp`,
`test_mcp.cpp`.

## Step 4 -- Mirroring geometry

Status: [done, partly tested] No winding reorder or culling change was needed. No tests
on isometric or hex grids, of picking a mirrored tile or of the sort point under
`flip_y`.

**Goal.** `flip_x` and `flip_y` mirror everything but lighting.

**Deliverables:**
- Fields `"flip_x"`, `"flip_y"`, `"flip_pivot"`; `center_flip_pivot()` over
  all pages, with an Inspector button.
- `tilemap_component::world_transform()` includes the mirror. Audit every user
  of a tilemap's transform, including the collision overlay, which uses the
  object's transform directly.
- `tile_sort_point()` and the upright shadow base in `append_tile_quads()`
  take the bottom edge in the world, which `flip_y` puts at the local top.
- Collision polygons reordered when the mirror reverses their winding; check
  culling on both renderer backends.
- `sync_tilemap_geometry()` mixes in the flips and pivot.

**Tests:** cell/world round trip for every flip on the three grid types;
`RampRight` collides as a left ramp under `flip_x`; picking a mirrored tile;
sort point under `flip_y`; painting at the edge of a flipped map moves nothing;
mirrored quad positions and UVs in `test_tilemap_render.cpp`.

## Step 5 -- Lighting mirrored tiles

Status: [done] Checked by reading the normal target back in
`test_geometry_normal_gl.cpp` instead of a lit screenshot; `sdl3_gpu` is
compiled but not checked by pixels.

**Goal.** A mirrored tile is lit from the correct side.

**Deliverables:**
- `geometry_vertex` gains a normal sign, appended so existing custom sprite
  shaders keep their attribute locations.
- `src/imgui/shaders/geometry.{vert,frag}.glsl` and
  `src/render/gl_gbuffer_shaders.hpp` apply it; every other user of the vertex
  layout (shadow and aux passes, particles, text) passes `+1`.

**Tests:** `test_gl_gbuffer_shaders.cpp`; a screenshot with a normal-mapped tile
and one side light, mirrored and not, on `sdl3_gl` and `sdl3_gpu`.

## Step 6 -- Play once and pause

Status: [done]

**Goal.** A death or attack page plays from its first frame, once.

**Deliverables:**
- Fields `"loop"` and `"playing"`, `restart()`.
- A runtime-only playback time on the component, set by `animation_manager`
  (never serialized or cloned); `visible_tiles()`, `tile_at()` and
  `tile_frame_image()` use it and hold the last frame when not looping.
- `on_animation_end` and `"animation_end"` once, when the page's longest tile
  animation finishes.

**Tests** (`test_animation_manager.cpp`, `test_tilemap_draw.cpp`): looping maps
unchanged; restart on a page switch and on `restart()`; hold on the last frame;
one end event; pause and resume.

## Step 7 -- Sorting as one unit

Status: [done] Tested in `test_tilemap_draw.cpp`; `sort_cells()` needed no change.

**Goal.** A character tilemap sorts like a sprite.

**Deliverables:**
- Field `"sort_per_tile"` (default `true`).
- `expand_tilemap_cells()` emits one `kTilemapCell` entry when it is `false`,
  also on `YSort` and `Axis` layers; `sort_cells()` sorts it at the object's
  sort point.

**Tests** (`test_sort_order.cpp`): a two-row character against an object
standing between its rows, with the setting on and off; picking follows.

## Step 8 -- Documentation and end-to-end check

Status: [partly done] Documentation and specs are updated. The demo scene and its
screenshots are not done: screenshots need `WISH_ENABLE_AUTOMATION`, and the
character art tried so far (CraftPix) may not be redistributable.

**Goal.** The feature is documented and verified in the running engine.

**Deliverables:**
- `docs/tilemaps.md`: pages, building a character from an imported sheet,
  mirroring, play once, sorting.
- Updates to specs 27 and 30, and the status in `spec/INDEX.md`.
- A demo scene with one character: import a sheet the project may ship, add
  pages, switch and mirror them from a script.

**Tests:** screenshots of the demo scene on both backends.

## Completion criteria

- From an imported character sheet, the Tiles panel builds a character with
  several pages, without editing any file.
- A script switches and mirrors it, plays an attack once and receives the end
  event.
- Mirrored characters are lit and collide correctly on both backends.
- Existing scenes and prefabs load and look as before.
- The unit tests pass.
