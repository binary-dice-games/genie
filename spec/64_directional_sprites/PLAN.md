# 64_directional_sprites -- implementation plan

Design: [DESIGN.md](DESIGN.md). Follow the steps in order, keep the existing
tests green after each, and record each step's result.

The steps were written in this order but built, tested and committed together,
so a step's result below was checked with all of them in place.

## Step 1: image tables and handles

**Goal:** finding the current image or frame builds, hashes, copies and
searches nothing (section 5). No visible change.

**Deliverables:**

- First, a benchmark of 10,000 still and 10,000 animated sprites, a tilemap
  with animated tiles and a particle system with `"sprite_animation"`, with
  its result recorded here.
- Images ordered by animation and frame, sequences and the sorted names, in
  `texture_atlas_toolchain` and `src/baked/baked_atlas`
  (`kAtlasFormatVersion` 3, `output_version()` raised so that existing atlases
  are baked again).
- `atlas_asset`: the arrays, `image(index)`, name lookup, `generation()`.
- Handles in `sprite_component` and `animated_sprite_component`; frame numbers
  in `animation_manager` tracks; frame numbers in particles; sequences in
  tileset tiles, and an image index in `tile_draw` and `wall_draw`.
- `shown_image()` (section 3), used by every place that calls
  `current_image_name()` to draw, pick or simulate: `genie_ui_renderer`,
  `shadow_pass`, `image_pivot_sync`, `sort_order`, `physics_manager`,
  `animation_manager`, `thumbnail_generator`. `current_image()` stays for the
  editor and scripts.

**Tests:** toolchain and atlas: frames in order, gaps in frame numbers, stills,
round trip, name lookup, generation after a reload. Sprite: the handle follows a raw
`"image"` or `"animation"` write, a localized image and a reload with other
frames. Existing render, tile, particle, picking and physics tests unchanged.
The benchmark again.

**Status: done.** `src/assets/atlas_ref` holds a component's handle. Benchmark
`genie_bench_sprites` (`tests/bench`, `-DGENIE_BUILD_BENCHMARKS=ON`), mock
renderer, milliseconds for 10,000 of each, animation tick + image sync + view:

| | Before | After |
|---|---|---|
| Still sprites | 0.0 + 19.2 + 51.8 = 71.0 | 0.0 + 17.9 + 55.2 = 73.1 |
| Animated sprites | 144.2 + 24.3 + 64.0 = 232.5 | 23.9 + 24.0 + 63.3 = 111.3 |
| Animated tiles | 3.8 | 3.8 |
| Particles | 5.1 | 2.6 |

Runs on the shared machine used differ by up to a third. Still sprites are
unchanged within that: resolving names was never their cost (callgrind: 8% of
the image sync now; the rest is field access).

## Step 2: facing

**Goal:** objects have a world facing (section 2.1).

**Deliverables:** `src/math/facing.hpp` (facings, `view_turn()`, slot,
nearest facing of a vector); `"facing"` and `face()` on `PoseComponent`;
`object::world_facing()`.

**Tests:** the slot table against `view_2d::turn_vector()` in all headings and
pitches; mirrored; parents; replication; scripts.

**Status: done.** The facing names are registered keys, so that scripts read
them as text.

## Step 3: direction sets in the atlas

**Goal:** the baked atlas holds complete sets (sections 2.2, 2.3).

**Deliverables:** `"directions"` in the atlas `.meta`; inference, filling and
flags in `texture_atlas_toolchain`; the set list in `src/baked/baked_atlas`;
both versions raised again; sets in `atlas_asset`.

**Tests:** as listed in section 11 for the toolchain and atlas.

**Status: done.** Atlas format 4, `output_version()` 6.

## Step 4: sprites and animated sprites

**Goal:** every view draws, casts and picks the right image.

**Deliverables:** set handles in sprites and animated sprites; views passed to
`shown_image()`; mirrored slots; size, pivot and union culling bounds when
`same_box` is false; points keyed on the frame number.

