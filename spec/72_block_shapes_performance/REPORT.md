# Block shapes performance report

How fast the render path of `spec/71_block_shapes/` is, where the time goes and
what to change. Written so that an agent can implement it finding by finding.

**Status: implemented, except what a game has not needed yet (section 8).**
Sections 1 to 7 are the analysis as it was written, before the change: "now" in
them means commit `9133b7b`, line numbers are from there, and the "after"
numbers come from the patches in `prototypes/`, which apply cleanly to that
commit. Each finding says what became of it.

Priorities: **P1** a normal scene misses 60 fps, **P2** worth doing, **P3** only
if a game needs it. Effort: **S** under a day, **M** a few days, for a person who
knows the code.

## 1. Summary

1. **Shadows on blocks are the problem.** Every block face that receives shadows
   is tested against every lit face in the layer, so the cost grows with the
   square of the block count. The demo scene `tilemap_blocks`, as shipped, spends
   39.5 of its 42 ms per frame there. A field of 600 cylinders under a sun takes
   5.7 **seconds** per frame. Three small changes in one file (SHD-1 to SHD-3)
   bring the demo to 2.9 ms and the cylinders to 40 ms.
2. **Without shadow lights the path is adequate, and can be 1.4 to 3.3
   times faster** (GEO-1 to GEO-4): 500 blocks take 1.6 to 8.1 ms, mostly in finding the
   same tiles again and in small allocations.
3. **The benchmark of spec 71 has no lights**, so it could not show the first
   point (BEN-1).

The app, through `get_performance_stats` (method in section 2):

| Scene | Now | With both prototypes | Of it shadows |
|---|---|---|---|
| `tilemap_blocks` (shipped demo) | 42.1 ms | 2.9 ms | 39.5 -> 1.8 |
| 600 mixed blocks, no light that casts | 2.6 ms | 1.8 ms | none |
| 600 mixed blocks, sun | 1,216 ms | 14 ms | 1,213 -> 12 |
| 600 mixed blocks, lamp | 1,127 ms | 42 ms | 1,123 -> 39 |
| 600 stairs, sun | 4,034 ms | 34 ms | 4,029 -> 32 |
| 600 cylinders, sun | 5,716 ms | 40 ms | 5,710 -> 36 |

Do SHD-1 to SHD-3 first. Dense fields with many facets still miss 60 fps after
that; section 6 says what would come next and that it should be measured again.

## 2. How this was measured

- 4-core container without a GPU, RelWithDebInfo, `sdl3_gl`.
- **App:** `spec/66_performance_and_cleanup_review/tools/measure.py` with
  `GALLIUM_NOOP=true` (the software driver skips drawing pixels), on a copy of
  `projects/demo` with the scenes of `tools/stress_blocks.py`: 30 x 20 blocks,
  Isometric. The original and the prototype ran at the same time, one process
  each; `tilemap_blocks` gave the same alone, and on `sdl3_gpu` (lavapipe) its
  shadows take 39.6 ms now and 2.0 after. The slowest scenes gave only 1 to 5 frames, so read them as orders of
  magnitude.
- **Per phase:** `tests/bench/bench_blocks.cpp`: 25 x 20 = 500 blocks with cells of
  16 units and painted tiles, in a renderer that only counts. Medians; repeated
  runs differ by about 10 to 25%.
- **Same picture:** section 7.

The benchmark is `tests/bench/bench_blocks.cpp` now:

```sh
cmake -S . -B build -DGENIE_BUILD_BENCHMARKS=ON && cmake --build build --target genie_bench_blocks
SDL_AUDIODRIVER=dummy build/tests/bench/genie_bench_blocks phases=1 shape=cylinder,mix light=sun frames=5
```

To time an older commit, copy that file into it and use `frames=2` and small
sizes: one frame can take 5 s. With patch 01,
the environment variable `BLOCK_PROTO` turns its parts on (bits: 1 = SHD-1,
8 = SHD-2, 4 = SHD-3; all by default; 0 = the original behavior).

**Not measured:** a real GPU, the stress scenes on `sdl3_gpu`, Windows, the cost of drawing the
stamps' pixels, and the code before spec 71. The CPU causes do not depend on the
backend.

## 3. Where the time goes

### 3.1 Without shadow lights

500 blocks, Isometric, YSort, ms:

