# Particles

A **Particle Emitter** on an object makes particles from an atlas image. A
**Particle Force Field** blows on them and a **Particle Attractor** pulls
them. Design: [spec/19_particles](../spec/19_particles/DESIGN.md) and
[spec/73_particle_shapes](../spec/73_particle_shapes/DESIGN.md).

## Seeing what you edit

Select an object with an emitter: its effect, with those of its children, runs
in the Scene view while you edit it. The Inspector has *Restart*, *Pause* and
the number of live particles; *View > Preview Particles* turns it off. The
preview never changes the scene. It has no collisions: bodies exist only in
play mode. An effect that ends starts again after a second.

## Where particles are born

The emitter has a [shape](shapes.md), a Point at first. *Emit From* picks the
`Area` or the `Edge`; *Emit Direction* is `Forward`, the object's +X, or
`Outward`, away from the shape. The gizmo's arrows show the direction, and a
handle sets the *Direction Spread*.

| Effect | Settings |
|---|---|
| Rain, snow | `Line` from left to right above the view, `Outward` |
| Ground fog, fireflies | `Box` or `Polygon`, speed near 0 |
| Magic circle | `Circle`, `Edge`, speed near 0 |
| Shockwave | `Circle`, `Edge`, `Outward`, one burst |
| Portal | `Circle`, `Edge`, `Outward`, negative speed |
| Burning rope | `Spline` |

## When

| Loop | Duration | Result |
|---|---|---|
| on | 0 | Emits without end; *Burst Count* once at the start. |
| on | > 0 | A burst every *Duration* seconds. |
| off | 0 | One burst: an explosion. |
| off | > 0 | A burst, then *Spawn Rate* for that time. |

*Destroy When Done* removes the object, with its children, after the last
particle: put such an effect in a prefab and instantiate it, no script needed.
*Max Particles* drops what does not fit, also of a burst.

## Over a particle's life

Three plots in the Inspector change a particle as it ages, from left to right:

| Plot | Lines |
|---|---|
| Frame Curve | The frame of *Sprite Animation* it shows. |
| Tint Curve | Red, green, blue and alpha, each multiplied with its tint. The bar below shows the colour they give. |
| Size Curve | What its size is multiplied by: 1 keeps it, 2 doubles it. |

A plot without keys changes nothing. Point at one to read its values.
*Curve Time* says what their time means: `Seconds`, or `Life`, from 0 at birth
to 1 at death. Use `Life` when *Life* is a range, so that every particle
fades out completely. A double-click adds a key, Alt+click removes one
and dragging one changes its value.

## Motion and look

| Field | Meaning |
|---|---|
| Gravity | Acceleration; +y is down the screen. From above +y is south: leave it 0 there, or use it as drift. |
| Drag | Slows particles down, the same at any frame rate. |
| Force Influence | How much force fields and attractors count; 0 ignores them. |
| Rotation, Spin | Angle at birth and degrees per second, each a range. |
| Align To Velocity | The image's +X points along the motion: rain streaks, sparks. |
| Emissive | 1 shows the image's own colour, unlit. |

## Wind and attraction

- A **Force Field** is `Global`, everywhere, or has an area. *Falloff* is the
  distance inside the edge over which the wind grows to full strength.
  *Direction Space* `Local` turns the wind with the object, for a fan.
- An **Attractor** pulls toward the nearest point of its shape's outline: a
  Circle gathers particles into a ring. Negative *Strength* pushes.
- Both act on particles of the same space only: one on a screen-space layer
  does not touch the world's. `Global` acts everywhere.

In a scene with a vertical physics plane all of this stands upright, by x and
height, and particles in the air stay behind when their emitter moves.

## In scripts

```python
p = self.object.particles
p.play()              # start anew: the burst, then the spawn rate
p.stop(clear=True)    # stop; clear also removes those in the air
p.burst(20)           # 20 at once, also while stopped
```

`on_particles_done()` is called when a stopped or ended emitter's last
particle is gone.

## Limits

- **Bounds** is off until you give it a size. Then it is a fixed area of the
  world: *Bounds Mode* `Kill` removes particles that leave it, `Clamp` stops
  them at its edge. In a vertical scene its y is minus the height.
- All particles of an emitter are sorted at its object's place.
- Particles neither cast nor receive shadows, and a turned particle does not
  turn its normal map.
- They add up in the performance panel ([performance.md](performance.md)).

The demo's *Particles* scene has a campfire, rain, leaves, a magic circle, a
vent and explosions that are a one-shot prefab.
