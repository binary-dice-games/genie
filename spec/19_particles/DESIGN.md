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
`physics_manager::query_static_overlap()`). (f) replaces the opaque-batching
rendering stopgap with a real alpha-blended, depth-sorted pass in both
render modes — see "Rendering integration & scope" below, now describing
the real pass rather than flagging it as future work. (g) adds the
Inspector curve-editor widget (`ParticleCurve`/`CurveEditor`, below) so
`"frame_curve"`/`"tint_curve"` are drag-editable, not just hand-editable as
comma-separated text. Each is a self-contained addition to the same
manager/component shape established here — this document is extended
alongside them rather than rewritten.

## `particle_emitter_component`

`particle_emitter_component` (`src/particle/particle_emitter_component.hpp/.cpp`)
follows the standard `component` pattern (`spec/04_scene_graph/DESIGN.md`) and, like
`animated_mesh_component`, resolves its own `atlas_asset` reference rather
than going through a shared `material_asset` — mirrors
`animated_mesh_component::set_image()`/`resolved_atlas()`/`base_name()`/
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
  `animated_mesh_component` does — the "sprite changes over a particle's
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
  count; spawns beyond it are dropped silently.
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
- `"bounds"` (`rect` via the new `rect_field_view`, default
  `{{-1000,-1000},{1000,1000}}`) — world-space play area a particle's
  position is checked against every tick; a generous default "play area",
  not the engine's own unrelated `layer.hpp` world extent.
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

**Holds zero live particle state** — no particle positions/velocities/ages
are stored here, the same "component is pure config, manager owns live
state" principle `animated_mesh_component`/`rigidbody_component` follow.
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
- `"shape"` (`key_t`, default `"Point"_key`) — `"Point"_key` (this object's
  own world position) or `"Line"_key` (a segment starting there, extending
  `"length"` world units along local +X).
- `"strength"` (`float`, default `100.0`) — force magnitude at zero
  distance. Positive attracts; negative repels.
- `"falloff_radius"` (`float`, default `200.0`) — linear falloff to zero
  force at this distance (inverse-square falloff is flagged as future work,
  not built — linear keeps the force law simple and easy to reason about
  for a first version).
- `"length"` (`float`, default `200.0`) — `"Line"_key` shape only.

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
  (`rect::contains()` false) via the same swap-with-back removal the
  lifetime-expiry check above it already uses. `"Clamp"_key` instead clamps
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
`debug_live_body_count()`/`debug_body_position()`'s exact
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
pre-existing `AnimatedMeshComponent::"animation"` special case runs before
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

**v1 scope, deliberately cut (confirmed with the user before implementing):
only a keyframe's VALUE is drag-editable, its TIME stays fixed as
authored, and keyframes can't be added or removed through this widget.**
`"tint_curve"`'s keyframes are flat `(time, r,g,b,a)` tuples — every value
channel shares one time position, so independently time-dragging one
channel's node would desync the others; value-only dragging sidesteps this
cleanly while still delivering real "drag a keyframe, see the scene update,
undo/redo" functionality. Time-dragging and add/remove-keyframe are
flagged as future work, not built here — the same kind of accepted v1 cut
milestone (e) already made for Wrap/Bounce bounds modes.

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
  frame by `update_session()` (`src/imgui/genie_ui_renderer.cpp`),
  immediately after `animation_manager::tick()` and *before* any `Viewport`
  draws that frame — a particle's position/size/tint/sprite frame must be
  current the very same frame it is drawn, the same reasoning
  `animation_manager`'s own doc comment gives for its identical placement.
  `debug_step(scene&, float dt_seconds)` is the deterministic,
  wall-clock-bypassing test entry point every behavioral test in
  `tests/test_particle_manager.cpp` uses exclusively.

## Rendering integration & scope

Unlike every other renderable component, one `particle_emitter_component`
produces *many* draw quads (one per live particle), not one quad per mesh
cell — so particles are not inserted into `layer`'s quad-tree culling index
the way `MeshComponent` cells are. `genie_ui_renderer.cpp` collects them via
a second per-layer walk, but — as of milestone (f) — renders them through a
**separate, real alpha-blended pass**, not folded into the opaque mesh-quad
batching milestones (a)-(e) rode as a stopgap:

- **Forward path**: `append_particle_quads_forward()`, called from
  `render_viewport_forward()` right after its per-layer mesh-cell loop,
  before that layer's sort/emit step. Walks the layer's
  `for_each_descendant()` for `ParticleEmitterComponent`s, then for each
  live particle builds one `forward_quad_draw` (with a per-particle
  camera-rect AABB cull, since particles have no spatial index of their own
  to query) and appends it into the same `layer_quads` vector the mesh-cell
  loop already fills. `forward_quad_draw` now also carries a `depth`
  (`PoseComponent::"depth"`, populated for mesh quads too as of milestone
  (f)); the per-layer sort primary-sorts descending by depth (secondary,
  ties-only, by texture — preserving the old texture-batching benefit for
  same-depth opaque quads) before emitting via `AddImageQuad`, which already
  alpha-blends correctly via `ImDrawList`'s own compositing — the forward
  path only needed this depth *sort*, not a rendering-model change.