| Shape | Quads | Now: sort + build | Now | Prototype 02 | Allocations now / after |
|---|---|---|---|---|---|
| Tiles alone | 1,500 | 1.7 + 0.5 | 2.3 | 1.6 | 6,940 / 6,940 |
| Cube | 545 | 1.6 + 0.5 | 2.2 | 0.7 | 9,330 / 4,141 |
| Wedge | 1,000 | 1.0 + 0.6 | 1.6 | 0.5 | 6,188 / 2,135 |
| Mix of all shapes | 2,963 | 1.3 + 1.3 | 2.7 | 1.2 | 10,627 / 3,000 |
| Cylinder | 7,500 | 1.1 + 2.2 | 3.3 | 1.8 | 9,188 / 3,141 |
| Stairs | 5,525 | 1.1 + 2.7 | 3.8 | 1.3 | 51,689 / 2,638 |
| Dome | 17,500 | 1.7 + 5.0 | 6.7 | 4.9 | 13,786 / 5,153 |
| Thin wall, 4 sides | 4,500 | 4.9 + 3.1 | 8.1 | 5.4 | 25,300 / 10,157 |
| Mix, 5,000 blocks | 30,180 | 13.8 + 13.5 | 28.4 | 11.8 | 101,532 / 28,704 |

- The cost is linear in the number of blocks. Top, 3D and Isometric cost about
  the same; Side costs less than half.
- `Index` layers skip the sort phase but look for the walls in the build phase:
  cubes 1.7 ms, mix 2.2 ms (0.5 and 1.1 after).
- Everything is one draw call. Draw calls and vertex size need no work here.
- In a profile of cubes about a third of the samples are in `get_tile()` and what
  it calls (shared pointer counts, a map search, a field search). Domes are
  bounded by the quads themselves: about 250 ns each to project and pack.

### 3.2 With a shadow light

Shadow pass for 500 blocks and one sun, adding the changes one after another, ms:

| Shape | Now | SHD-1 | + SHD-2 | + SHD-3 | Stamp quads now / after |
|---|---|---|---|---|---|
| Cube | 0.6 | | | 0.2 | 455 / 419 |
| Tiles alone | 11.4 | | | 2.2 | 26,900 / 3,700 |
| Dome | 6.7 | | | 6.4 | 17,200 / 17,200 |
| Mix | 535 | 116 | 57 | 20 | 242,900 / 54,800 |
| Thin wall, 4 sides | 1,436 | | | 77 | 845,800 / 154,000 |
| Stairs | 2,634 | 430 | 243 | 72 | 950,400 / 138,300 |
| Cylinder | 4,931 | 828 | 420 | 191 | 1,647,200 / 353,300 |

"Stamp quads" includes the erases. With a lamp: tiles 11.1 -> 1.1, mix 551 -> 8,
stairs 3,071 -> 33, cylinder 4,238 -> 39. A cylinder frame uploads 422 MB of
vertices now and 91 MB after.

By size, mix under a sun (whole frame): 120 blocks 33 -> 4 ms, 252 blocks
142 -> 10, 500 blocks 538 -> 21. Four times the blocks cost 16 times as much now
and 5 times after.

- A solid field of cubes is cheap because its sides are hidden. Domes are cheap
  because their faces are slopes, which receive no shadows. The expensive case is
  **many upright faces in view**: anything round, stairs, thin walls, and, for the same
  reason, cubes with gaps (not measured). The view does not matter much: mix costs 368 ms in Top.
- In a profile of the cylinders 47% of the samples are in
  `project_to_card_plane()` and 43% in `render_shadow_pass()` itself.

## 4. Findings: shadows

All in `src/imgui/shadow_pass.cpp` unless said otherwise. SHD-1 to SHD-3 are in
`prototypes/01_shadow_receivers.patch`.

### SHD-1 (P1, S): receivers in any direction must use the caster grid -- done

**Where:** `caster_grid::build()` line 438 puts every caster with
`axis.y != 0` into `always_`; line 840 loops over all active casters when the
receiver's `axis.y != 0`.

**Why it costs:** `spec/66_performance_and_cleanup_review/` LGT-2 added the grid
for sprites, whose feet lie along x. Faces of blocks face any way, and every
upright face of an Isometric view is turned. With 500 cylinders that is some
thousand receivers times 4,096 casters.

**Change:** put every caster in the grid with a box from both ends of its base
line plus the shadow's travel, and add a query for the rectangle around a
receiver's base line. The cells are coarse, so also test the caster's own box
before calling back.

**Gain:** 4.6 to 6 times. **Risk:** low; the picture was identical bit for bit in
the scenes compared, though up to 30% of the stamps disappear (they never
touched the receiver).

