# 74_shapes -- implementation plan

Design: [DESIGN.md](DESIGN.md); "section N" below refers to it. Follow the
steps in order and keep the existing tests green after each. Update this plan
before diverging from it, and record each step's result as a **Status** line.
No bison or wish change is expected; if one turns out to be needed, propose it
first.

Steps 1 and 2 are the primitive, 3 makes it editable and already gives
triggers, colliders and nav zones handles; 4 to 6 add the new abilities.
[../73_particle_shapes/PLAN.md](../73_particle_shapes/PLAN.md) may start after
step 3.

Order used: 1, then 2, 4 and 5 together, since they rewrite the same functions
of physics and navigation; then 3, spec 73, 6 and 7.

## Step 1: geometry

**Goal:** every question about a shape is answered by pure code (section 3.1).

**Deliverables:** `src/math/polygon.hpp/.cpp` with the functions moved from
`src/sketch` and `src/render/occlusion_map.hpp`, their callers changed;
`src/math/shape2d.hpp/.cpp`.

**Tests** (`src/math/tests/test_polygon.cpp`, `test_shape2d.cpp`):

- Per kind: bounds, inside, depth, length, `point_at` at the ends, past them
  and around a closed outline, `closest`, outward normals for both windings.
- Samples over a grid of `u` and `v` are inside and evenly spread, by area (a
  concave polygon, a wide box, a circle's inner half) and by length.
- Equal steps along a spline are equal distances; it passes through its points;
  points on top of each other.
- Convex pieces: at most 8 corners, areas add up, none for a crossing polygon.
- Zero and negative sizes, too few points.
- Sketch and occlusion tests unchanged.

**Status: done.** `polygon.*` and `shape2d.*` are a small static library of their
own, `genie_shape`, because `genie_math` is header-only.

## Step 2: shape fields

**Goal:** the existing shaped components use one registration and one reader,
with the same behaviour (sections 3.2, 3.3).

**Deliverables:** `src/scene/shape_fields.hpp/.cpp`: options, registration with
script methods, the `ShapeFields` attribute, `shape_cache`;
`plane_transform()` beside `height_of()`; Trigger, Rigidbody, Nav Blocking and
Nav Terrain on them, still with their present kinds (nav zones gain
`"offset"`); physics, navigation and the overlay on `shape2d`, and the
functions named in section 4 removed.

**Tests** (`src/scene/tests/test_shape_fields.cpp`):

- Registration with few and all kinds, extra values, defaults; the registered
  fields of the four components equal those before, plus the new ones.
- Cache and revision after direct writes, animation and clone.
- Script methods on moved, turned, scaled and parented objects, in floor and
  vertical scenes and on a screen-space layer.
- Physics, navigation, overlay and scene file tests unchanged and green.

**Performance:** physics and navigation ticks of a platformer level, before
and after: no measurable change. Record the numbers here.

**Status: done.** Development build, before and after: 400 triggers and 300
bodies 514 to 536 us a physics tick, now 546 to 559; baking 400 cost zones and
100 static bodies 6.5 ms, now 6.9; a navigation tick 0.1 us. Repeated runs vary
by as much. The cache became a base class,
`shaped_component`, instead of a member (DESIGN 3.2). Physics keeps treating
screen-space layers of a vertical scene as it did.

## Step 3: gizmo and Inspector

**Goal:** shapes are configured by dragging (section 5).

**Deliverables:** `src/imgui/shape_gizmo.hpp/.cpp`, handles and drags for every
kind; `physics_plane_view` in its own header; `gizmo_handle::shape_edit` in
`scene_gizmos.cpp` and `viewport_interact.cpp`; the active shape of a selection
in `editor_manager`; the Inspector's shape group with conversion, copy and
paste; an icon category for Rigidbody.

**Tests** (`src/imgui/tests/test_shape_gizmo.cpp`, editor tests):

- Every handle of every kind; the opposite side stays, also when turned,
  mirrored and scaled; Alt; snapping; adding and removing points, never below
  the kind's minimum; top, side and isometric views; vertical scenes.
- One undo step per drag; cancel; a component of a test extension gets the
  gizmo by registration alone.
- Choosing the active shape by outline and by Inspector; hidden categories;
  the move gizmo's priority.
- Each kind conversion and its undo; paste onto a component without that kind.
- Look at screenshots of each kind in top, side and isometric views.

**Status: done.** Also built: Escape cancels a drag; the grid snaps to half
cells, a radius to quarter cells; an outline that crosses itself is red.
Looked at every kind in top, side and isometric views in the real editor.

## Step 4: triggers

**Goal:** a trigger can have any area.

**Deliverables:** `Polygon` and `Spline`; several Box2D shapes per trigger
body; counting per pair; rebuild on a changed revision or scale.

**Tests** (`src/physics/tests/test_physics_manager.cpp`): enter and exit of a
concave polygon and a smooth one; no events between pieces; a body inside when
the shape grows over it or shrinks away; resizing a box during play; levels;
vertical scene; a crossing polygon gives no events and one warning.

**Status: done.**

## Step 5: navigation

**Goal:** cost and blocking zones can have any area.

**Deliverables:** `Polygon` and `Spline` on both; a blocking zone applied again
when its shape changes.

**Tests** (`src/navigation/tests/test_nav_manager.cpp`): the cells of a concave
polygon; a path around it and through a costly one; changing a blocking shape
during play; vertical scene.

**Status: done.**

## Step 6: paths

**Goal:** objects move along shapes without a script (section 3.4).

**Deliverables:** `path_follower_component`; `path_mover`, held by
`genie::context` with the game time and clock reset of its siblings;
`on_path_end`; the "Patrol" template; the gizmo's fixed first point, and the
path drawn from the anchor during play.

**Tests** (`src/scene/tests/test_path_mover.cpp`, explicit time steps):

- Each mode on open and closed shapes, both directions, several ends in one
  step, waits, `Face` and `Rotate`, time scale 0.
- The anchor: turned and scaled objects, a moving parent, `restart()`, a clone
  made during play, a save in the middle of a `PingPong`, Stop.
- Height kept in floor scenes, depth row in vertical ones.
- A body standing on a kinematic platform is carried; a dynamic body is left.

**Status: done.** The anchor and progress live in the component
(`clone_ptr()` leaves them out and gives a clone the distance its original
started with); `path_mover` keeps nothing per object. A save hook copies them
into two hidden fields, tagged with the object's id, for the time of the
capture. Found by the tests: an end missed by rounding wrapped round without
being reported, and the velocity given to a body that did not exist yet was
lost. Found in the demo: kinematic followers stepped per frame shook off their
load, so physics now calls the mover before each step. Closed ways show arrows too. In the editor the path is drawn while
paused and stopped; playing, the gizmo is off as for every shape.

## Step 7: demo and documents

**Goal:** confirmed on real output and documented.

**Deliverables:** a demo scene "Shapes": a concave trigger, a mud polygon, a
patrol, something running along a spline; the moving platform is in "Tilemap
ramps", since it needs a side view and gravity. The platformer's
`Saw` uses a follower instead of its own motion. `docs/shapes.md` with a row
in `README.md`; `docs/scripting.md` (methods, alias, `on_path_end`);
`docs/extensions.md`; `docs/demo_content.md`. The designs of spec 09, 11 and
17, this one, and `spec/INDEX.md`.

**Tests:** a screenshot test of the demo scene on both backends. Look at the
PNGs, not only at the assertions.

**Status: done.** `ShapesSceneShowsAreasAndMovesAlongWays` checks the scene on
both backends; the PNGs, and the handles in the editor, were looked at. The
platform shook its crate off at first: partly the frame rate (step 6), partly
missing `physics.units_per_meter`, without which bodies under a pixel game's
gravity sink into what they stand on, paths or not. The demo sets it now, and
`docs/shapes.md` says so. The saw's follower has `"playing"` off in the prefab,
so the levels' saws stand still as before. Added tests of earlier steps: a
polygon trigger on a level, a standing nav polygon, animated shape fields.

## Completion Criteria

- "Inside a box or circle" in the scene plane is written once.
- A concave trigger, a mud zone and a patrol are made by selecting an object
  and dragging, with no extra objects, typed numbers or scripts.
- A new component gets a shape, its gizmo and script methods with one call.
- Scenes saved before this project load, behave and perform as before.
- Linux tests pass. Record any of the `wasm`, MSYS2 and MSVC builds that were
  not verified.

**Result:** met on Linux: ctest without failures, all demo scenes and the
platformer's `tests/play.py` included. Not verified: the `wasm`, MSYS2 and MSVC
builds. The `projects/packages` submodule was not checked out, so its content
was not run.
