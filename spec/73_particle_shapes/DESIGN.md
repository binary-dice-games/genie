# 73_particle_shapes -- particle areas, preview, bursts and richer motion

Status: implemented (see [PLAN.md](PLAN.md)). Builds on
[../19_particles/DESIGN.md](../19_particles/DESIGN.md) (emitters, attractors,
force fields, the simulation) and [../74_shapes/DESIGN.md](../74_shapes/DESIGN.md)
(the shape primitive, its fields and its gizmo), whose first three steps are
implemented before this project. Project-wide decisions:
[../01_core_architecture/DESIGN.md](../01_core_architecture/DESIGN.md).

## 1. Purpose and scope

Every particle is born at its emitter's position, and a force field blows on
every particle of the scene: rain, fog or a magic circle need several emitters
or a script, and a fan or a vent cannot be made. Effects are also hard to
make: they run only in play mode, a burst needs a script to stop it in time,
and particles cannot grow, turn, fall or slow down.

This project adds:

- **shapes** for emitters, force fields and attractors (section 3);
- the **simulation plane** of side-view scenes, which shapes need (4);
- a **preview** in the editor (5);
- **bursts and one-shot effects** (6);
- **curves over a particle's life** instead of seconds (7);
- **size over life, rotation, gravity, drag** and how much the scene's forces
  count, per emitter (8).

Not in scope: shapes for `"bounds"`, and section 11.

## 2. Design goals

1. **Nothing changes by default.** A component that uses none of the new fields
   gives the same particles, from the same random sequence, as before. The
   exceptions are corrections, and named: side-view scenes (4), forces across
   layer spaces (3.2) and the spawn backlog (6).
2. **Shown where it is made.** Areas and directions are dragged, and the effect
   runs while it is edited.
3. **No script for common effects.**
4. **Repeatable:** the same emitter id and time steps give the same particles.
   A new random property draws a number only when its range is not a single
   value, which is what keeps old sequences.
5. **Still cheap:** unused properties cost no measurable time.

## 3. Shapes

The fields, their gizmo and Inspector group are those of
[../74_shapes/DESIGN.md](../74_shapes/DESIGN.md) sections 3.2 and 5.

### 3.1 Emitter

All kinds, `Point` by default. Added to them:

| Field | Type | Default | Meaning |
|---|---|---|---|
| `"emit_from"` | key: `Area`, `Edge` | `Area` | Anywhere inside or only on the outline. Kinds without an area always use the outline. |
| `"emit_direction"` | key: `Forward`, `Outward` | `Forward` | The object's local +X, or the shape's outward normal. |

- Inside an area, `Outward` is the normal at the nearest outline point; for a
  `Circle` the radius, and in its exact centre `Forward`. For a `Point` it is
  `Forward`.
- `"initial_direction_spread_degrees"` turns the direction as before. There is
  no "inward": a negative `"initial_speed"` gives it.
- Particles born outside `"bounds"`, where it is set, are lost at once; the field says so.

| Effect | Settings |
|---|---|
| Rain, snow | `Line` from left to right above the view, `Outward` |
| Ground fog, fireflies | `Box` or `Polygon`, speed near 0 |
| Magic circle | `Circle`, `Edge`, speed near 0 |
| Shockwave | `Circle`, `Edge`, `Outward`, one burst |
| Portal | `Circle`, `Edge`, `Outward`, negative speed |
| Burning rope, waterfall edge | `Spline` |

**Gizmo additions:** arrows for the direction, several for `Outward`; a handle
for the spread, like the angle handle of a spot light.

### 3.2 Force field

Kinds with an area, and `Global`, the default: everywhere, as today.

| Field | Type | Default | Meaning |
|---|---|---|---|
| `"falloff"` | float | 0 | Distance inside the edge over which the wind rises to full strength; 0 is a hard edge. |
| `"direction_space"` | key: `World`, `Local` | `World` | Whether `"direction"` turns with the object. |

- A particle at depth `d` gets wind and turbulence times `min(1, d / falloff)`.
  Areas add up, with each other and with global wind. Turbulence draws random
  numbers only inside.
- `Local` is for prefabs: a fan turned to the left has to blow left.
- **Spaces.** Areas and attractors act only on particles that share their
  space: one on a screen-space layer on that layer alone, one on a world layer
  on all world layers, ignoring parallax. Today an attractor in the world also
  pulls confetti in the HUD where the numbers happen to match. `Global` still
  acts everywhere.
- Levels and depth rows are ignored, as for attractors: particles have no such
  coordinate of their own.

**Gizmo additions:** an arrow whose tip sets the direction, and the line where
the falloff ends.

### 3.3 Attractor

All kinds; particles are pulled to the **nearest outline point**, which for
`Point` and `Line` is what happens today. A `Circle` gathers them into a ring,
a `Spline` into a stream.

- `"length"`, the old size of a `Line`, is used while `"points"` is empty: from
  the object along local +X. The first drag of the gizmo writes points. The
  field is hidden, not removed, so scenes load unchanged.