### SHD-2 (P1, S): reject faces of solids before projecting them -- done

**Where:** `emit_caster` line 589. The early test of LGT-2 is only for cards
(`receiver && !c.solid`); a solid face goes through the full strip loop, and
`project_to_card_plane()` (`src/render/shadow_projection.hpp:144`) computes
`cos`, `sin` or a length again for every corner.

**Change:** work out the direction and the travel per height once per caster
(once per light for a sun), project the four corners, and return when all lie
behind the receiver, all are past `max_length`, or their bounds miss the
receiver. Leave a face that is partly behind the receiver to the strips.

**Gain:** a further 1.8 to 2 times. **Risk:** low; same pictures as SHD-1 (section 7).

### SHD-3 (P1, S): one strip where the projection is affine -- done

**Where:** line 631, `shadow::strip_count()` (`shadow_projection.hpp:84`): a sun
on a receiver always gets 10 strips, a lamp 4 to 16.

**Why they are not needed:** all points of a caster move along one direction by
an amount linear in their height, for a lamp too: the shear depends on the
caster's base alone. On a receiver, one strip is the same shape as ten. Strips
matter only where opacity changes across the face (a solid's fade past 75% of
`max_length`), where part of a face is behind the receiver, or for a lamp on the
ground past the soft cap (half of `max_length`) or near the range's edge.

**Change:** compute the two end rows first. Keep one strip when both are valid
and opacity is equal along the height (for a solid, at all four corners);
otherwise use `strip_count()`. The patch has the exact conditions.

**Gain:** a further 2.2 to 3.4 times, and it also speeds up painted walls and
sprites. **Risk:** low. Edges round differently: up to 143 single pixels of
921,600 changed, by at most 30 of 255. Tests that count stamps are not affected
(`stamps` counts casters), tests that count vertices would be.

### SHD-4 (P2, M): fewer faces per block. Not prototyped -- open

After SHD-3 the time is proportional to the stamps, and 500 cylinders still make
353,000. Two multipliers are left:

- **Receivers:** `src/render/tile_quads.cpp:566` records every facet. Spec 71's
  DESIGN 5.3 says "a curved side receives as one card through its middle"; this
  was not built. A cylinder shows up to 8 facets.
- **Casters:** `src/imgui/scene_geometry.cpp:501` records every face. A convex
  part's shadow is the outline of its projected corners: one polygon and one
  rejection test instead of about 15 lit faces.

**Change:** start with the casters: record one caster per convex part
(`block_shape::parts`) and stamp the convex hull of its projected corners as a
fan of quads. Estimate: about half the stamp quads for a cylinder, and 10 times
fewer rejection tests. Then decide about the receivers.

**Risk:** medium. One card for a curved side changes the picture: its rectangle
does not follow the curved foot, so a shadow would spill or stop short. Merge
only neighbouring facets, or draw the stamp over the facets' own quads. Agree the
look with the user first.

### SHD-5 (P2, S): with a sun, the limit keeps the wrong faces -- done

**Where:** line 539. Above 4,096 lit faces (`kFacesPerCaster` x
`render.shadow_max_casters`) the casters are sorted by distance to
`desc.position`. For a sun that is where the *Sun object* stands
(`src/imgui/frame_lights.cpp:327`), which means nothing. 500 cylinders exceed the
limit, so shadows go missing far from that object, inside the view. Found by
reading; the missing shadows were not looked at.

**Change:** for a directional light measure from the middle of the layer's view.
Compare squared lengths and use `std::nth_element` where order beyond the limit
does not matter (keep it deterministic: ties by index). Limit whole blocks, not
faces, or a block at the edge casts half a shadow.

**Tests:** a map over the limit with the Sun object far away; the blocks in the
middle of the view keep their shadows, and moving the object changes nothing.

### SHD-6 (P2, M): thousands of draw calls -- done, another way

**Where:** `kGroupCells`, line 576, and the overlap test at line 810. Erases and
stamps alternate between two pipelines, and a group ends when a cell overlaps
another one in it. Neighbouring blocks nearly always overlap, so 500 cylinders
need 4,900 draw calls and the mix 1,100. The demo `tilemap_blocks` has 162. On
`sdl3_gpu` this may cost more than on GL; it was not measured.

**Change:** one group per block: the visible faces of a convex part do not overlap
each other, so record their erases together. Then test overlap between blocks,
not faces. Alternatively, try one pipeline for both operations.

