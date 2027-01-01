# 73_particle_shapes -- implementation plan

Design: [DESIGN.md](DESIGN.md); "section N" below refers to it. **Start after
steps 1 to 3 of [../74_shapes/PLAN.md](../74_shapes/PLAN.md)**: the geometry,
the shape fields and the gizmo. Follow the steps in order and keep the existing
tests green after each. Update this plan before diverging from it, and record
each step's result as a **Status** line. No bison or wish change is expected;
if one turns out to be needed, propose it first.

Before step 1, record for the tests and for comparison: the positions, sizes
and tints of a default emitter with global wind over 100 fixed steps, and the
timings of `st_particles` (spec/66, about 5,000 particles).

## Step 1: the simulation plane

**Goal:** particles of vertical-plane scenes are simulated in the physics plane
(section 4).

**Deliverables:** one `upright` predicate used by `particle_manager`,
`append_emitter_particle_quads()` and `add_emitter_cells()`; pool, attractors,
collision and bounds in the emitter's plane; drawing relative to the current
plane position; comments of `particle_draw_info` and `live_bounds()`.

**Tests:**

- `src/particle/tests/test_particle_plane.cpp`, vertical scene: an attractor
  above pulls up; one on another row at the same height only sideways; a
  particle bounces off the floor below its emitter; bounds by height; flat
  emitters and screen-space layers use `(x, y)`.
- The recorded floor-scene sequence is unchanged.
- `test_genie_ui_renderer_deferred.cpp`: quads of a still emitter in a vertical
  scene are where they were, in side and top views; when it rises, particles
  already born stay in place.

**Status:** done. Three tests draw a vertical scene's particles in side and top views.

## Step 2: shapes

**Goal:** particles are born in, blown in and drawn to shapes (section 3).

**Deliverables:** shape fields on the three components, with the fields of
sections 3.1 and 3.2; spawning, areas and attraction through `shape2d`; the
space rule; the attractor's `"length"` fallback; gizmo additions (direction
arrows, spread, wind direction, falloff).

**Tests** (`test_particle_manager.cpp`, `test_particle_attractor.cpp`,
`src/imgui/tests/test_shape_gizmo.cpp`):

- Each kind with both `"emit_from"` values, on moved, turned and scaled
  objects; `Outward` with spread and with negative speed; vertical scenes.
- Wind: inside, outside, entering, leaving, falloff, scale 0, `Local`, areas
  adding up; world and screen-space layers do not mix while `Global` reaches
  both.
- Attraction to each kind; an old `Line` with `"length"` pulls as before.
- The recorded sequence is unchanged.
- Each added handle: drag, snap, one undo step. Look at screenshots.

**Performance:** `st_particles` unchanged within noise; with ten wind areas the
particle tick stays below 1 ms. Record the numbers here.

**Status:** done. The gizmo additions are `src/imgui/particle_gizmos.cpp`; their tests
are in `test_transform_gizmo.cpp` (`ParticleGizmoViewTest`), beside the other
gizmos that need a view. Development build (`-O1`), 10 emitters, 4900 particles:
58 us a tick before, 63 us now; with a global wind and an attractor 103 us
before, 124 us now. So not within noise: each particle costs 1 to 4 ns more.
With ten wind areas 383 us.

## Step 3: preview

**Goal:** a selected effect runs in the editor (section 5).

**Deliverables:** `particle_manager::preview()`; its call in the edit branch of
`update_session()`; Inspector controls and live count; the View menu toggle
and its persistence.

**Tests:** particles appear on selection, also for descendants, and go on
deselecting, scene change and play; only the selected ones advance; edits apply
to running particles; fields, modified flag, undo history, events and scripts
are untouched; `"playing"` off; pause and restart; the toggle; paused play mode
is not previewed.

**Status:** done. The toggle lasts for the session, as every other toggle of the View
menu does; the design says so now.

## Step 4: bursts and one-shots

**Goal:** an explosion is one object with no script (section 6).

**Deliverables:** `src/particle/emitter_cycle.hpp`; fields, methods and requests;
the corrected limit; removal when done; the preview's repetition.

