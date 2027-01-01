# 19_particles — particle system (`src/particle`)

See [../01_core_architecture/DESIGN.md](../01_core_architecture/DESIGN.md) for the overall architecture.

## Motivation & scope

A particle system generates and simulates many small, short-lived visual
elements (sparks, smoke, magic effects, ...) from a single authored emitter,
each varying in appearance and moving under simple forces. This directory
adds that capability to genie as a gameplay subsystem in the usual shape:
`particle_manager` (a per-session singleton, mirroring `animation_manager`/
`physics_manager`) owns every live particle pool; `particle_emitter_component`,
`particle_attractor_component`, and `particle_force_field_component` are pure
bison-field config attached to scene objects.

**Status: milestones (a)-(g), feature complete.** (a) added fixed
(non-random) spawning, straight-line motion, fixed lifetime, rendered by
reusing the existing opaque quad-batching paths. (b) adds per-spawn
randomness (`seeded_rng`, `src/math/random.hpp`) over
life/size/tint/speed/direction. (c) adds tint/sprite-over-lifetime curves
(`float_curve`/`color4_curve`, `src/math/curve.hpp`). (d) adds point/line
attractors and wind (`particle_attractor_component`/
`particle_force_field_component`). (e) adds world-space bounds
(`"bounds"`/`"bounds_mode"`) and optional Box2D collision
(`"collide_with_geometry"`/`"collision_bounce"`, via a new
`physics_manager::query_static_overlap()`). (f) replaced the opaque-batching
rendering stopgap with an alpha-blended particle pass; spec 28 later moved
particles into the geometry pass itself — see "Rendering integration &
scope" below. (g) adds the
Inspector curve-editor widget (`ParticleCurve`/`CurveEditor`, below) so
`"frame_curve"`/`"tint_curve"` are drag-editable, not just hand-editable as
comma-separated text. Each is a self-contained addition to the same
manager/component shape established here — this document is extended
alongside them rather than rewritten.

**Extended by [../73_particle_shapes/DESIGN.md](../73_particle_shapes/DESIGN.md):**
areas to emit from, blow in and attract to; the simulation plane of side-view
scenes; the editor preview; bursts and one-shots; curves over a particle's
life; size, rotation, gravity and drag. This document describes what they
build on. Guide: `docs/particles.md`.

## `particle_emitter_component`

`particle_emitter_component` (`src/particle/particle_emitter_component.hpp/.cpp`)
follows the standard `component` pattern (`spec/04_scene_graph/DESIGN.md`) and, like
`animated_sprite_component`, resolves its own `atlas_asset` reference rather
than going through a mesh — mirrors
`animated_sprite_component::set_image()`/`resolved_atlas()`/`base_name()`/
`atlas_path()` exactly (`spec/14_animation/DESIGN.md`'s identical rationale
applies: per-emitter simulation state can't ride on an `asset_manager`-cached,
name-shared asset).

Current fields. Every "value + variance" field is a `vec2` packing
`(min, max)`, following the vector-field convention (root `DESIGN.md`'s
"Vector-valued fields, not one scalar field per component" decision) rather
than a pair of separate scalar fields — `min == max` (every such field's
default) reproduces milestone (a)'s exact fixed behavior:

- `"image"` (`std::string`) — a `"<atlas path>#<image name>"` reference,
  naming the base atlas image. When `"sprite_animation"` (below) is empty,
  this base name is looked up directly as one static image, as in
  milestones (a)/(b).
- `"sprite_animation"` (`std::string`) — an atlas animation name under
  `"image"`'s base name whose frame list `"frame_curve"` indexes into,
  reusing `atlas_asset::animation_frame_names()` exactly the way
  `animated_sprite_component` does — the "sprite changes over a particle's
  lifetime" case (e.g. a star becoming a heart) is an ordinary atlas
  animation, not a new manifest concept. Empty means no per-particle frame
  stepping.