**Tests:** the order "erase, then receive" for overlapping cells
(`ShadowPassGlTest`), and `result.draws` for a row of blocks.

### SHD-7 (rejected): skipping faces turned away from the light

The lighting shader already leaves such a face dark, so its shadow looks useless.
It was prototyped and dropped: the mask has half resolution, so its edge shows on
the next face (up to 50 of 255 along edges, 3,800 to 6,800 pixels), and
`ShadowPassGlTest.ShadowFallsOnAnAngledWallOfAnIsometricView` fails. It saved 3%
of the mix's stamps and 10% of the cylinders'. Not worth it.

## 5. Findings: geometry

GEO-1 to GEO-4 are in `prototypes/02_block_geometry.patch` and were only measured
together (section 3.1).

### GEO-1 (P2, S): look tiles up once per chunk, not once per cell -- done

**Where:** `src/scene/tilemap_draw.cpp`: `block_frame` (line 585 on) reads five
slots and six neighbours per block, `visible_walls()` (770) reads the block again
though it has its id, and `tilemap_places::wall_item()` (464) copies
`block_levels()` and calls `ramp_run_at()` for every block, ramp or not. Each read
is a full `tilemap_component::get_tile()` (`tilemap_component.cpp:561`): page,
index, shared pointer, map search, field search.

**Change:** a small reader that keeps the chunk pointers it met
(`chunk_tiles()`), as `crease_finder` in `src/scene/tilemap_ao.cpp` does. Find the
block levels and the owner's height once per `tilemap_places`. Ask for the ramp
run only for ramps. In `expand_tilemap_cells()` (217) do not resolve slots and
neighbours: only cell references are kept.

**Risk:** the reader must not outlive an edit of the map; keep it local to one
call.

### GEO-2 (P2, S): `block_quads()` should neither allocate nor sort -- done

**Where:** `tilemap_draw.cpp:891`. It returns a new vector per block, and for
shapes with several parts builds a `std::set` per part (947) to find the part's
middle, then sorts the parts by depth: 51,689 allocations per frame for 500 stairs.

Only stairs and the inner corner have several parts. The visible faces of one
convex part never cover each other, so every other shape needs no order at all.

**Change:**

- An overload that fills a caller's vector, used by `block_painter::append()` and
  `add_map_casters()`.
- Store the order of the parts in `block_shape` when the catalogue is built: one
  list per `view_heading`, so 8 (4 straight, and the 4 diagonals that Isometric
  uses). The sort of today uses the heading alone, so Top, Side and 3D share a
  list. `block_quads()` then only walks the list.
- Work the lists out with the sort of today, ties included (`stable_sort`, 1e-3).

**Cells that are not square:** the depth of a part uses the cell's width and
height, and the lists would assume a square. This matters only for the inner
corner in the two diagonals where its parts are equally deep: there the longer
side of the cell decides. Stairs, straight headings and the other two diagonals
never depend on it. Handle that case (a second list, or the sort of today when
width and height differ).

**Tests:** the stored order equals the order of today for every shape, turn, flip
and heading, with square cells and with cells twice as wide and twice as high.
`sink=hash` (section 7) must not change; add `shape=stairs,inner_corner` to the run.

**Gain:** the prototype keeps the parts' middles and still sorts them. Stored
orders are simpler, but little faster than that. (The patch uses a `thread_local`
map, to stay small, and room for 16 parts; do not copy either.)

### GEO-3 (P2, S): the draw order of blocks alone is already known -- done, not the follow-up

**Where:** `src/scene/block_order.cpp`, `block_draw_order()`. Solids are sorted,
and every tie between two solids follows that order. With no object among the
items the sorted order is the answer, yet strips, ties, a heap and a set are built.

**Change:** return after the sort when there are only solids. Otherwise keep ties
in one flat array instead of a vector per node, and use the set of waiting nodes
only when a tie cannot be kept.

**Tests:** `BlockDraw.WhatIsDrawnLastIsWhatIsNearest` and
`BlockDraw.ObjectsAreInFrontBehindOrOnTop`; add a comparison of the short and the
long way over random maps.

**Note:** 500 blocks with one object still take the long way; the app's scenes in
section 1 have one.

**Optional follow-up (P3, M): do not sort blocks in Isometric.** Not prototyped.
In a diagonal heading the key of a solid is its diagonal row of cells, its level,
floor before block, and its near edge. None of these depends on the camera, so
the order is fixed for a map and a heading. Either walk the cells in that order in
`expand_tilemap_cells()`, or keep the sorted list per map and heading, keyed by the
chunks' revisions, and skip what is not in view.

