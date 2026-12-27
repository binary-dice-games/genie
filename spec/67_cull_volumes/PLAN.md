# 67_cull_volumes -- implementation plan

Design: [DESIGN.md](DESIGN.md); "section N" below refers to it. Follow the
steps in order and keep the existing tests green after each. Update this plan
before diverging from it, and record each step's result as a **Status** line.
Rendering steps land on `sdl3_gpu` and `sdl3_gl` together. No bison or wish
change is expected; if one turns out to be needed, propose it first.

Steps 1-2 are logic with no visible effect, 3-5 make it visible, 6 is the
editor and 7 the demo and documents.

## Step 1: components and the volume set

**Goal:** the volumes of a scene can be authored, saved and evaluated at any
point, with no rendering (sections 3.1-3.5).

**Deliverables:**

- `src/scene/cull_volume_component.hpp/.cpp`: `cull_volume_component` and
  `cull_target_component` with their fields, cached accessors, `clone_ptr()`
  and `ScriptAlias`; methods `set_enabled`, `weight`, `contains`. The weight,
  "seen before" flag and one-off fade time are plain members that a clone does
  not copy. Registered in `genie_registry.cpp`, listed in `src/CMakeLists.txt`.
- `src/scene/cull_volumes.hpp/.cpp`: `cull_volume_set` with
  `gather_cull_volumes()`, `for_layer()`, `alpha_at()`, `for_map()` and
  `alpha_over()`.
- The centre rule in one place: `cull_point(object)`, which also resolves
  `CullTargetComponent` up the tree, and the floor and wall heights used by
  `for_map()`.

**Tests** (`src/scene/tests/test_cull_volumes.cpp`):

- Fields and methods through bison, unknown keys and negative values, save and
  load, clone, a hidden owner.
- Each mode, union of includes, excludes over includes, scope, screen-space
  layers, bounds and slack, zero size, rotation and scale ignored.
- The hand-over sums for a point in both, neither and each volume.
- Every row of the z table in section 3.2; a wall without its cell's floor;
  the four walls of a room alike; upright and `Flat` sprites; ramps.
- `Together` and `Ignore`, nearest one up the tree wins.
- `for_map()` and `alpha_over()` agree with `alpha_at()` for every face over
  seeded random boxes, on plain, offset and subdivided maps and with levels
  below 0.

**Status: done.** `cull_volume_component` answers `cull_volume_set::alpha_at()`
through the set; `map_cull::alpha_over()` takes a chunk and a face, since the
faces of one chunk have different heights.

## Step 2: fades

**Goal:** weights follow `"enabled"` over time (section 4, item 2).

**Deliverables:** `src/server/cull_volume_fader.hpp/.cpp`, held by
`genie::context` and given the game time; its call in `update_session()` after
the script late phase; its clock in `reset_clocks()`; a reset when the
simulation is stopped. The frame's `dt` is clamped as in `vision_manager`.

**Tests** (`src/server/tests/test_cull_volume_fader.cpp`, stepping with an
explicit `dt`): linear fade in and out; 0 is instant; first sight is settled;
a volume enabled one tick after it spawned disabled fades; reversing halfway;
the `set_enabled()` override applies to one change; time scale 0 holds; Stop
resets. One test through `update_session()`: a script that writes `"enabled"`
in `on_late_tick` moves the weight in the same frame.

**Status: done**, as planned.

## Step 3: objects

**Goal:** sprites, text, video, particles and tile sprites are hidden and
faded in game views (section 4, items 3-5).

**Deliverables:** in `render_viewport_deferred()`, gather the set once per
Viewport (game views only, never offscreen) and skip everything below when it
is empty; drop object cells with alpha 0 before `sort_cells()`, after emitter
and text cells were added; multiply the alpha into `set_fade()`. Tilemap
entries pass through untouched until step 4.

**Tests** (`src/imgui/tests/test_cull_volumes_render.cpp`, mock renderer):
an unaffected frame has the same draw list as one without volumes (vertices
and runs); each kind of object absent, present and at half alpha; alpha
multiplies with a sight fade; `Together` and `Ignore`; the remaining quads
keep their order; the Scene view is unaffected.

**Status: done**, as planned.

## Step 4: tilemaps

**Goal:** tiles and faces are hidden and faded, and a hidden building costs
less than a shown one.

**Deliverables:**

- `expand_tilemap_cells()` takes the map form of the set: hidden chunks are
  skipped, single-alpha chunks expanded without tests, mixed chunks tested by
  face. Both paths are covered: one entry per map (`kTilemapCell`, whose tiles
  come from `visible_tiles()`/`visible_walls()`) and one per tile or face.
- `tile_tint` multiplies the face's alpha and reports it hidden at 0, beside
  the slice cut.
- `CullTargetComponent` on a map's object or above it.

**Tests:** in `test_tilemap_draw.cpp`, the entries left for hidden, single and
mixed chunks. In `test_cull_volumes_render.cpp`, the three-level house of
section 3.2 on `Index` and `YSort` layers, looking in all four headings, from
the side and in the isometric view: roof hidden, rooms kept; the two-include
case that shows every wall and no ground outside; half alpha halfway; runs do
not split because of a fade. Existing tilemap tests unchanged.

