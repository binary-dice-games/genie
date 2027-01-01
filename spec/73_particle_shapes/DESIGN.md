# 73_particle_shapes -- areas that emit particles and areas of wind

Status: planned (see [PLAN.md](PLAN.md)). Builds on
[../19_particles/DESIGN.md](../19_particles/DESIGN.md) (emitters, attractors,
force fields, the simulation), [../55_side_view/DESIGN.md](../55_side_view/DESIGN.md)
section 3.4 (the vertical physics plane) and
[../21_editor_ux/DESIGN.md](../21_editor_ux/DESIGN.md) (gizmos). Project-wide
decisions: [../01_core_architecture/DESIGN.md](../01_core_architecture/DESIGN.md).

## 1. Purpose and scope

Today every particle is born at its emitter's world position, and a force
field blows on every particle of the scene. Rain, snow, ground fog, a burning
wall or a magic circle need several emitters or a script that moves one; a
fan, a vent or a windy corridor cannot be made at all.

This project adds:

- a **shape** to `ParticleEmitterComponent`: where particles are born, and
  optionally which way they leave (section 3.2);
- a **shape** to `ParticleForceFieldComponent`: where the wind blows
  (section 3.3);
- one **simulation plane** rule, so that both work in side-view scenes
  (section 3.4);
- **outlines and handles** in the Scene view for emitters, force fields and
  attractors, which have none today (section 5).

Not in scope: more attractor shapes (`Point` and `Line` cover the known uses),
polygons, sprite-shaped emission, shapes for `"bounds"`, and everything in
section 8.

New files: `src/particle/particle_shape.*`, `src/particle/particle_plane.*`,
`src/imgui/particle_gizmo.*`, `docs/particles.md`. Changed: `src/particle`
(the manager, emitter and force field), `src/render/particle_quads.cpp`,
`src/imgui` (`viewport_common`, `scene_geometry`, `scene_gizmos`,
`viewport_interact`), `src/physics/physics_manager.cpp`, the demo project.

## 2. Design goals

1. **Nothing changes by default.** An emitter without a shape and a force
   field without one give the same particles, from the same random sequence,
   as before. Only the side-view fix of section 3.4 changes existing output.
2. **One meaning of a shape.** Emission, wind and the outline drawn for them
   use the same code, so what the editor shows is what happens.
3. **A shape belongs to its object:** it moves, turns and scales with it, as
   colliders do.
4. **Few fields.** Two sizes and one or two choices per component.
5. **Cheap.** A particle outside a wind area costs one transform and a compare.

## 3. Key abstractions

### 3.1 `particle_shape`

A plain value without bison, unit-tested alone, in the object's local space
and centred on its origin.

| Shape | Size from | Used by |
|---|---|---|
| `Point` | none | emitter |
| `Line` | `shape_size.y`: length, along local Y | emitter |
| `Box` | `shape_size`: full width (local X) and height (local Y) | both |
| `Circle` | `shape_radius` | both |

Operations:

- `sample(rng, edge)`: a random local point and the outward direction there.
  - Area: uniform **by area** (for a circle the radius is `R * sqrt(u)`, or
    particles would crowd the centre). Edge: uniform along the perimeter.
  - `Point` takes **no** random numbers; this is what keeps existing emitters'
    sequences (goal 1).
- `weight(local, falloff)`: how strongly an area acts at a point, 0 to 1. With
  `d` the distance from the centre relative to the edge (circle: `|p| / R`;
  box: `max(|x| / hw, |y| / hh)`), it is 0 for `d > 1`, else 1 without falloff
  and `min(1, (1 - d) / falloff)` with one.
- `outline()`: the points the editor draws.

Negative sizes count as 0. A size of 0 emits from the centre, or from a line
for a box with one side 0; as a wind area it contains nothing, and neither
does one whose object is scaled to 0.

