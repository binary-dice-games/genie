# 55_side_view -- implementation plan

Implements [DESIGN.md](DESIGN.md). Step 1 needs only project 53; the rest start
after [../54_tilemap_levels/PLAN.md](../54_tilemap_levels/PLAN.md) is complete.

**Spec 54 is not implemented.** This plan takes only what a side view needs of
it: the pose `"elevation"` field, the scene `"level_height"` and signed tile
levels. Ramps, the floor agent, per-level lights and top-down navigation across
levels stay with 54.

**Ordering.** Follow the steps in order. Every step keeps the native build,
the `wasm` preset and existing tests green; rendering steps land on both
`sdl3_gpu` and `sdl3_gl`. `Planar` scenes and `Top` views behave as before
throughout. Update this plan before diverging and tag each step's result.
Do not run the full ctest (GUI abort dialogs) and keep build parallelism low.

## Step 1: cull hidden face planes

**Status: done.**

**Goal:** the top view visits only the faces it can show (DESIGN 3.2).

**Deliverables:** the visible face set of a view, chunk selection by it in
drawing, picking and ordering, per-chunk side culling under perspective.

**Tests:** face sets per heading and projection; unchanged render results.

## Step 2: space, pitch and projection

**Status: done.**

**Goal:** one projection for both pitches (DESIGN 2, 3.1).

**Deliverables:** scene `"space"` and `"physics_plane"`, camera `"view_pitch"`
and `"horizon"`, `view_2d` pitch, camera height and side pinhole, culling
rects.

**Tests:** `view_2d` round trips; `Top` results unchanged.

## Step 3: drawing the side view

**Status: done.** `"level_cull"` acts in side view only; the tile property
`"level_visibility"` waits for project 54.

**Goal:** a volume scene is seen from the side (DESIGN 3.2, 3.3).

**Deliverables:** side face sets, slice order and culling, objects, particles
and texts at `(x, z)`, `"backdrop"` layers, picking.

**Tests:** render tests of DESIGN 8; screenshots, ortho and perspective, two
headings.

## Step 4: editing in side view

**Status: done**, except tinting of farther slices (perspective shows depth;
"Hide Nearer Slices" hides the front ones). Script painting uses `set_tiles`
with `face`/`level`; MCP `paint_tiles` takes `depth`.

**Goal:** a platformer level can be painted (DESIGN 4).

**Deliverables:** `Top | Side` control, depth slices, painting and autotiling
on facing faces, ghosts, gizmos, MCP and script arguments.

**Tests:** editor tests: paint, fill, stamp, autotile and undo in `Side`.

## Step 5: vertical-plane physics

**Status: done.** One-way platforms use a pre-solve callback.

**Goal:** a side-scroller runs and jumps (DESIGN 3.4).

**Deliverables:** Box2D in (x, z), depth rows, tile collision by face
direction, `"one_way"`, signed levels, replication of elevation.

**Tests:** `Vertical` physics tests of DESIGN 8; identical results under both
pitches.

## Step 6: navigation

**Status: done.** A platform of `floor` faces (one-way ones too) is one nav
cell thick and solid to paths. Tile `nav_cost` is not applied in vertical
grids.

**Goal:** agents walk, fall and jump in a row (DESIGN 3.5).

**Deliverables:** the `Sideview` graph per depth row from face collision,
overlay in both pitches.

**Tests:** navigation tests of DESIGN 8; `Planar` paths unchanged.

## Step 7: camera, lights and audio

**Status: done.** Shadows are cast by sprites within the focused depth row;
side-view lighting and shadows under perspective are approximate.

**Goal:** a side-view game looks and sounds right (DESIGN 3.6).

**Deliverables:** follow in x and z, side-view lighting and occluders on both
backends and `wasm`, audio panning, particle gravity.

**Tests:** lit screenshots in both pitches; no light leak between depth rows.

## Step 8: conversion, docs and demo

**Status: done.** The jump run is a C++ physics test, not a script, and takes
no screenshots; demo screenshots were checked by eye.

**Deliverables:** Make Volume Scene; a volume copy of the platformer demo with
a perspective variant; `docs/tilemaps.md`, `docs/perspective.md`,
`docs/scripting.md`, README feature line; update the `DESIGN.md` of specs 11,
17, 53 and 54 and `spec/INDEX.md`.

**Tests:** conversion and undo; a scripted run jumps across a gap and checks
positions and screenshots, ortho and perspective.

## Step 9: 3D editing (added)

**Status: done.** The Scene view's `2D | 3D` button: perspective in either
pitch, the grid on the edited plane, a cursor marker, and painting, picking,
gizmos, pan and zoom that follow the projection.

**Tests:** plane projections round trip; painting in 3D; side-view move gizmo.

## Completion criteria

- A volume scene can be viewed from the top or the side without changing data.
- A platformer level paints in the Scene view's side pitch and plays with
  gravity and jumping in the vertical plane.
- Orthographic views do not visit face planes they cannot show.
- Planar scenes are unchanged.