**Measure:** cull/sort and draw time of a large map (at least 256 x 256 cells,
several levels) with no volume, with one that hides half of it and with ten
small ones, using `tests/bench`. Record the numbers here. No volume must be
within noise of the build before step 3, and hiding half must be faster than
hiding none.

**Status: done.** The face filter sits in `face_view::cull`, beside the view's
own cuts. In isometric views the order of faces apart on the screen may differ
once others are hidden (`lattice_draw_order()` leaves it free there); the test
checks that whatever overlaps keeps its order.

Measured with `genie_bench_cull_volumes` (256 x 256 cells, 5 tiles per cell, 4 cores,
no GPU, CPU time of `render_viewport()`; two runs each, "none" more):

| Volumes | Frame | Quads |
| --- | --- | --- |
| none, before this work | 504-527 ms | 327680 |
| none | 478-527 ms | 327680 |
| one hiding half the map | 115-117 ms | 81920 |
| the same, half faded | 525-538 ms | 327680 |
| ten small ones | 485-500 ms | 324080 |

## Step 5: shadows and picking

**Goal:** hidden things cast no shadow and take no pointer events (section 4,
items 6-7, and D6).

**Deliverables:**

- `alpha` on `shadow_caster` and `shadow_receiver`, scaling the stamp and the
  erase in `shadow_pass.cpp` through vertex colour where the shader already
  reads it. Casters and receivers get the alpha of volumes and of
  `sight_alpha()`; casters with alpha 0 are not recorded.
- The caster query applies the set itself, since it reaches beyond the view
  and runs before the draw list. The wall faces it hands to the draw step
  (`shadow_walls`) stay unfiltered.
- `find_object_at_point()` takes the set beside its slice cut and skips hidden
  objects, tiles, faces and text; `publish_pointer_events()` passes it.

**Tests:** caster and receiver records and stamp alpha in
`test_cull_volumes_render.cpp`; mask values at alpha 0, 0.5 and 1 in
`test_shadow_pass_gl.cpp`; an object under a hidden roof gets the pointer
event and under a shown one does not differ from before. Note in 52 section
3.4 that shadows now fade with sight.

**Status: done**, as planned, with the GL mask test beside the recorded one.

## Step 6: editor

**Goal:** volumes can be placed and checked without playing (section 5,
"Editor").

**Deliverables:** object template and Create menu entry, component and
viewport icons; the box gizmo with face handles, snapping (cells in x and y,
quarter cells in z) and one undo step per drag, its geometry in a file of pure
functions like `light_gizmo.hpp`; outlines of the tiles the selected volume
holds; View > Preview Cull Volumes, which gathers the set with `settled` for
Scene views, for drawing and click selection.

**Tests:** gizmo math in `src/imgui/tests/test_cull_volume_gizmo.cpp` (a face
drag keeps the opposite face, snapping, minimum size, top, side and isometric
views); template and menu entry in the editor tests; one drag is one undo
step; preview on and off changes the Scene view's draw list and picking.

**Status: done**, as planned. The outlined tiles are capped per selection.

## Step 7: demo, screenshots and documents

**Goal:** the feature is confirmed on real output and documented.

**Deliverables:**

- A demo scene with a house of at least two rooms: a trigger and script hide
  its roof on entering, and an include volume pair as in section 3.2 can be
  switched on. Baked content goes through the usual demo pipeline.
- `docs/cull_volumes.md`: the roof example, the z table, room-to-room
  hand-over (one script, same tick, equal fade times), what hiding does not
  affect (physics, lights). A row in `README.md`'s table and a mention under
  "Scene and rendering"; the components in `docs/scripting.md` where it lists
  aliases.
- `spec/07_rendering/DESIGN.md`: the set in the pipeline description.
  `spec/54_tilemap_levels/DESIGN.md` section 3.3: a floor whose alpha is below
  1 does not cover what is under it. `spec/INDEX.md` and this design: status.

**Tests** (`tests/test_demo_cull_volumes.cpp`, both backends, after
`test_demo_lighting.cpp`): screenshots with the roof shown, half faded and
hidden, in top, isometric and perspective views; pixels where the roof was
show the room. Look at the PNGs (`GENIE_DEMO_SCREENSHOT_DIR`), not only at the
assertions.

**Status: done.** The roof's trigger and volume share one object, which stands on
the floor (a trigger only sees its own level) with the box raised by `"offset"`.
Demo scenes without volumes look the same as before on both backends. Only the
Linux build was verified; `wasm`, MSYS2 and MSVC were not.

## Completion Criteria

- Walking into the demo house fades its roof out and walking out fades it
  back, driven only by a script writing `"enabled"`.
- A box can take a building's walls without the ground in their cells.
- Switching between two rooms in one tick never shows what lies outside both.
- A scene without volumes draws exactly what it drew before, at the same cost;
  hiding part of a large map makes the frame cheaper.
- Physics, navigation, lighting and sight give the same results with volumes
  on and off.
- Both backends agree; Linux tests pass. Record any of the `wasm`, MSYS2 and
  MSVC builds that were not verified.
