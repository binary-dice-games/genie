# 74_shapes -- one shape primitive for areas and paths

Status: implemented (see [PLAN.md](PLAN.md)). Builds on
[../11_physics/DESIGN.md](../11_physics/DESIGN.md) (triggers, colliders),
[../17_navigation/DESIGN.md](../17_navigation/DESIGN.md) (cost and blocking
zones), [../55_side_view/DESIGN.md](../55_side_view/DESIGN.md) section 3.4 (the
vertical physics plane) and [../21_editor_ux/DESIGN.md](../21_editor_ux/DESIGN.md)
(gizmos). [../73_particle_shapes/DESIGN.md](../73_particle_shapes/DESIGN.md)
uses it and is implemented after steps 1 to 3 of its plan. Project-wide
decisions: [../01_core_architecture/DESIGN.md](../01_core_architecture/DESIGN.md).

## 1. Purpose and scope

Where particles are born, where a trigger fires, where mud slows a path and
the way an enemy walks are all shapes. Today each component brings its own:
Trigger, Rigidbody, Nav Blocking and Nav Terrain each register `"shape"`,
`"width"`, `"height"` and `"radius"`; the particle attractor has `"Point"` and
`"Line"`; "is this point inside" is written once in physics' helpers, again in
navigation and again in the overlay. None can be a polygon, none can be
dragged in the viewport, and there are no paths: the demo's patrol and the
platformer's saw compute theirs in Python.

This project adds:

- **`shape2d`**, a pure geometry value (section 3.1);
- **shape fields**, the one way a component has a shape: a group of fields it
  registers with one call and reads with another (3.2);
- **one gizmo** for all of them, used like a light's: select the object, drag
  the handles (section 5);
- polygons and smooth outlines for Trigger, Nav Blocking and Nav Terrain;
- **`PathFollowerComponent`**, which moves its object along a shape (3.4).

**A shape is a value inside the component that uses it.** It is not an object,
not a component of its own, and nothing refers to it from elsewhere, so the
scene hierarchy stays as it is.

Not in scope: polygons for rigid bodies (a body tracks exactly one Box2D
shape; its box and circle do get the gizmo), tile collision, cull volumes
(boxes in 3D), lights and viewers (cones), UI rectangles, shapes with holes,
and paths that change height in floor-plane scenes.

New files: `src/math/polygon.*`, `src/math/shape2d.*`,
`src/scene/shape_fields.*`, `src/scene/path_follower_component.*`,
`src/scene/path_mover.*`, `src/imgui/shape_gizmo.*`, `docs/shapes.md`.

## 2. Design goals

1. **Written once.** One registration, one reader, one "is it inside", one
   outline, one gizmo. The existing copies go away.
2. **Configured by dragging.** Typing numbers is the exception.
3. **One call for a new user.** A component, also one of a C++ extension, gets
   a shape with its gizmo, Inspector rows and script methods by registering it.
4. **Existing content is untouched.** The field names are those that exist, so
   scenes, prefabs, animations and scripts keep working unconverted.
5. **Pure at the core.** The geometry knows no bison, scene or plane.

## 3. Key abstractions

### 3.1 `shape2d`

A value in the object's local space.

| Kind | Defined by | Inside | Outline |
|---|---|---|---|
| `Point` | offset | no | a point |
| `Box` | offset, width, height | yes | closed |
| `Circle` | offset, radius | yes | closed |
| `Line` | 2 or more points, straight between them | no | open |
| `Polygon` | 3 or more points, straight between them | yes | closed |
| `Spline` | 2 or more points, smooth through them; `closed` | when closed | either |

A patrol round with straight legs is the outline of a `Polygon`; a race track
is a closed `Spline`.

