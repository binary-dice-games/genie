# Shapes and paths

Where a trigger fires, where mud slows a path, where particles are born and
the way a guard walks are all shapes. A shape is a group of fields **inside
the component that uses it**, not an object of its own: select the object and
drag its handles. Design: [spec/74_shapes](../spec/74_shapes/DESIGN.md).

| Component | Kinds | The shape is |
|---|---|---|
| Trigger | Box, Circle, Polygon, Spline | where it notices others |
| Nav Blocking, Nav Terrain | Box, Circle, Polygon, Spline | the cells it covers |
| Rigidbody | Box, Circle, Sprite | the collider |
| Path Follower | all but Point | the way |
| Particle Emitter, Attractor | all | where particles are born; what pulls them |
| Particle Force Field | Global, or one with an area | where the wind blows |

- **Box, Circle** have a size, and with **Point** an *Offset* from the object.
- **Line** is open with straight sections, **Polygon** is closed with straight
  sides, **Spline** is smooth through its points and may be closed. Up to 256
  points. Where an area is needed a Spline is always closed.
- A shape moves, turns and scales with its object. In a scene with a vertical
  physics plane it stands upright.

## Handles

Select the object. No tool is needed.

| To | Do |
|---|---|
| Resize a box | Drag a side or a corner; the opposite one stays. Alt: about the centre. |
| Resize a circle | Drag the handle on its edge. |
| Move the shape off its object | Drag the handle in its centre. |
| Move a point | Drag it. |
| Add a point | Drag the small handle in the middle of a section. |
| Remove a point | Alt+click it. |
| Snap to half cells | Hold Ctrl, or switch the grid's snapping on. |
| Cancel | Escape while dragging. |

A drag is one undo step. Arrows show the direction of a path. An outline that
crosses itself is red: physics gives it no area.

An object with several shapes, such as a collider and a trigger, shows all
outlines, each in its component's colour, and handles on one. Click another
outline, or a field of its component in the Inspector, to change which. The
Scene bar's *Icons* menu hides shapes together with their component's icons.

**In the Inspector,** the group *Shape* shows the numbers of the chosen kind
only. Changing the kind keeps the size and place. Its menu has *Copy Shape* and
*Paste Shape*, which also work between components: give a lava pool's trigger,
its Nav Terrain and its sparks the same outline this way.

## Paths

*Create > Gameplay > Patrol* makes an object with a **Path Follower**, which
moves the object along its shape: patrols, moving platforms, saws, camera
rails.

| Field | Meaning |
|---|---|
| Speed | Units per second; negative goes backwards. |
| Mode | At the end: `Once` stops, `Loop` starts over, `PingPong` turns round. A closed shape has no end under `Loop`. |
| Wait | Seconds to stand still at each end, and at each point of a Line or Polygon. |
| Turn | `Face` sets the pose's *Facing* ([directional sprites](perspective.md#directional-sprites)), `Rotate` its rotation. |
| Distance | Where it is along the way; also where it starts. |
| Playing | Whether it moves. |

- The way begins where the object stands when play begins, and stays there. It
  moves with the object's parent, so a guard can patrol on a moving platform.
  A spawned copy has its way where it is spawned.
- **Moving platform:** a `Kinematic` Rigidbody, whose *Friction* carries what
  stands on it. A game in pixels also needs
  [`physics.units_per_meter`](scripting.md#physics-in-pixels), or things sink
  into the platform. A Kinematic body keeps its rotation.
- A `Dynamic` body is not moved (the log says so): physics owns it. Let a walker
  that obeys gravity steer itself instead, with *Playing* off, by
  `shape_closest()` and `shape_direction()`.

## In scripts

Every component with a shape has these methods. Positions are those of
`pose.position`; distances and lengths are along the outline, before the
object's scale.

| Method | Answer |
|---|---|
| `shape_contains(position)` | Whether it is inside. |
| `shape_closest(position)` | The nearest point of the outline. |
| `shape_distance(position)` | How far along the outline that point is. |
| `shape_length()` | Length of the outline. |
| `shape_point(distance)`, `shape_direction(distance)` | The place there, and the direction of travel. |
| `shape_sample(u, v)` | A point for two random numbers from 0 to 1, even over the area. |

```python
spot = self.object.trigger.shape_sample(random.random(), random.random())
self.object.trigger.radius = 40.0          # the trigger follows at once

def on_path_end(self):                     # the follower reached an end
    self.object.path.speed = 80.0
```

`self.object.path` is the Path Follower; its `restart()` begins a new way from
where the object is now.

## In C++ extensions

Derive the component from `shaped_component` and make one call where it is
registered; gizmo, Inspector rows and script methods come with it:

```cpp
register_shape_fields(*proto, {.kinds = {shape_kind::box, shape_kind::polygon}, .width = 64.0f, .height = 64.0f,
                                  .area = true, .category = "Shape", .color = 0x66CCFF});
...
if (shape().contains(to_shape(pose->position()))) { ... }
```

See `src/scene/shape_fields.hpp` and `src/math/shape2d.hpp`.

The demo's *Shapes* scene shows a concave trigger, a mud polygon, a patrol and
a spline loop; its *Tilemap ramps* scene a moving platform.
