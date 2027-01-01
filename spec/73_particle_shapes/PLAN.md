# 73_particle_shapes -- implementation plan

Design: [DESIGN.md](DESIGN.md); "section N" below refers to it. Follow the
steps in order and keep the existing tests green after each. Update this plan
before diverging from it, and record each step's result as a **Status** line.
No bison or wish change is expected; if one turns out to be needed, propose it
first.

Step 1 has no visible effect, 2 corrects side-view scenes, 3 and 4 are the
feature, 5 and 6 the editor, 7 the demo and documents.

## Step 1: the shape

**Goal:** a shape can be sampled, tested and outlined, with no component using
it (section 3.1).

**Deliverables:** `src/particle/particle_shape.hpp/.cpp` with the kinds
`point`, `line`, `box` and `circle`, `sample()`, `weight()` and `outline()`;
listed in `src/CMakeLists.txt`.

**Tests** (`src/particle/tests/test_particle_shape.cpp`, fixed seeds):

- Every sample is inside; edge samples are on the outline.
- Even by area: a circle's inner half by area, and each quarter of a wide box,
  get their share of 10,000 samples within a tolerance. Even along the edge of
  a wide box.
- Outward directions: radius, box side normals in both modes, the centre.
- `point` leaves the random generator untouched.
- `weight()` at the centre, in the falloff, just inside and outside the edge,
  with falloff 0 and 1.
- Zero and negative sizes, a box with one side 0.

**Status: planned.**

## Step 2: the simulation plane

**Goal:** particles of vertical-plane scenes are simulated in the physics plane
(section 3.4).

**Deliverables:**

- `src/particle/particle_plane.hpp/.cpp`: `upright_plane()`. The shared
  `plane_transform()` beside `height_of()` in `src/scene/object.*`, used by
  `physics_manager.cpp` in place of its own.
- `particle_manager`: pool, attractors, collision and bounds in the emitter's
  plane; comments of `particle_draw_info` and `live_bounds()`.
- `append_emitter_particle_quads()` and `add_emitter_cells()`: the same
  predicate instead of `vertical && !flat`, and the offset from the current
  plane position.

**Tests:**

- `src/particle/tests/test_particle_plane.cpp`, vertical scene: an attractor
  above pulls up; one on another row at the same height pulls sideways only; a
  particle bounces off a floor below its emitter; bounds by height; flat
  emitters and screen-space layers use `(x, y)`.
- Floor scene: positions equal those recorded before the change.
- `src/imgui/tests/test_genie_ui_renderer_deferred.cpp`: a vertical scene's
  quads are where they were while the emitter stands still, in side and top
  views; when it rises, particles already born stay at their place on screen.
- Physics tests unchanged and green.

**Status: planned.**

## Step 3: emitter shapes

**Goal:** particles are born in an area (section 3.2).

**Deliverables:** the five fields with cached accessors, `Enum` tables and
descriptions; the class comment; spawning through `particle_shape`; spawn
settings read once per emitter and tick rather than per particle.

**Tests** (`test_particle_manager.cpp`): each shape and both `"emit_from"`
values; position, rotation and non-uniform scale of the object; `Outward`, with
spread and with negative speed; default emitters give the recorded sequence of
positions, sizes and tints; unknown keys act as the defaults; cached accessors
follow writes; save, load and clone; a shape in a vertical scene stands up.

**Status: planned.**

## Step 4: wind areas

**Goal:** a force field can be local (section 3.3).

**Deliverables:** the five fields and accessors; gathering with the inverse
transform and the layer's space; `weight()` on wind and turbulence; the space
rule for attractors.

**Tests** (`test_particle_attractor.cpp`): a particle inside, outside, and
entering and leaving; falloff; turned and scaled areas, scale 0; `Local` and
`World` direction; overlapping areas add up; world and screen-space layers do
not mix, for areas and attractors, while `Global` reaches both; the recorded
sequence with global turbulence is unchanged; a vertical scene.

**Performance:** `st_particles` of spec/66 (about 5,000 particles), measured
before step 2 and after this one: no measurable change as it is, and with ten
wind areas added the particle tick stays below 1 ms. Record the numbers here.

**Status: planned.**

## Step 5: outlines

**Goal:** what a selected particle component covers is visible (section 5).

**Deliverables:** `src/imgui/particle_gizmo.hpp/.cpp` (pure geometry), drawing
in `scene_gizmos.cpp`, the call in `viewport_interact.cpp`.

**Tests** (`src/imgui/tests/test_particle_gizmo.cpp`): points for each shape,
the falloff outline, the attractor's boundary, arrows for both directions; top,
side and isometric views; vertical scenes. Look at screenshots of the three
components in top, side and isometric views.

**Status: planned.**

## Step 6: handles

**Goal:** sizes can be dragged (section 5).

**Deliverables:** hit test, drag and commit as for the cull volume gizmo, one
undo step per drag; the existing gizmos keep priority where handles overlap.

**Tests:** dragging each handle, snapping, a turned and scaled object, minimum
size 0, one undo step per drag, cancel.

**Status: planned.**

## Step 7: demo and documents

**Goal:** the feature is confirmed on real output and documented.

**Deliverables:**

- `projects/demo/assets/scenes/particles.scene`: rain from a `Line`, leaves
  from a `Box`, a `Circle` of sparks, a vent with a wind area through smoke.
  Baked through the usual pipeline.
- `docs/particles.md`: a guide to the three components, the table of section
  3.2, wind areas, side-view scenes, and what particles cannot do yet. A row
  and a mention in `README.md`; `docs/demo_content.md`.
- `spec/19_particles/DESIGN.md`: fields, forces, plane.
  `spec/55_side_view/DESIGN.md` if its particle notes change. This design and
  `spec/INDEX.md`: status.

**Tests:** the particle scene's screenshot test on both backends, extended to
the rain and the circle. Look at the PNGs (`GENIE_DEMO_SCREENSHOT_DIR`), not
only at the assertions.

**Status: planned.**

## Completion Criteria

- Rain over the whole view, an area of fog and a magic circle each need one
  emitter and no script.
- A vent lifts only the smoke above it, and its prefab works turned.
- Floor-plane scenes with today's components give the same particles as before.
- In a side-view scene, areas, attractors and collision act by height.
- The outline drawn in the editor is where particles are born.
- Both backends agree; Linux tests pass. Record any of the `wasm`, MSYS2 and
  MSVC builds that were not verified.