- **Gizmo additions:** the boundary of `"falloff_radius"`, with a handle.

## 4. The simulation plane

[../55_side_view/DESIGN.md](../55_side_view/DESIGN.md) says that particle
forces act in the physics plane. The code does not do so. In a vertical-plane
scene an upright emitter's particles move in height, but start at the object's
`(x, y)`, `y` being its depth row. In such scenes therefore:

- an attractor above an emitter counts as level with it, and one on another
  row as above or below it;
- `"collide_with_geometry"` asks the physics world about the wrong place;
- particles in the air rise and fall with an emitter that jumps.

Shapes would inherit this, so it is corrected first. An emitter is **upright**
when the scene's physics plane is vertical, its layer is not screen-space and
it is not flat on the ground. Pool, bounds, collision and forces of an upright
emitter use `plane_transform()` (spec 74 section 3.3), those of the others
`(x, y)`. Attractors and areas are placed in both planes once per tick, and
each emitter reads the one it needs.

The renderer draws an upright particle at the emitter's ground point plus its
offset from the emitter's **current** plane position. The view already raises
the emitter by its height, so particles stay where they are in the air. They
still follow it between depth rows.

In existing content this changes vertical scenes only: trails stay behind, and
`"bounds"` is `(x, -height)`. No emitter in the examples or the demo's
side-view scenes sets bounds or collision, and none has an attractor.

## 5. Preview in the editor

Particles are not simulated outside play mode, so effects are tuned blind.

- **While an object with an emitter is selected, its effect runs** in the Scene
  views, for the object and its descendants (an effect is often a root with
  several emitters). Deselecting removes the particles.
- Edits apply at once: new particles use the new values, and the curves and
  forces act on those in the air.
- The Inspector's emitter section has Restart and Pause, and the number of live
  particles. "Preview Particles" in the View menu, on by default and kept for the
  session like the other view toggles, turns it off.
- An effect that ends (section 6) starts again after one second.
- The scene's force fields and attractors act. Collision does not: no physics
  bodies exist outside play mode; the Inspector says so.
- **Preview changes nothing in the scene.** It writes no field, calls no
  script, publishes no event, destroys nothing and never marks the scene as
  modified. An emitter with `"playing"` off is previewed as if it were on.

`particle_manager::preview(scene, objects, dt)` advances only the emitters
given, in the same pools and by the same code as `tick()`, so the renderer
needs no change. Starting play, changing the scene or the selection drops the
pools. A paused game is not previewed.

## 6. Bursts and one-shot effects

| Field | Type | Default | Meaning |
|---|---|---|---|
| `"burst_count"` | vec2, min and max | (0, 0) | Particles born at once when a cycle starts. |
| `"duration"` | float | 0 | Length of a cycle in seconds, during which `"spawn_rate"` applies. |
| `"loop"` | bool | true | Start the next cycle at the end of one. |
| `"destroy_when_done"` | bool | false | Remove the object when it has ended and its last particle is gone. |

| `"loop"` | `"duration"` | Result |
|---|---|---|
| true | 0 | Emits without end, as today; a burst once at the start. |
| true | > 0 | A burst every `"duration"` seconds: a fountain that pulses. |
| false | 0 | One burst, nothing else: an explosion. |
| false | > 0 | A burst, then the rate for that time: a flash and its smoke. |

- A cycle starts when `"playing"` becomes true or the emitter appears playing.
  At the end of a one-shot the manager sets `"playing"` to false, so the
  existing "done" event follows when the last particle dies.
- Methods: `play()` starts a cycle anew, `stop(clear=False)` ends it and
  removes the particles if asked, `burst(count)` adds particles at once, also
  while not playing. They leave requests on the component, which the manager
  takes at its next tick, as bodies do with impulses.
- `"destroy_when_done"` removes the object with its children where the scripts'
  deferred destroys are applied. An object with several emitters goes when all
  of them are done. With networking, the host decides.
- **`"max_particles"` drops what does not fit,** also of a burst. Today the
  spawn accumulator keeps growing at the limit, although the field promises
  that spawns are dropped; the backlog comes out at once when the limit is
  raised or the emitter is started again. The whole part is now discarded.

An emitter with `"destroy_when_done"` keeps `"playing"` until its last particle is
gone, so one that is saved and loaded in between plays again and is removed
then, instead of staying for ever. One that never played is not removed.

The demo's `burst.py` and the platformer's dust and confetti stop emitters and
remove objects by hand; they become data.

## 7. Curves over a particle's life

Curve keys are in seconds, while `"life"` is a range. One fade-out cannot suit
both a 0.4 s and a 0.9 s particle, so some vanish while still visible.

| Field | Type | Default | Meaning |
|---|---|---|---|
| `"curve_time"` | key: `Seconds`, `Life` | `Seconds` | What the time of every curve of this emitter means: seconds since birth, or 0 at birth to 1 at death. |