- `"frame_curve"` (flat `(time, frame_index)` keyframe pairs via
  `vec2_array_view`, **Step** interpolation, tagged `ParticleCurve` —
  drag-editable in the Inspector as of milestone (g), see "Inspector curve
  editing" below) — at a given particle age, the frame shown is
  `"sprite_animation"`'s `floor(evaluate(age))`-th frame, clamped to the
  animation's actual frame count. Empty (the default) always evaluates to
  frame `0` — `float_curve::evaluate()`'s own "empty curve returns 0"
  contract already produces exactly this, no special-casing needed.
- `"tint_curve"` (flat `(time, r, g, b, a)` keyframe pairs via
  `color_curve_array_view`, **Linear** interpolation, tagged `ParticleCurve`
  — drag-editable in the Inspector as of milestone (g)) — multiplied over
  the particle's already-sampled `tint_min`/`tint_max` base tint at its
  current age. Empty (the default) evaluates to identity `{1,1,1,1}`,
  **not** black — see `color4_curve::evaluate_or_identity()`'s doc comment:
  an unauthored curve must never darken every particle.
- `"size"` (`vec2` min/max) — world-space edge length range of the (square)
  particle quad, sampled once per spawn.
- `"tint_min"` / `"tint_max"` (`color4` each) — per-particle tint range. A
  spawned particle's tint is `lerp(tint_min, tint_max, f)` with one shared
  `f` sampled per spawn (not four independent per-channel draws), so the
  range stays a meaningful line through color space.
- `"life"` (`vec2` min/max) — seconds range a particle survives after
  spawning.
- `"spawn_rate"` (`float`) — particles spawned per second while `"playing"`
  is true, accumulator-driven exactly like `animation_manager`'s own
  frame-period accumulator (a fractional carry-over between ticks, not a
  per-tick round).
- `"max_particles"` (`int32_t`) — hard cap on this emitter's live particle
  count; spawns beyond it are dropped silently, not saved up.
- `"initial_speed"` (`vec2` min/max) — speed range a spawned particle moves
  at, along its spawn direction.
- `"initial_direction_spread_degrees"` (`float`, default `0.0`) — the spawn
  direction is picked uniformly within this many degrees, centered on the
  emitter object's own local +X direction (world space, via
  `object::world_transform()`). `0` reproduces milestone (a)'s exact
  straight-line behavior; `360` is a fully random, omnidirectional spawn.
  **Deliberately defaults to `0`, not the fully-random `360` an emitter
  intuitively "should" default to** — every other range field already
  defaults to zero variance (`min == max`), and matching that convention
  here keeps every milestone (a) demo/test's straight-line assumption valid
  unchanged; spread is opt-in.
- `"playing"` (`bool`) — whether spawning is active. `false` stops new
  spawns; already-live particles keep simulating until they expire.
- `"bounds"` (`rect` via `rect_field_view`, default all 0) — a world-space
  play area the particles are kept to. Without width or height there is no
  limit. It used to default to 1000 units around the origin, which silently
  hid every effect further out; it does not follow the camera, since the
  simulation must not depend on who looks. "Off" is an empty rectangle and
  not a `"bounds_mode"`, because scenes omit `"Kill"`, the default mode.
- `"bounds_mode"` (`key_t`, default `"Kill"_key`) — `"Kill"_key` removes a
  particle the tick it leaves `"bounds"`; `"Clamp"_key` keeps it at the
  boundary instead, zeroing the outward component of its velocity. `Wrap`/
  `Bounce` bounds modes are flagged as straightforward future values, not
  built — both need no extra state, but weren't part of the requested v1
  scope.
- `"collide_with_geometry"` (`bool`, default `false`) — when true, each live
  particle is checked every tick against the scene's Box2D physics world
  (`physics_manager::query_static_overlap()`) and bounces off any
  overlapping body. Opt-in: the extra per-particle query is only worth
  paying for emitters that actually need it.
- `"collision_bounce"` (`float`, default `0.5`) — restitution multiplier
  applied to a particle's reflected velocity on collision.
- `"emissive"` (`float`, default `0`, clamped to `[0, 1]`) — 0: particles
  are lit by the scene's lights like sprites; 1: they show their own colour
  unlit (fire, sparks). See "Rendering integration & scope".