- **Deferred path**: `append_particle_quads_transparent()`, called from the
  same per-layer position, collects one `particle_vertex` quad (`x,y,u,v,
  depth,r,g,b,a` — the deferred path's first vertex-color field, finally
  carrying `particle_draw_info::tint`) per live particle into a flat,
  scene-wide `std::vector<transparent_particle_entry>` — order-preserving,
  unlike the opaque-quad `batches` map, since particle-vs-particle blending
  needs a real sort, not free reordering. After the whole scene's layers are
  walked (and the opaque geometry + lighting passes both run and end
  unchanged), `render_viewport_deferred()`:
  1. `std::stable_sort`s the collected particles descending by depth
     (painter's algorithm, farthest first).
  2. Opens a new GPU pass via `begin_gpu_pass(gpu_pass_desc{width, height,
     /*color_count=*/1, /*depth_stencil=*/false, /*load_existing_color=*/
     true, /*depth_source=*/gbuffer})` — `load_existing_color`/`depth_source`
     are new `gpu_pass_desc` fields (milestone (f)): the pass composites onto
     (not clears) the lighting pass's already-written 1-color target — the
     *same* cached target group, since the shape matches — while
     depth-testing against the geometry pass's already-populated
     depth-stencil attachment instead of allocating its own.
  3. Draws one `draw_gpu()` call per maximal run of consecutive same-texture
     particles (never reordered across a depth-sort boundary, unlike
     `append_geometry_quad()`'s free-reorder assumption), through
     `particle_pipeline_desc()`'s pipeline (`depth_test=true,
     depth_write=false, blend_enabled=true` — occluded by opaque scene
     geometry, never occluding it or writing over the depth buffer other
     particles/geometry still need).

Both call `resolve_particle_image()` (mirrors `resolve_animated_mesh_image()`'s
shape, minus the `animation_manager` indirection) **per particle**, not once
per emitter, as of milestone (c): each `particle_manager::particle_draw_info`
carries its own `sprite_frame_name` (empty unless `"sprite_animation"`/
`"frame_curve"` are set), which can differ particle to particle within one
emitter since each has its own age — falling back to the emitter's plain
`base_name()` when empty (milestones (a)/(b)'s behavior). This trades a
small amount of per-particle atlas-lookup cost for correctness; the
alternative (resolving once per emitter, as milestones (a)/(b) did) would
force every particle from one emitter to show the identical frame,
defeating the point of a per-particle frame curve.

**Accepted trade-off, confirmed with the user before implementing**:
deferred-mode particles render **unlit** (tint × sampled texture only, no
per-pixel scene lighting) — `particle_pipeline_desc()`'s fragment shader
never samples the lighting pass's light data. Pre-(f), particles
accidentally looked lit by riding the opaque G-buffer; real alpha blending
after a deferred lighting composite is the standard trade-off for
transparency in any deferred renderer (lit transparency needs forward+-style
extra work, out of scope here). The forward path is unaffected (it was
never deferred-lit to begin with).

**Remaining known limitation**: every particle from one emitter still shares
one depth (`PoseComponent::"depth"` of the *emitter* object, not a genuine
per-particle depth) — an accepted v1 approximation for the CPU sort in both
paths, same scope cut milestones (a)-(e) already made for this same value.
Genuine per-particle depth is future work, not scoped to any milestone yet.

The wire protocol (`src/render/web_gbuffer_protocol.hpp`) gained a third
message type, `PARTICLE_DRAW = 0x32` (`gbuffer_particle_vertex`/
`gbuffer_particle_draw`, encode/decode mirroring `GEOMETRY_DRAW`'s exact
shape plus a `depth_source_group_id` field), and `web_deferred_renderer`
gained a third `pipeline_kind::particle`, disambiguated from `lighting` (both
use `color_target_count == 1`) by the new `gpu_pipeline_desc::blend_enabled`
field. `resources/embedded/web_deferred/client.js`'s `renderParticleDraw()`
temporarily reattaches the geometry pass's depth-stencil renderbuffer to the
lit-result group's FBO for the occlusion test (a renderbuffer object can be
bound to more than one FBO in WebGL2), detaching it again afterward so a
later, unrelated draw into that FBO isn't surprised by a dangling
attachment. Message send order alone (`PARTICLE_DRAW` sent after
`LIGHTING_DRAW` for the same frame, both handled synchronously, not
rAF-deferred) is what guarantees correct layering on the web backend — see
that file's dispatch-switch comment.

## See also

- `spec/14_animation/DESIGN.md` — the closest sibling subsystem; this directory
  mirrors its manager/component shape throughout.
- `spec/07_rendering/DESIGN.md` — the forward/deferred rendering pipelines and
  batching machinery particle rendering reuses.
- `spec/09_editor/DESIGN.md` — the Inspector's field-widget/attribute system and
  the transform gizmo's drag-then-commit pattern `CurveEditor` mirrors.