**Tests:** as listed in section 11 for the renderer; a facing change keeps the
frame and fires no event.

**Status: done.** `src/imgui/tests/test_directional_sprites.cpp`. Only a set
takes size and pivot from the member; any other image uses the sprite's own.

## Step 5: simulation shapes

**Goal:** shapes follow the facing and never a view (section 4).

**Deliverables:** `physics_manager` replaces a `Sprite` shape on a facing
change when `same_collider` is false; editor outlines from the same shape.

**Tests:** as listed in section 11 for the simulation; host and client with
different headings.

**Status: done.** The shape is replaced on the same Box2D body. Physics takes no
view, so instead of a session with two headings, `"facing"` is tested to
replicate and views to change no component.

## Step 6: tile sprites

**Goal:** `TileSpriteComponent` pages follow the view (section 6).

**Deliverables:** page table; a page argument through `visible_tiles()` and
the tile drawing, shadow and picking paths; chunks of every page in the
culling index; one clock per set.

**Tests:** page per heading, different layouts, clock and end event,
collision.

**Status: done**, with a view heading instead of a page argument: `shown_page()`
finds the page wherever a heading is already known.

## Step 7: editor, importer and demo

**Goal:** directional content is made and used without scripts.

**Deliverables:** Inspector, Assets window and facing arrow (section 7);
`glb_import.py`, with its `version` in `tools/import/importers.json` raised so
that existing imports run again (65 section 6); the demo's `mover.py`, `story.py`, `multiplayer.py` and
`demo_mover.cpp` use `face()` and set names, and its scenes the `idle` and
`walk` sets.

**Tests:** assigning a set by drag, with undo; `test_glb_import.py`; the demo
project's tests.

**Status: done.** The Inspector's Page dropdown and Center Flip Pivot existed for
tilemaps only; tile sprites have them now. The importer's tests that need
Blender (7) were skipped here.

## Step 8: verification and docs

**Goal:** confirm the result on real output and document it.

**Deliverables:** screenshots in four headings, `Top` and `Isometric`, on both
backends; the final measurement; `docs/perspective.md`, `docs/animation.md`,
`docs/importing.md`; spec 53 section 6; `spec/INDEX.md` status.

**Tests:** screenshot test as in `tests/test_demo_lighting.cpp`.

**Status: done.** `DirectionalSpritesShowTheSideEachViewSees` renders a set next to
the member expected and its opposite in the eight views, on both backends.
Directional against plain sprites: image sync 16.0 against 17.9 ms, view 56.7
against 55.2 ms; animated, 113.4 against 111.3 ms in all.

## Step 9: sixteen directions and file name patterns

**Goal:** sets of 4, 8 or 16 directions work the same, and an atlas's `.meta`
says how its source files are named (sections 2.1 to 2.4).

**Deliverables:** sixteen facings and slots in `src/math`, the baked atlas
(format 5, `output_version()` 7), sprites and tile sprites; `face()` as fine as
the art; `src/toolchains/atlas_naming`, used by the atlas and tileset
toolchains; `glb_import.py --directions 16`; docs.

**Tests:** slots, filling and nearest facings in sixteenths; every view of a
sixteen-direction sprite; art of 4 and 8 directions unchanged; name patterns.

**Status: done.** Atlas format 5, `output_version()` 7. The isometric case of
`Facing.SlotIsWhereTheFacingPointsOnScreen` undid a squash that
`turn_vector()` does not apply; rounding to eighths had hidden it. The importer's
tests that need Blender were skipped here, so `--directions 16` is tested for its
names and angles only.

## Completion Criteria

- One scene with a sprite, an animated sprite and a tile sprite shows the right
  side of each in all four headings, top and isometric, with no script that
  knows the view.
- Two Scene views with different headings are both right in the same frame.
- Physics, navigation and occlusion are identical whatever any view looks at.
- Content that names single images renders as before.
- Step 1's benchmark is no slower than its baseline anywhere and faster for
  whatever is animated, and directional sprites cost the same as plain ones
  within noise.