**Holds zero live particle state** — no particle positions/velocities/ages
are stored here, the same "component is pure config, manager owns live
state" principle `animated_sprite_component`/`rigidbody_component` follow.
`particle_manager` owns the per-emitter `seeded_rng` these ranges are
sampled through, alongside the live particle pool.

## `particle_attractor_component` / `particle_force_field_component`

Both follow the standard `component` pattern and, like `particle_manager`'s
other components, **hold zero live state** — each is a pure, stateless
force source re-evaluated fresh every tick from its own fields and (for the
attractor) world transform; neither is tracked across ticks in
`particle_manager::tracks_` the way emitters are, since there is nothing
to track.

`particle_attractor_component` (class `"ParticleAttractorComponent"`):
- the shape fields (spec 74 section 3.2), `Point` by default: particles are
  pulled to the nearest point of the outline.
- `"strength"` (`float`, default `100.0`) — force magnitude at zero
  distance. Positive attracts; negative repels.
- `"falloff_radius"` (`float`, default `200.0`) — linear falloff to zero
  force at this distance (inverse-square falloff is flagged as future work,
  not built — linear keeps the force law simple and easy to reason about
  for a first version).
- `"length"` (`float`, default `200.0`, hidden) — a `Line` without points, as
  older scenes have it: from the object along local +X.

Uses this object's own `pose_component`/`world_transform()` for
position — no duplicate position fields, mirroring `rigidbody_component`'s
identical "reuse `pose_component`, don't duplicate position" convention
already established elsewhere in the scene graph.

`particle_force_field_component` (class `"ParticleForceFieldComponent"`) is
a small, deliberately separate third component rather than a degenerate
attractor shape: an attractor is inherently positional (falloff from a
point/line), while wind is global and position-independent, so forcing it
through the attractor's shape system would mean inventing a fake "infinite
line at infinity."
- `"direction"` (`vec2`, default `{1, 0}`) — normalized by `particle_manager`
  each tick (not required to be pre-normalized).
- `"strength"` (`float`, default `50.0`) — acceleration magnitude along
  `"direction"`.
- `"turbulence"` (`float`, default `0.0`) — optional per-tick random jitter,
  sampled from the *affected particle's own emitter's* `seeded_rng` (the
  same deterministic source spawn variance already uses — no new RNG
  plumbing needed).

### Force application (`particle_manager::step_scene()`/`advance()`)

`step_scene()` is now a two-pass walk. **Pass 1** (new in milestone (d), runs
before any emitter is touched) walks the whole scene once collecting every
live `ParticleAttractorComponent`/`ParticleForceFieldComponent` into local,
non-persisted vectors (`live_attractor`/`live_wind`, private nested types
alongside `live_particle`/`emitter_track`) — an attractor/force field may
live on any object, not necessarily an emitter's own object, so this must be
a separate scene-wide walk rather than something read off each emitter.
**Pass 2** is the existing emitter walk, now threading both vectors into
`advance()`.

Inside `advance()`'s per-particle aging loop, immediately before integrating
position, every particle sums one acceleration from all attractors and wind
fields, then integrates velocity first (semi-implicit Euler, `v += a*dt`
before `p += v*dt`):
- **Point attractor**: `dir = normalize(point - particle.position)`,
  `mag = strength * clamp(1 - dist/falloff_radius, 0, 1)`.
- **Line attractor**: identical, but `point` is replaced by the closest
  point on the `[point, line_end]` segment to the particle (a small local
  `closest_point_on_segment()` helper, standard clamped-projection formula).
- **Wind**: `direction * strength`, plus (if `turbulence != 0`) an
  independent `(rng.next_float(-1,1), rng.next_float(-1,1)) * turbulence`
  jitter per particle per tick — this is why two particles under identical
  wind end up at different positions when turbulence is nonzero (each
  particle draws its own pair of random numbers from the emitter's shared,
  deterministic `seeded_rng` sequence, the same "consume from a shared,
  per-emitter RNG" pattern spawn-time variance already established in
  milestone (b)).