| Operation | Answer |
|---|---|
| `has_area()`, `bounds()` | |
| `contains(p)` | Inside or on the edge; false without an area. |
| `depth(p)` | How far inside the edge, 0 outside: for soft edges. |
| `length()` | Of the outline, perimeter or path. |
| `point_at(distance)` | Point, direction of travel and outward normal there. Clamped at open ends, wrapped when closed. |
| `closest(p)` | The nearest outline point, likewise, with its distance along. |
| `sample_area(u, v)`, `sample_edge(u)` | The point for random numbers in [0, 1), even by area or by length. |
| `outline()` | Points to draw. |
| `convex_pieces()` | At most 8 corners each, as Box2D takes them. |

- **Splines are centripetal Catmull-Rom.** The curve passes through the points
  the author places, needs no tangent handles, and makes no loops between close
  points. Bezier curves could be added as a kind without changing any user.
- A spline is flattened once into short straight pieces (at most 0.25 units
  off) with running lengths; all operations then work on polylines, and moving
  by distance has an even speed. Box and circle answer in closed form.
- **Outward** is away from the area. For an open outline it is the right-hand
  side as drawn: down, for a line drawn from left to right.
- Negative sizes count as 0, and a size of 0 contains nothing. A polygon that
  crosses itself uses the even-odd rule but has no convex pieces, so physics
  gives it no area and the editor draws it red.
- Random numbers are passed in, so each caller keeps its own generator and
  repeatability.
- Triangulation, even-odd tests and point-to-segment distance exist in
  `src/sketch` and `src/render/occlusion_map.hpp`. They move to
  `src/math/polygon.*` and are shared. A sketch shape stays its own type: it is
  a drawing, with style and world coordinates.

### 3.2 Shape fields

`register_shape_fields(proto, options)` adds to a component class:

| Field | Type | For |
|---|---|---|
| `"shape"` | key | The kind. |
| `"offset"` | vec2 | `Point`, `Box`, `Circle`: the centre. |
| `"width"`, `"height"` | float | `Box`: full extents. |
| `"radius"` | float | `Circle`. |
| `"points"` | floats, (x, y) pairs, at most 256 | `Line`, `Polygon`, `Spline`. |
| `"closed"` | bool | `Spline`. |

The options say which kinds the component offers, extra values of `"shape"`
that are not shapes (a force field's `Global`, a body's `Sprite`), the default
kind and sizes, and the Inspector category. Only the fields of offered kinds
are registered. The class is marked with a `ShapeFields` attribute; gizmo and
Inspector find users by it, never by class name.

A component with a shape derives from `shaped_component`. Its `shape()` returns
the `const shape2d&`, rebuilt when a field differs from the last call, and
`shape_revision()` changes with it, so physics and navigation rebuild only
then. `shape_transform()` says where the shape is; it is virtual for the path
follower's anchor (3.4).

| Component | Kinds | Default | The shape is |
|---|---|---|---|
| Trigger | `Box`, `Circle`, `Polygon`, `Spline` | `Box` | the sensor's area |
| Nav Blocking, Nav Terrain | `Box`, `Circle`, `Polygon`, `Spline` | `Box` | the cells covered |
| Rigidbody | `Box`, `Circle` (and `Sprite`) | `Box` | the collider |
| Path Follower | all but `Point` | `Line` | the way |
| Particle Emitter (73) | all | `Point` | where particles are born |
| Particle Force Field (73) | with an area (and `Global`) | `Global` | where the wind blows |
| Particle Attractor (73) | all | `Point` | what pulls: its nearest outline point |

Where an area is needed, `Spline` is always closed and has no `"closed"`.

**Why a group of plain fields, not one nested value.** Plain fields already
animate, replicate, save, and can be written by scripts and MCP. Triggers and
colliders already have them under these names, so nothing is migrated. A
nested value would need support in each of those systems. The cost is that a
component has one shape; none of the planned users needs two.