- Top, Side and 3D cannot keep a list: inside a row the key is the distance to the
  camera's column, and from the side also to the eye's height. Their rows are
  fixed, though, so they can be walked row by row, from both ends to the camera.
- Sprites move, so they are still placed among the blocks every frame. That part of
  `block_draw_order()` stays, and takes the fixed order as its input.
- **Gain:** small. After the prototypes the whole sort phase takes 0.3 ms for 500
  mixed blocks and 2.9 ms for 5,000, and only part of it is this sort. Do it only if
  a profile of a large map shows it.
- **Tests:** the walked or kept order equals the sorted one over random maps, for
  each heading, with several levels and thin walls, before and after an edit.

### GEO-4 (P2, S): resolve textures and facing codes once per map -- done

**Where:** `src/render/tile_quads.cpp:494` and `:498` resolve the atlas page for
every textured quad; `:507` runs `hypot` and `atan2` for every lit quad, though a
shape has a few dozen normals.

**Change:** keep both in the `block_painter`, which lives for one call. Better for
the codes: store them in `block_face` per heading.

### GEO-5 (P2, M): build the walls of a frame once -- not needed

`visible_walls()` or `walls_at()` runs up to three times per map and frame: to
list the cells (`tilemap_draw.cpp:217`), to draw them
(`src/imgui/scene_geometry.cpp:684` or `:714`) and for casters (`:464`, with more
chunks). Keep the resolved walls of the first pass and look them up by cell and
face. Do GEO-1 first and measure: it makes the repeated passes cheap, and this may
no longer pay. Not prototyped.

### GEO-6 (P3, M): cache the faces of a chunk -- open

Spec 71's DESIGN 4.3 already plans this. Key: the chunk's and its neighbours'
`chunk_revision()`, the tileset's revision, heading and which sides show. Keep
corners, uvs, facing codes and shade; projection and tint stay per frame. This
helps where quads dominate (domes: 4.4 of 4.9 ms after the prototype). Animated
tiles, cut-away volumes, the slice and the editor's solid view must bypass it.
Not prototyped.

### GEO-7 (P3, S): coarser round shapes when small -- open

DESIGN 4.3 also promises "a coarser version when a cell is under 24 pixels"; it
was not built. A dome has 48 side facets, a cylinder 16. Half the segments halves
their quads, and their stamps (SHD-4). Choose by the layer's zoom, not per block,
so that neighbours match, and check that nothing visibly jumps at the threshold.

### BEN-1 (P1, S): the benchmark misses the expensive case -- done

`tests/bench/bench_blocks.cpp` has no lights, makes a new renderer every frame,
and its mock renderer decodes every vertex inside the timed part: domes take
9.8 ms with it and 6.0 without.

**Change:** replace it with one that has light, view, size and phase options, and
add a test that needs no clock: a map of
cylinders under a sun, twice as large, must not make more than about twice as many
stamps. `shadow_pass_result::stamps` has the number. For the pairs that are
tested and rejected, add a counter beside it.

### DOC-1 (P3, S): the design and the code differ -- done

Update `spec/71_block_shapes/DESIGN.md` with whatever is decided: section 4.3 (no
coarser shapes, no cache), section 5.3 (each facet receives, not one card), the
viability table (it says the path is fast enough, measured without shadows) and
the figures in `PLAN.md` step 3.

## 6. Order of work

| Package | Findings | Done when |
|---|---|---|
| 1 | SHD-1, SHD-2, SHD-3, BEN-1 | `tilemap_blocks` spends under 3 ms in `shadows` here; the stamp test exists |
| 2 | SHD-5 | its test passes |
| 3 | GEO-1 to GEO-4 | 500 mixed blocks take about 1.2 ms in the benchmark |
| 4 | Measure again, on a real GPU too, then SHD-6, SHD-4, GEO-5 | decided from numbers |
| 5 | GEO-6, GEO-7 and the follow-up of GEO-3 if a game needs them; DOC-1 | |

Packages 1 to 3 are independent of each other. Take the patches as a guide, not
as final code: remove `BLOCK_PROTO`, and fold the retry loop of SHD-3 into a small
function that tells whether one strip is enough.

`tilemap_places` changes size: it is in a public header, so rebuild everything that
includes `tilemap_draw.hpp` (the tests do).

## 7. How to check that nothing changed

The prototypes were checked like this. Repeat it for each package:

- **Tests:** `genie_scene_tests` (472 pass) and `genie_imgui_tests` (540 pass, 4
  skip, the same as before). Watch the skipped ones: with several GL test
  processes at once, 74 tests skipped themselves and a real failure (SHD-7) stayed
  hidden. Not run with the prototypes: the other test programs, among them
  `tests/test_demo_lighting.cpp`.
- **Geometry:** `sink=hash` in the benchmark prints a hash of all vertices.
  GEO-1 to GEO-4 must keep it: identical for mix, dome and thin walls in all four
  views.
- **Pixels:** screenshots of the `tools/stress_blocks.py` scenes
  (`--exit_after_frames=2 --screenshot=...`), before and after. SHD-1 and SHD-2
  alone: identical for the mix under a sun and a lamp, with 25 pixels one level
  off in the cylinders under a lamp. With SHD-3: identical in 7 of 14 scenes, the
  rest within what SHD-3 states. Do not compare the demo scenes this way: they
  have actors that move with the clock.

## 8. What was implemented

The app on the scenes of section 1, measured the same way (the machine is shared:
repeated runs differ by up to a third):

| Scene | Before | After | Of it shadows | Draw calls after |
|---|---|---|---|---|
| `tilemap_blocks` (shipped demo) | 42.1 ms | 3.3 ms | 39.5 -> 1.9 | 82 (162 before) |
| 600 mixed blocks, no light that casts | 2.6 ms | 1.4 ms | none | 2 |
| 600 mixed blocks, sun | 1,216 ms | 15 ms | 1,213 -> 12 | 546 |
| 600 mixed blocks, lamp | 1,127 ms | 48 ms | 1,123 -> 46 | 642 |
| 600 stairs, sun | 4,034 ms | 35 ms | 4,029 -> 31 | 718 |
| 600 cylinders, sun | 5,716 ms | 35 ms | 5,710 -> 31 | 400 |

`tilemap_blocks` on `sdl3_gpu` (lavapipe): shadows 39.6 -> 2.3 ms. In the benchmark
500 cylinders under a sun need 591 draw calls instead of 4,873, 500 mixed
blocks 487 instead of 1,127. A real GPU was still not measured.

**Different from the findings above:**

- **SHD-6** does not group by block. Each cell gets a level, one above the highest
  level of the earlier cells it meets, and the pass draws level by level: all
  erases, then all stamps (`draw_levels` in `src/imgui/shadow_pass.cpp`). It
  needs to know nothing about blocks. **Cells that only touch count as meeting**: a
  stamp includes the pixels on its receiver's edge, and leaving that out put
  some 500 wrong pixels into two of the stress scenes. The quads are collected 8,192
  at a time; more saves draws but is slower, as they leave the CPU caches.
- **SHD-5** sorts instead of using `nth_element`, so that ties stay in order. The
  faces left out are now those far from the middle of the view.
- **GEO-2** stores 24 orders for each shape with several parts: 8 headings for square, wide and high cells.
- **GEO-4** keeps the codes of the last normals in `block_painter`, not in
  `block_face`.

**Same picture:** the geometry hashes of 7 shapes in 4 views equal those of
`9133b7b`. Of 19 stress scenes on `sdl3_gl`, 10 are identical and 7 differ within
what SHD-3 states (up to 219 pixels, by at most 30 of 255). Stairs and cylinders
under a sun differ in 1,667 and 1,087 pixels: they are over the caster limit, and
SHD-5 brings back shadows that were missing. With
`render.shadow_max_casters` raised above the need, both are identical too.

**Not done:**

- **SHD-4:** dense fields of stairs or round shapes, and of mixed blocks under a lamp,
  still miss 60 fps here (30 to 50 ms). A hull
  per convex part would about halve their stamps, but also needs the faces of today
  as a fallback where a shadow fades or a part is behind the receiver. The merging of
  receivers changes the look and needs the user's agreement, as does GEO-7.
- **GEO-5:** after GEO-1 finding and sorting the walls of 500 mixed blocks takes
  0.3 ms, so building them once would save little.
- **GEO-6** and the follow-up of **GEO-3**: for games with very large maps or many domes.

**Tests:** `src/imgui/tests/test_shadow_pass.cpp` counts pairs, strips and draws
without a clock, and checks the limit and the order of cells that meet;
`src/scene/tests/test_block_shape.cpp` and `test_block_draw.cpp` compare the stored
order of parts, the short way of the draw order and `tile_reader` with the plain
ways.