### Bounds & collision (`particle_manager::advance()`)

Inside `advance()`'s per-particle aging loop, immediately after integrating
position (`p.position += p.velocity * dt`) and before evaluating the
tint/frame curves, each particle is checked against collision, then bounds —
in that order, so a bounce that also crosses the bounds edge this same tick
still gets clamped/killed rather than surviving one extra tick outside
`"bounds"`:

- **Collision** (only if `"collide_with_geometry"` is true and
  `particle_manager` was constructed with a non-null `physics_manager`):
  `physics_manager::query_static_overlap(sc, p.position, p.size * 0.5f,
  body_center)` — the particle's own half-size is used as the query radius,
  a reasonable visual-footprint approximation. On a hit, velocity reflects
  around the approximate surface normal `normalize(p.position -
  body_center)`: `v' = (v - n * (2 * dot(v, n))) * collision_bounce`. This
  reads *last* tick's Box2D state (`particle_manager::tick()` runs before
  `physics_manager::tick()` in the real per-frame call order) — the same
  one-frame lag `physics_manager`'s own class doc comment already calls out
  for cross-manager reads, not a new problem this milestone introduces.
- **Bounds**: `"bounds_mode" == "Kill"_key` removes the particle
  (`rect::contains()` false), the same way the lifetime-expiry check above
  it does: the survivors are moved down, keeping their order. `"Clamp"_key` instead clamps
  each axis independently to `"bounds"`'s edge and zeroes only the *outward*
  component of velocity on that axis (`std::max`/`std::min` against `0`, not
  a full zero) — so a particle sliding along a clamped edge under an
  attractor/wind force can still move tangentially, only the component that
  would carry it further outside is stopped.

`"bounds"`/`"bounds_mode"`/`"collide_with_geometry"`/`"collision_bounce"`
are read once per emitter per tick, hoisted alongside `frame_curve`/
`tint_curve`/`frames` above the aging loop — not per particle, since none of
them depend on any individual particle's state.

`physics_manager::query_static_overlap()` (`src/physics/physics_manager.hpp/
.cpp`) is a new, `const`, read-only introspection method mirroring
`debug_live_body_count()`'s exact
`impl_->worlds.find(scene_key(sc))` lookup shape, implemented via Box2D's
`b2World_OverlapAABB()` against a small AABB (`point +/- radius` per axis).
It matches *any* body — static or dynamic, not filtered to `Static` only —
and stops at the first hit ("any overlap", not "every overlap"); a v1
simplification the doc comment flags as upgradeable later (a `Static`-only
filter, a true surface-normal query) without an API change.

### Inspector curve editing (`ParticleCurve` / `CurveEditor`, milestone (g))