**Tests** (`src/particle/tests/test_emitter_cycle.cpp` and the manager's):

- Each row of the table in section 6; several cycles in one long step; a
  duration that is no multiple of the step; starting again; changing fields
  during a cycle.
- `play()`, `stop()` with and without clearing, `burst()` while stopped.
- The done event once per end; removal with children, with two emitters, from a
  prefab, and never in a preview.
- At the limit nothing is saved up: raising it, or starting again, gives no
  backlog; a burst larger than the limit.

**Status:** done.

## Step 5: curve time and size

**Goal:** curves fit particles of any life, and particles grow and shrink
(sections 7 and 8).

**Deliverables:** `"curve_time"` and `"size_curve"`; an "identity when empty"
evaluation for `float_curve`; the curve widget's range and the rescaling in the
Inspector; the template's default.

**Tests:** all three curves in both modes for two lives; empty curves; drawn
and collision size; bounds; rescaling and its undo; old scenes look the same.

**Status:** done. The curve widget also adds and removes keys: an empty `"size_curve"` could
not be edited otherwise.

## Step 6: rotation, gravity, drag and influence

**Goal:** particles turn, fall and slow down (section 8).

**Deliverables:** the fields and the two values per particle; the step order;
turned quads in `particle_quads.cpp` for flat and upright emitters; projected
alignment.

**Tests:**

- Angles at birth, spin, alignment with and without motion, with an offset.
- Gravity and drag against the closed solution, at 30 and 120 steps a second.
- Influence 0, 1 and 2 on wind, areas and attractors.
- Quads of turned particles, flat and upright, in top, perspective, isometric
  and side views; culling at the view's edge.
- The recorded sequence is unchanged.

**Performance:** `st_particles` as it is, and with every property in use.
Record the numbers here.

**Status:** done. With ten areas and every property in use, 443 us a tick for 4900
particles.

## Step 7: demo and documents

**Goal:** confirmed on real output and documented.

**Deliverables:**

- `projects/demo/assets/scenes/particles.scene`: rain from a `Line`, turning
  leaves from a `Box`, a magic circle, a vent, growing smoke. `burst.py` only
  spawns; its timing and cleaning up become data. So do the platformer's dust
  and confetti. Baked through the usual pipeline.
- `docs/particles.md`: the three components, the effects table, side-view
  scenes, one-shots, curves, limits; a row and a mention in `README.md`;
  `docs/scripting.md` (methods); `docs/demo_content.md`.
- `spec/19_particles/DESIGN.md`, `spec/09_editor/DESIGN.md` (preview),
  `spec/55_side_view/DESIGN.md` if its particle notes change, this design and
  `spec/INDEX.md`.

**Tests:** the particle scene's screenshot test on both backends, extended to
the rain and the circle. Look at the PNGs (`GENIE_DEMO_SCREENSHOT_DIR`), not
only at the assertions.

**Status: done.** `ParticlesSceneShowsTheCampfireFlames` also checks the rain
along its line and the circle; the PNGs were looked at. Moving the platformer's
confetti showed that it had never been visible: the goals stand at x 1970,
outside the default `"bounds"` of 1000 units around the origin. Both prefabs
have wide bounds now, and `docs/particles.md` names the trap; the default is
unchanged.

## Completion Criteria

- Rain over the whole view, fog and a magic circle each are one emitter,
  configured by dragging.
- An effect is tuned without entering play mode, and looking at it never
  modifies the scene.
- An explosion cleans up after itself without a script.
- Particles with different lives fade out completely.
- A vent lifts only the smoke above it, and its prefab works when turned.
- In side-view scenes areas, attractors and collision act by height.
- Floor-plane scenes with today's components give the same particles as before.
- Both backends agree; Linux tests pass. Record any of the `wasm`, MSYS2 and
  MSVC builds that were not verified.

**Result:** met on Linux: ctest without failures, all demo scenes and the
platformer's `tests/play.py` included. Not verified: the `wasm`, MSYS2 and MSVC
builds. The `projects/packages` submodule was not checked out, so its content
was not run.