**Script methods** are registered with the fields, on every user, in world
coordinates as `pose.position` has them: `shape_contains(position)`,
`shape_closest(position)`, `shape_distance(position)` (how far along the
nearest outline point is), `shape_length()`, `shape_point(distance)`,
`shape_direction(distance)`, `shape_sample(u, v)`. Distances and lengths are
before the object's scale.

```python
if self.object.trigger.shape_contains(hero.pose.position): ...
spot = self.object.trigger.shape_sample(random.random(), random.random())
```

### 3.3 Where a shape is

A shape moves, turns and scales with its object. In a vertical-plane scene it
stands upright, as colliders do:

```
plane_transform(object, upright) = object.world_transform(),
    with ty = -height_of(object) when upright
```

`upright` is true in a vertical-plane scene, except on screen-space layers. The
function is `physics_manager.cpp`'s private one, moved beside `height_of()`;
physics itself stands colliders upright on every layer of such a scene, as
before.
Questions are answered in local space through the inverse transform, so turned
and scaled shapes need no code of their own; an object scaled to 0 has no area.
Under a non-uniform scale a circle is an ellipse, except in physics, which
keeps its circle of the larger axis.

### 3.4 `PathFollowerComponent`

Moves its object along its shape: patrols, moving platforms, saws, camera
rails. Script alias `path`.

| Field | Type | Default | Meaning |
|---|---|---|---|
| shape fields | | `Line` from (0, 0) to (64, 0) | The way, relative to where the object starts. |
| `"speed"` | float | 50 | Units per second; negative goes backwards. |
| `"mode"` | key: `Once`, `Loop`, `PingPong` | `PingPong` | At the end: stop, start over, or turn round. A closed outline has no end under `Loop`. |
| `"wait"` | float | 0 | Seconds to stand still at each point of a `Line` or `Polygon`, and at each end. |
| `"turn"` | key: `None`, `Face`, `Rotate` | `None` | `Face` sets the pose's `"facing"`, `Rotate` its rotation, by the direction of travel. |
| `"distance"` | float | 0 | Where it is along the way. Advances; may be set. |
| `"playing"` | bool | true | |

- **The way is anchored where the object starts.** In the editor the object
  stands still and its path is drawn from it. When play begins, the object's
  pose relative to its parent is kept as the anchor, and the path no longer
  moves with the object it moves. It still moves with the parent, so an enemy
  can patrol on a moving platform. `restart()` takes a new anchor.
- The anchor and the state of waiting and turning round are runtime state:
  written to save games, never to scenes, and not copied by a clone, which
  anchors where it is spawned and has the `"distance"` its original began with.
- The first point of a `Line` or open `Spline` is the object itself and has no
  handle: moving the object moves the path. Other shapes start at the outline
  point given by `"distance"`.
- It sets x and y and keeps the height; in a vertical-plane scene x and the
  height, keeping the depth row.
- `path_mover` advances all followers after scripts and before animation and
  physics, on the scaled game clock. An object with a `Kinematic` body is moved
  by velocity, so that what stands on a platform is carried along. It advances
  with physics' own steps (`physics_manager::set_before_step()`): moved per
  frame, it drifted from its path whenever frames were uneven, and correcting
  that shook off its load. `Dynamic`
  bodies are not moved and log one warning: physics owns them. A body keeps
  its rotation, so `Rotate` does nothing for a `Kinematic` one. The speed is
  that in the scene, also on a scaled object. Objects another machine owns are
  left alone.
- At an end, `on_path_end()` is called on the object's scripts.
- Walkers that obey gravity leave `"playing"` off and steer themselves by
  `shape_closest()` and `shape_direction()`, which use the same anchor.

## 4. Data flow

1. The gizmo, Inspector, scripts or an animation write shape fields.
2. `path_mover` moves followers.
3. Each user reads its shape through its cache:
   - **Physics:** a trigger is one sensor body with a Box2D shape per convex
     piece. Enter and exit are counted per pair of objects, so passing from
     one piece to the next is neither. A changed revision rebuilds it; today a
     trigger resized during play keeps its old size, which this corrects.
   - **Navigation:** the cells whose centre is inside, as today. A cost zone is
     read at bake time, a blocking one again whenever it changes.
   - **Overlay:** the same outlines.