Before this milestone, `"frame_curve"`/`"tint_curve"` rendered in the
Inspector as the generic `std::vector<float>` fallback — a single
comma-separated-text `InputText` (`floats_to_text()`/`text_to_floats()`,
`src/editor/inspector_window.cpp`), workable but not visual. `ParticleCurve`
(`bison::attribute`, `particle_emitter_component.hpp` — kept out of
`src/math/curve.hpp`, which is deliberately bison-free per milestone (c))
tags a field as a keyframe curve and carries every display/interaction hint
a widget needs, fixed per field at registration time (not auto-fit from the
field's live data — auto-fit would rescale the plot mid-drag, which reads
as broken): `mode()` (matches the field's actual runtime interpolation,
`curve_interpolation::step` for `"frame_curve"`, `::linear` for
`"tint_curve"`), `value_components()` (value channels per keyframe,
excluding time — `1`/`4` respectively), and `domain_max()`/`value_min()`/
`value_max()` (the widget's visible plot bounds only, not a clamp on the
underlying data — a keyframe authored outside this range via some other
path simply isn't reachable by dragging).

`Inspector::build_field_widget()` gets a new branch,
`proto_field.findAttribute<ParticleCurve>()`, checked **before** the
existing `is<std::vector<float>>()` fallback (same ordering reason the
pre-existing `AnimatedSpriteComponent::"animation"` special case runs before
`is<std::string>()`) — the Inspector's first attribute-driven widget
dispatch; no such mechanism existed before this milestone (`ShaderParam`/
`ShaderTexture`, the only other custom `bison::attribute`s in the codebase,
are markers consulted elsewhere, never through `findAttribute()` in
`inspector_window.cpp`). It stamps a new `"CurveEditor"` wish element (a
`"wish"`-namespace class with parent `"Element"_key`, registered in
`src/particle/curve_editor_element.hpp/.cpp` mirroring `Viewport`'s own
registration split from its render function), copying the field's current
raw floats into the widget's own `"keyframes"` field and every
`ParticleCurve` hint into matching widget fields, plus
`"target_component_class"`/`"target_field"` — the commit target's
structural address. `editable` stays `false` for this branch, skipping the
generic `field_widgets_`/`on_field_changed()` registration: `CurveEditor`
never fires a `"changed"` event through that path, it commits directly (see
below), the same choice the transform gizmo already makes.

`render_curve_editor()` (`genie_ui_renderer.cpp`, wired into
`app/main.cpp`'s `render_fn_map` alongside `render_viewport`) draws each
keyframe as a hand-rolled `ImGui::GetWindowDrawList()` node (one per
`(keyframe, channel)` pair — a single gray/white node for a 1-channel curve,
R/G/B/A-tinted nodes for a 4-channel one) connected by straight (`Linear`)
or stepped (`Step`) segments matching `float_curve`/`color4_curve`'s own
evaluation exactly, so the drawn curve visually matches what the particle
system actually evaluates at runtime. Drag handling structurally mirrors the
transform gizmo (`draw_and_handle_gizmo()`/`gizmo_drag_state`) exactly: a
per-node `curve_drag_state : bison::userdata` (stored via
`node.getUserdata()`/`setUserdata()`, never a serialized field) tracks which
`(keyframe_index, channel_index)` is being dragged and the `object_ref`
captured from `editor_manager::current_selection()` at drag-begin; while
dragging, the new value is written directly into the widget's own
`"keyframes"` field each frame for immediate visual feedback with no undo
entry; on release, exactly one `set_field_command` commits the whole drag
(a no-op if the value didn't actually change), resolved against the
captured `object_ref` plus the widget's own `"target_component_class"`/
`"target_field"`.

A double-click adds a key and Alt+click removes one, each one undo entry. A
key's time cannot be dragged: the four channels of `"tint_curve"` share one
time, so dragging one channel's node sideways would move the others too.

**How a curve is shown.** Each curve is a row of the component's property
table, like any other field: its name on the left with the field's
description as tooltip, the plot filling the right column
(`build_particle_curve_row()`, `append_property_row()`). The plot says what it
plots, because lines alone do not:

- the value range on its left and the time range below it, in seconds or,
  with *Curve Time* `Life` (`"over_life"`), from birth to death;
- for the four channels of the tint, the letters R G B A in the colours of
  their lines and a bar of the colours they give together, over a pattern
  that shows the opacity;
- lines held before the first key and after the last, as the game evaluates
  them;
- for a curve without keys, that it changes nothing and how to add one;
- in the tooltip, the name, the time and each channel's value at the mouse.

## Curve primitives (`src/math/curve.hpp`)

`float_curve` and `color4_curve` are genie's first curve/keyframe
primitive — like `seeded_rng` (`src/math/random.hpp`), no such type existed
anywhere in genie/bison before milestone (c). Both are non-owning,
read-only *views* over an already-stored keyframe list (`std::span`), not
owning containers — the keyframes themselves live in a bison field
(`"frame_curve"`/`"tint_curve"`), read via `field_array_view.hpp`'s
`as_array<T>()`. `curve_interpolation` (`linear`/`step`) is fixed per curve
instance, not per keyframe — no particle use case needs mixed segments
within one curve, and this keeps keyframe storage a plain flat
`(time, value)` list, simplest to author and to drag in a future
curve-editor Inspector widget.

`color_curve_key` (`{time, r, g, b, a}`, 5 floats) satisfies
`field_array_view.hpp`'s `float_packed_type` concept the same way `vec2`/
`rect`/`transform2d` already do, so `field_array_view<color_curve_key>`
(aliased `color_curve_array_view`) works with zero template changes to
`field_array_view.hpp` itself.

`float_curve::evaluate()` clamps extrapolation (a time before the first
keyframe returns the first keyframe's value, after the last returns the
last) and returns `0` for an empty span. `color4_curve::evaluate_or_identity()`
does the same, except an empty span returns **identity** (`{1,1,1,1}`) —
deliberately different from `float_curve`'s `0` default, since a color
curve's result is always *multiplied* over a base value (never assigned
directly), so its empty-curve default must be a no-op, not black.

## `particle_manager`

`particle_manager` (`src/particle/particle_manager.hpp/.cpp`) is a
`bison::dynamic` singleton, registered as `"__GenieParticleManager"`, reached
as `genie::context::particle_manager` — the exact shape
`animation_manager.hpp`'s own class doc comment describes (no pimpl needed;
particle simulation is pure genie math, no third-party dependency). Takes
`event_manager`, `asset_manager` (as of milestone (c), to resolve
`"sprite_animation"`'s atlas frame list), and, as of milestone (e),
`physics_manager` (to resolve `"collide_with_geometry"` bounces against
Box2D) as constructor dependencies, mirroring
`animation_manager::instantiate(events, assets)`'s identical shape.
`physics_manager` is nullable — `"collide_with_geometry"` silently no-ops
without it, the same guarded-absence convention every cross-manager
dependency in this engine already uses.

- **Live state**: `tracks_`, an `unordered_map<key_t, emitter_track>` keyed
  by the emitter object's `"id"` field — the same flat, session-global
  (not per-scene) map `animation_manager::tracks_` uses, for the same reason
  (object ids are session-global, and particle simulation has no per-scene
  engine state — no Box2D world, no miniaudio engine — to bucket by).
  `emitter_track` holds a `std::vector<live_particle>` (position, velocity,
  age, life, size, sampled base tint, this-tick display tint, this-tick
  resolved sprite frame name) plus a spawn accumulator and a `seeded_rng`.
- **Per-tick curve evaluation**: inside `advance()`'s aging loop (which
  already visits every live particle every tick), each particle's
  `display_tint` is recomputed as `base_tint * tint_curve.evaluate_or_
  identity(age)`, and its `sprite_frame_name` is recomputed from
  `frame_curve.evaluate(age)` clamped into `"sprite_animation"`'s frame
  list — both pure functions of the particle's own `age`, so nothing is
  cached across ticks beyond `age` itself. The `"sprite_animation"` frame
  list itself (`atlas_asset::animation_frame_names()`) is resolved **once
  per emitter per tick**, not once per particle — it depends only on the
  emitter's static config, not on any particle's age, so hoisting it out of
  the per-particle loop avoids a redundant atlas lookup per particle.
- **Determinism**: `emitter_track::rng` (`src/math/random.hpp`) is seeded
  once, from the emitter object's own stable `"id"`, the first time a track
  is created (`advance()`'s `inserted` branch) — never reseeded afterward.
  Two `debug_step()` runs against an object with the same id therefore
  sample the identical spawn sequence, so every variance-related test in
  `tests/test_particle_manager.cpp` asserts on real (not merely
  range-bounded) values without needing to fake or inject a shared RNG.
  `src/math/random.hpp` is itself new, minimal, greenfield surface — no
  random-range or curve/keyframe primitive existed anywhere in genie/bison
  before this milestone.
- **Self-healing eviction**: `step_scene()` walks the whole scene fresh every
  tick (`scene::for_each_layer_ordered()` + `layer::for_each_descendant()`,
  skipping invisible layers), creating a track on first-seen and evicting
  any track not revisited this tick (object removed, component detached,
  layer hidden) — identical to `animation_manager::step_scene()`'s eviction
  loop.
- **Spawn-then-integrate order**: within one `advance()` call, an emitter
  first spawns any particles its accumulator allows, then ages and moves
  every live particle (including ones just spawned this same call) by the
  full `dt`. A particle observed immediately after a `debug_step(sc, dt)`
  call has therefore already moved by `dt`, not `0` — see
  `tests/test_particle_manager.cpp`'s `ParticleMovesInStraightLineAtInitialSpeed`
  test for the exact numbers this produces.
- **Events**: `"on_particle_burst_complete"` (direct bison method call,
  best-effort no-op if the object has no such method — mirrors
  `animation_manager::fire_event()`'s dual-notification shape) plus
  `"particle_burst_complete"` (`event_manager` channel) fire exactly once
  when `"playing"` goes false and an emitter's pool fully drains — tracked
  per-emitter via `emitter_track::drained_event_fired`, reset as soon as
  `"playing"` becomes true again so a later drain can refire.
- **Tick placement**: `tick(scene&)` is called once per loaded scene per
  frame by `update_session()` (`src/server/session_tick.cpp`),
  immediately after `animation_manager::tick()` and *before* any `Viewport`
  draws that frame — a particle's position/size/tint/sprite frame must be
  current the very same frame it is drawn, the same reasoning
  `animation_manager`'s own doc comment gives for its identical placement.
  `debug_step(scene&, float dt_seconds)` is the deterministic,
  wall-clock-bypassing test entry point every behavioral test in
  `tests/test_particle_manager.cpp` uses exclusively.

## Rendering integration & scope

Particles are ordinary geometry (spec/28_unified_deferred_rendering/DESIGN.md
section 3.6). Each `ParticleEmitterComponent` object joins its layer's
`sort_cells()` as an extra `kEmitterCell` cell, right after its own mesh
cells (spec/27_sprite_sorting section 6.4), on every layer mode. At that
place `render_viewport_deferred()` appends one geometry quad per live
particle (`append_emitter_particle_quads()`, `src/render/particle_quads.cpp`):

- **Order:** oldest first, so newer particles cover older ones.
  `particle_manager` keeps each emitter's particles in the order they were
  born, so the renderer draws them as stored.
- **Culling:** an emitter gets its cell only when the rectangle its live
  particles cover (`particle_manager::live_bounds()`, computed by the tick)
  is in the view; inside it each particle is tested as well.
- **Vertex:** the geometry vertex (`x, y, u, v, emissive, r, g, b, a`), tint
  = the particle's sampled colour (alpha included), emissive = the
  emitter's `"emissive"` field.
- **Textures:** the particle's atlas image (per particle, milestone (c)'s
  `sprite_frame_name`) and the atlas' normal page when it has one,
  otherwise the shared flat-normal placeholder.
- **Pipeline:** the fixed geometry pipeline, blended into both G-buffer
  targets like any translucent sprite; the lighting pass then lights
  particles like sprites unless they are emissive.

An emitter's particles share one texture, so they take one texture slot of
the batch they are drawn in (spec/07_rendering/DESIGN.md).

**Known limitation:** every particle sorts at its emitter's place. A
world-space particle that drifts far from its emitter (smoke drifting below
a tree in a `YSort` layer) still draws where its emitter would. Per-particle
sort keys are future work (spec 28 section 9). Additive blending (glow that
adds light rather than covering) is not supported; use `"emissive"`.

History: milestones (a)-(e) drew particles through the opaque batching
path; milestone (f) added a separate unlit, alpha-blended particle pass
after lighting, depth-tested against the G-buffer's depth; spec 28 removed
the depth buffer and that pass.

## See also

- `spec/14_animation/DESIGN.md` — the closest sibling subsystem; this directory
  mirrors its manager/component shape throughout.
- `spec/07_rendering/DESIGN.md` — the forward/deferred rendering pipelines and
  batching machinery particle rendering reuses.
- `spec/09_editor/DESIGN.md` — the Inspector's field-widget/attribute system and
  the transform gizmo's drag-then-commit pattern `CurveEditor` mirrors.