**Why `Line` lies across the emission direction.** Particles leave along local
+X, so a line along +X (as an attractor's `Line` is) would send them all down
the line itself. Across it, `Line` turned by 90 degrees is a ceiling of rain.
It is centred, where an attractor's starts at the object, because an emitter
has no "start".

**Why no sprite-like names** (`width`, `height`, `radius`, as on a Trigger).
The emitter already has `"size"`, the particles' own. The `shape_` prefix says
which one is meant, in the Inspector and in scripts.

### 3.2 `ParticleEmitterComponent`

New fields, category "Shape":

| Field | Type | Default | Meaning |
|---|---|---|---|
| `"shape"` | key: `Point`, `Line`, `Box`, `Circle` | `Point` | Where particles are born. |
| `"shape_size"` | vec2 | (64, 64) | Full width and height of a `Box`; the height is a `Line`'s length. |
| `"shape_radius"` | float | 32 | Radius of a `Circle`. |
| `"emit_from"` | key: `Area`, `Edge` | `Area` | Anywhere inside, or only on the outline. |
| `"emit_direction"` | key: `Forward`, `Outward` | `Forward` | Local +X, or away from the shape. |

- The position is `plane_transform(object)` (section 3.4) applied to the local
  sample. Under a non-uniform scale a circle is an ellipse; its area stays
  uniform, its edge only nearly so, which is accepted.
- `Outward` is the radius for a `Circle` and the normal of the nearest side
  for a `Box`. For `Point` and `Line`, and at the exact centre of a circle, it
  is `Forward`.
- `"initial_direction_spread_degrees"` turns the chosen direction as before.
  There is no `Inward`: a negative `"initial_speed"` already gives it
  (particles gathering into a portal).
- `"bounds"` is unchanged: a shape reaching outside them loses the particles
  born there. The field's description says so.

| Effect | Settings |
|---|---|
| Rain, snow | `Line` above the view, turned to face down |
| Ground fog, fireflies, dust in a room | `Box`, speed near 0 |
| Burning wall or floor | `Box` or `Line`, `Forward` turned up |
| Magic circle, shield | `Circle`, `Edge`, speed near 0 |
| Shockwave | `Circle`, `Edge`, `Outward` |
| Portal | `Circle`, `Edge`, `Outward`, negative speed |

### 3.3 `ParticleForceFieldComponent`

| Field | Type | Default | Meaning |
|---|---|---|---|
| `"shape"` | key: `Global`, `Box`, `Circle` | `Global` | Where the wind blows; `Global` is everywhere, as today. |
| `"shape_size"` | vec2 | (128, 128) | Full width and height of a `Box`. |
| `"shape_radius"` | float | 64 | Radius of a `Circle`. |
| `"falloff"` | float, 0 to 1 | 0 | Share of the shape, from its edge inwards, over which the wind fades in. |
| `"direction_space"` | key: `World`, `Local` | `World` | Whether `"direction"` turns with the object. |

- Both the wind and its turbulence are multiplied by `weight()`. Areas add up,
  with each other and with global wind.
- Turbulence draws random numbers only where the weight is above 0. For
  `Global` that is always, as before.
- `Local` exists for prefabs: a fan placed facing left has to blow left.
  `World` stays the default because existing scenes rely on it.
- **Spaces.** A shape is compared only with particles that share its space:
  one on a screen-space layer acts on that layer alone, one on a world layer
  on every world layer, ignoring parallax. Attractors get the same rule; today
  one in the world also pulls confetti in the HUD wherever the numbers happen
  to match. `Global` keeps acting everywhere.
- Levels (floor scenes) and depth rows (side-view scenes) are ignored, as for
  attractors: particles have no such coordinate of their own.

Whether a particle is inside is asked per particle and tick, with the field's
inverse transform computed once per tick.

### 3.4 The simulation plane

[../55_side_view/DESIGN.md](../55_side_view/DESIGN.md) says that particle
forces act in the physics plane. The code does not do so. In a vertical-plane
scene an upright emitter's particles move in height, but the pool starts at
the object's `(x, y)`, `y` being its depth row. As a result, in such scenes:

- an attractor above or below an emitter is measured as if it were level with
  it, and one on another row as if it were above or below;
- `"collide_with_geometry"` asks the physics world about the wrong place;
- particles already in the air rise and fall with an emitter that jumps.

Shapes would inherit all of this, so it is fixed first. One function decides
where a particle component stands:

```
upright_plane(scene, layer, emitter) =
    scene.vertical_physics() && !layer.screen_space() && !emitter.flat_on_ground()

plane_transform(object, upright) = object.world_transform(),
    with ty = -height_of(object) when upright
```

- The pool, `"bounds"`, attractors, wind areas and collision of an emitter all
  use **its** plane. Attractors and wind areas are placed in both planes once
  per tick, and each emitter reads the one it needs.
- The renderer draws an upright particle at the emitter's ground point plus
  its offset from the emitter's **current** plane position. The view already
  raises the emitter by its current height, so particles stay where they were
  in the air. They still follow the emitter between depth rows.
- `physics_manager.cpp` has a private `plane_transform()` with the same rule;
  both use the shared one.
- Floor-plane scenes, flat emitters and screen-space layers do not change.

**What changes in existing content:** in vertical scenes, trails stay behind
in the air, attractors and collision work by height, and `"bounds"` is
`(x, -height)` for upright emitters. None of the emitters in `examples/` or the
demo's side-view scenes sets bounds, attractors or collision.

## 4. Data flow

`particle_manager::step_scene()`, per scene and tick:

1. Gather attractors and force fields: placement in both planes, inverse
   transform for shaped fields, whether the layer is screen-space.
2. Per emitter: choose its plane, drop the forces of the other space, read the
   shape once, spawn (sample, transform, direction, spread), then advance as
   today with `weight()` on each wind.

Nothing new is stored per particle, and the components still hold no live
state. Cloning, prefabs, saving, replication, undo, MCP and scripts
(`self.object.particles.shape = 'Circle'`) work through the registered fields.

## 5. Editor

For **selected** objects, in every Scene view:

- **Emitter:** the shape's outline (a dot for `Point`) and an arrow for the
  direction: one from the centre for `Forward`, several from the edge for
  `Outward`, with the spread as two thin lines.
- **Force field:** the outline, a thinner one where the falloff ends, and an
  arrow with the wind's direction. `Global` shows the arrow only.
- **Attractor:** the point or line, and the boundary of `"falloff_radius"`
  around it.

Handles on the sides of a `Box`, the ends of a `Line` and the edge of a
`Circle` change the size symmetrically about the centre. They snap as the
other gizmos do, and a drag is one undo step. The attractor gets one for its
radius and one for its length.

The geometry is in `particle_gizmo.*` as pure functions, like
`light_gizmo.hpp`, and uses `particle_shape::outline()`. Shapes are drawn in
the plane they act in: standing in side-view scenes, on the ground otherwise.

**Why selection only:** the sizes are often as large as the view (rain), and a
scene with ten of them would be unreadable. The viewport icons already show
where the others are.

## 6. Public API

Only the fields above. `particle_draw_info::world_position` and
`live_bounds()` are now in the emitter's plane, which their comments state and
only the renderer reads.

## 7. Alternatives considered

- **A separate `ParticleShapeComponent` shared by all three.** Reusable, but
  it adds a component to every effect, and an object with an emitter and a
  force field could not give them different areas.
- **Taking the shape from a `TriggerComponent` on the object.** No new fields,
  but it creates a physics sensor for every rain cloud.
- **A thickness from 0 (edge) to 1 (area)** instead of `"emit_from"`. It also
  gives rings, but has no even distribution for a box that agrees at both
  ends, and no effect was found that needs it.
- **A conditional default (`Global` only without a pose).** Saves a field and
  is impossible to guess.

## 8. Further improvements, not planned here

Found while designing this; each needs its own decision. The first group are
defects of today's code.

**Defects**

- **P1. Collision is not with the surface.** `query_static_overlap()` tests
  bounding boxes and bounces particles away from the body's *centre*, which is
  wrong for long floors and walls. It also hits trigger sensors and the bodies
  of every level, and fast particles pass through thin walls.
  `physics_manager::circle_cast()` already gives the surface normal, skips
  sensors, takes a level and covers the whole step; its cost per particle has
  to be measured.
- **P2. Spawns are saved up.** At `"max_particles"` the spawn accumulator
  keeps growing, although the field promises that spawns are dropped. Raising
  the limit then releases the whole backlog at once, and an emitter that was
  stopped and started again begins with a burst.
- **P3. Turbulence depends on the frame rate.** Each tick adds an independent
  random acceleration times `dt`, so it weakens as the frame rate rises. A
  smooth noise field over position and time fixes it and looks better: smoke
  curls instead of trembling.
- **P4. Fast emitters leave clumps.** All particles of a tick are born at the
  emitter's position in that tick. Spreading them along its path, each with
  its own age, gives even trails.

**Features, by expected value**

- **F1. Preview in the editor.** Outside play mode particles are not
  simulated, so an effect is tuned by guessing. Play, restart and stop for the
  selected emitter would help every author.
- **F2. Bursts and one-shots:** `"burst_count"`, `"duration"`, `"loop"` and a
  `burst(n)` method. Today a burst is a high rate, a cap, and a script that
  stops the emitter in time (the demo's `burst.py`, the platformer's dust and
  confetti).
- **F3. Curves over a particle's life, not seconds.** Keys are in seconds
  while `"life"` is a range: one fade-out cannot suit both a 0.4 s and a 0.9 s
  particle, so some vanish while still visible. A `"curve_time"` of `Seconds`
  or `Life`, with `Seconds` the default.
- **F4. Size over life**, as a curve like the tint's: growing smoke, shrinking
  sparks.
- **F5. Rotation:** a starting angle, a spin, and alignment to the velocity
  with stretching (rain streaks, sparks, leaves). Particles cannot turn today.
- **F6. Own gravity and drag per emitter,** and how much wind and attractors
  affect it. Today gravity is a global force field that acts on everything.
- **F7. Additive blending** for glow and fire. Needs a second pipeline on both
  backends ([../28_unified_deferred_rendering/DESIGN.md](../28_unified_deferred_rendering/DESIGN.md)
  section 9).
- **F8. Local space:** particles that move with their object (a shield's aura,
  an engine flame), and `"bounds"` relative to the emitter, so that a prefab
  works anywhere.
- **F9. Prewarm:** rain that is already falling when the scene opens.
- **F10. Later:** sorting per particle, trails, particles born where others
  die, particles that give light.

Recommended order: P2 and P1 (small, and areas make both easier to run into),
then F1 and F2, then F3 to F6 together, since they touch the same loop.