These replace `trigger_collider()`, `local_shape()`, `shape_world_aabb()`,
`point_in_shape_local()` and the overlay's `shape_points()`.
`rigidbody_collider()` stays for `Sprite`, whose collider comes from the image,
and takes the other kinds from the cache.

## 5. Editor

### 5.1 The gizmo

Selecting an object shows its shape with handles, in every Scene view, outside
play mode. There is no tool to choose and no window to open, as with lights.

| Kind | Handles |
|---|---|
| `Box` | Sides and corners: the opposite side stays. Alt: about the centre. |
| `Circle` | One on the edge: the radius. |
| `Point`, `Box`, `Circle` | One in the centre, where not hidden under the object's own: the offset. |
| `Line`, `Polygon`, `Spline` | One per point. A smaller one in the middle of each section adds a point when dragged. Alt+click removes a point. Arrows show the direction of a path. |

- Ctrl or the grid toggle snaps to half cells, a radius to quarter cells. One
  drag is one undo step; Escape cancels it.
- An outline that crosses itself is drawn red.
- The object's move gizmo wins where handles overlap it.
- **Several shapes on one object** (a collider, a trigger, an emitter): all
  outlines are drawn, each in its component's colour, and one of them has
  handles. Clicking another outline, or a field of its component in the
  Inspector, makes that one active. Handles of all at once would lie on top of
  each other, since most shapes of an object have similar sizes.
- Hiding a component's icons (the Scene bar's "Icons" menu) hides its shapes,
  as it does for lights. Rigidbody has the category "Colliders" for this,
  without an icon of its own.
- A component can add handles of its own, such as an emitter's spread
  (spec 73).

`shape_gizmo.*` holds the geometry as pure functions, like `light_gizmo.hpp`:
the handles of a `shape2d`, and the `shape2d` after a drag. It writes the
result through the shape fields, the same for every component. Drawing goes
through `physics_plane_view`, moved out of `scene_overlays.cpp`, so shapes lie
or stand in each view as colliders do.

### 5.2 Inspector

- One group "Shape": the kind, then only the numbers of that kind. Points show
  their count and a reset button, not coordinates.
- **Changing the kind keeps the size:** a box becomes the circle or the four
  corners that fit it, and so on, so the handles are where the eye is.
- "Copy Shape" and "Paste Shape" in the group's menu, between any two
  components: this is how a lava pool's trigger, nav terrain and sparks get the
  same outline. An unsupported kind is converted or refused.

### 5.3 Templates

"Trigger Volume" stays as it is. New: "Patrol" (a pose and a follower).

## 6. Public API

The field group and its methods on all users, `PathFollowerComponent`, the
callback `on_path_end`; for C++ extensions `shape2d`, `register_shape_fields()`
and `shaped_component`. MCP needs nothing new.

## 7. Alternatives considered

- **A `ShapeComponent` that others refer to.** One polygon could serve several
  users, but each path or area becomes another object or component to create,
  name and keep connected. Copy and paste covers the sharing at no such cost.
- **Shapes as assets.** The same, further away from the scene.
- **Handles only in an "edit shape" mode**, as some engines do. Needed when
  all shapes show handles at once; with one active shape it is a needless step.
- **Paths as world coordinates.** No anchor needed, but a prefab would walk to
  where it was made, and moving an enemy would leave its path behind.

## 8. Later work

- Polygon colliders for static and kinematic bodies.
- Shapes as script parameters (`Param` with a shape and the same gizmo): spawn
  areas and the like without a trigger.
- Camera limits and audio areas; Bezier splines; holes; "take the shape from
  this sketch"; easing and events per point for followers.