- It applies to `"frame_curve"`, `"tint_curve"` and `"size_curve"` together.
- `Life` shows the curve editor from 0 to 1 instead of 0 to 5.
- Changing it in the Inspector rescales the keys by the longest life, as one
  undo step with the change, so the effect keeps its look. Scripts that set
  the field change only the field.
- New emitters made from the editor's template use `Life`. The class default
  stays `Seconds`, because scenes omit fields that have their default.

## 8. Look and motion

| Field | Type | Default | Meaning |
|---|---|---|---|
| `"size_curve"` | (time, factor) pairs | empty: 1 | Multiplies the sampled size; linear. Edited with the curve widget, 0 to 4. |
| `"rotation_degrees"` | vec2, min and max | (0, 0) | Angle at birth; clockwise on the screen, as the other angles. |
| `"spin_degrees"` | vec2, min and max | (0, 0) | Degrees per second. |
| `"align_to_velocity"` | bool | false | The image's +X points along the motion; the rotation is added, spin is ignored. |
| `"gravity"` | vec2 | (0, 0) | Acceleration in units per second squared; +y is down the screen. |
| `"drag"` | float | 0 | Share of the speed lost: `exp(-drag * dt)` per step, so it does not depend on the frame rate. |
| `"force_influence"` | float | 1 | Multiplies what force fields and attractors do to this emitter's particles; 0 ignores them. |

- Order in a step: gravity and forces change the velocity, drag reduces it,
  then the particle moves.
- **Why a gravity of its own,** when a global force field does the same: a field
  acts on every effect of the scene, so sparks cannot fall while smoke rises.
  In a top-down scene +y is south, so leave it at 0 there or use it as drift.
- The size used for collision and for the drawn bounds follows the curve; the
  bounds of a turned particle grow to its diagonal.
- Turning happens in the plane the particle is drawn in: in the ground for flat
  emitters, in the upright image otherwise. An aligned particle uses its motion
  **as projected by the view**, so rain falls along its streaks in perspective
  and isometric views too.
- A normal map is not turned with the particle: vertices only carry its axis
  signs. It is invisible on small particles, and the docs say so.
- A still particle under `"align_to_velocity"` keeps its last angle.

**Memory and cost:** a live particle gains its drawn size, its angle, its spin
and its heading, the last motion of an aligned particle, which it keeps when it
stops. Everything else is read from the emitter once per tick.

The curve widget adds a key by a double-click and removes one by Alt and click:
a new `"size_curve"` is empty, and without keys there was nothing to drag.

## 9. Data flow

`particle_manager`, per scene and tick, or per preview step:

1. Gather force fields and attractors: both planes, inverse transforms, space.
2. Per emitter: take requests; advance the cycle; spawn from the shape.
3. Per particle: age, forces by weight and influence, gravity, drag, move,
   collide, bounds, curves, angle.
4. Done: event, and removal if asked. Not in a preview.

New files: `src/particle/emitter_cycle.hpp` (the cycle as a pure state machine),
`docs/particles.md`. Changed: `src/particle`, `src/render/particle_quads.cpp`,
`src/imgui/viewport_common.cpp`, `src/imgui/scene_geometry.cpp`, the gizmo
additions beside `src/imgui/shape_gizmo.*`, `src/server/session_tick.cpp`,
`src/editor` (Inspector, View menu, templates), the demo and platformer.

## 10. Public API and alternatives

The fields above and `play()`, `stop()`, `burst()` on the emitter.
`particle_draw_info` gains the angle and is in the emitter's plane.

- **A separate one-shot component** for bursts: more to attach for the most
  common effect.
- **Several timed bursts per cycle:** no use found that `"duration"` with
  `"loop"`, or two emitters, does not cover.
- **Time mode per curve:** three choices that nobody would mix.
- **Preview by a button only:** every edit would begin with the same click.
- **Preview of every emitter in the scene:** hides what is being edited and
  costs as much as the game.

## 11. Further improvements, not planned here

**Defects of today's code**

- **P1. Collision is not with the surface.** `query_static_overlap()` tests
  bounding boxes and bounces particles away from the body's *centre*, which is
  wrong for long floors and walls. It also hits trigger sensors and the bodies
  of every level, and fast particles pass through thin walls.
  `physics_manager::circle_cast()` gives the surface normal, skips sensors,
  takes a level and covers the whole step; its cost has to be measured.
- **P2. Turbulence depends on the frame rate.** Each tick adds an independent
  random acceleration times `dt`, so it weakens as the rate rises. A smooth
  noise field over position and time corrects it, and smoke would curl instead
  of tremble.
- **P3. Fast emitters leave clumps.** All particles of a tick are born in one
  place. Spreading them along the emitter's way gives even trails.

**Features**

- Additive blending for glow and fire; a second pipeline on both backends
  ([../28_unified_deferred_rendering/DESIGN.md](../28_unified_deferred_rendering/DESIGN.md)
  section 9).
- Local space: particles and `"bounds"` that move with their object.
- Prewarm: rain that already falls when the scene opens.
- Stretching by speed, non-square particles, sorting per particle, trails,
  particles born where others die, particles that give light.
