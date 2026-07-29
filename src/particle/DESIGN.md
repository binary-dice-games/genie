# src/particle — particle system

See [../../DESIGN.md](../../DESIGN.md) for the overall architecture.

## Motivation & scope

A particle system generates and simulates many small, short-lived visual
elements (sparks, smoke, magic effects, ...) from a single authored emitter,
each varying in appearance and moving under simple forces. This directory
adds that capability to genie as a gameplay subsystem in the usual shape:
`particle_manager` (a per-session singleton, mirroring `animation_manager`/
`physics_manager`) owns every live particle pool; `particle_emitter_component`
(and later, attractor/force-field components) are pure bison-field config
attached to scene objects.

**Status: milestones (a)-(b).** (a) added fixed (non-random) spawning,
straight-line motion, fixed lifetime, rendered by reusing the existing
opaque quad-batching paths. (b) adds per-spawn randomness (`seeded_rng`,
`src/math/random.hpp`) over life/size/tint/speed/direction. Remaining
milestones: tint/sprite-over-lifetime curves, point/line attractors and
wind, world bounds and Box2D collision, and finally a real alpha-blended,
depth-sorted rendering pass plus Inspector curve-editing UI. Each is a
self-contained addition to the same manager/component shape established
here — this document is extended alongside them rather than rewritten.

## `particle_emitter_component`

`particle_emitter_component` (`src/particle/particle_emitter_component.hpp/.cpp`)
follows the standard `component` pattern (`src/scene/DESIGN.md`) and, like
`animated_mesh_component`, resolves its own `atlas_asset` reference rather
than going through a shared `material_asset` — mirrors
`animated_mesh_component::set_image()`/`resolved_atlas()`/`base_name()`/
`atlas_path()` exactly (`src/animation/DESIGN.md`'s identical rationale
applies: per-emitter simulation state can't ride on an `asset_manager`-cached,
name-shared asset).

Current fields. Every "value + variance" field is a `vec2` packing
`(min, max)`, following the vector-field convention (root `DESIGN.md`'s
"Vector-valued fields, not one scalar field per component" decision) rather
than a pair of separate scalar fields — `min == max` (every such field's
default) reproduces milestone (a)'s exact fixed behavior:

- `"image"` (`std::string`) — a `"<atlas path>#<image name>"` reference,
  naming a single static atlas image. Unlike `animated_mesh_component`,
  milestone (a) has no animation/frame-over-lifetime selection yet — the
  image name is looked up directly, once, not stepped through a frame
  sequence. A later milestone adds a `frame_curve` (time → frame index) that
  reuses the same atlas animation-naming convention
  (`atlas_asset::animation_frame_names()`) for the "sprite changes over a
  particle's lifetime" case (e.g. a star becoming a heart).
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

**Holds zero live particle state** — no particle positions/velocities/ages
are stored here, the same "component is pure config, manager owns live
state" principle `animated_mesh_component`/`rigidbody_component` follow.
`particle_manager` owns the per-emitter `seeded_rng` these ranges are
sampled through, alongside the live particle pool.

## `particle_manager`

`particle_manager` (`src/particle/particle_manager.hpp/.cpp`) is a
`bison::dynamic` singleton, registered as `"__GenieParticleManager"`, reached
as `genie::context::particle_manager` — the exact shape
`animation_manager.hpp`'s own class doc comment describes (no pimpl needed;
particle simulation is pure genie math, no third-party dependency).

- **Live state**: `tracks_`, an `unordered_map<key_t, emitter_track>` keyed
  by the emitter object's `"id"` field — the same flat, session-global
  (not per-scene) map `animation_manager::tracks_` uses, for the same reason
  (object ids are session-global, and particle simulation has no per-scene
  engine state — no Box2D world, no miniaudio engine — to bucket by).
  `emitter_track` holds a `std::vector<live_particle>` (position, velocity,
  age, life, size, tint) plus a spawn accumulator and a `seeded_rng`.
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
- **Tick placement**: `tick(scene&)` is called from both
  `render_viewport_forward()` and `render_viewport_deferred()`
  (`src/imgui/genie_ui_renderer.cpp`), immediately after
  `animation_manager::tick()` and *before* the draw walk — a particle's
  position/size/tint must be current the very same frame it is drawn, the
  same reasoning `animation_manager`'s own doc comment gives for its
  identical placement (unlike physics/audio/input's accepted one-frame lag).
  `debug_step(scene&, float dt_seconds)` is the deterministic,
  wall-clock-bypassing test entry point every behavioral test in
  `tests/test_particle_manager.cpp` uses exclusively.

## Rendering integration & scope

Unlike every other renderable component, one `particle_emitter_component`
produces *many* draw quads (one per live particle), not one quad per mesh
cell — so particles are not inserted into `layer`'s quad-tree culling index
the way `MeshComponent` cells are. Instead, `genie_ui_renderer.cpp` adds a
second per-layer walk:

- `append_particle_quads_forward()` — called from `render_viewport_forward()`
  right after its per-layer mesh-cell loop, before that layer's
  texture-sort/emit step. Walks the layer's `for_each_descendant()` for
  `ParticleEmitterComponent`s, resolves each emitter's atlas image once via
  the new `resolve_particle_image()` (mirrors `resolve_animated_mesh_image()`'s
  shape, minus the `animation_manager` indirection), then builds one
  `forward_quad_draw` per live particle (with a per-particle camera-rect AABB
  cull, since particles have no spatial index of their own to query) and
  appends it into the same `layer_quads` vector the mesh-cell loop already
  fills — so particles are swept up by the existing texture sort and
  `AddImageQuad` emission unchanged.
- `append_particle_quads_deferred()` — the deferred-path counterpart, called
  from `render_viewport_deferred()` right after its per-layer mesh-cell loop.
  Builds one `geometry_vertex` quad per live particle through the fixed
  (unshaded) geometry pipeline and appends it into the same `batches` map the
  mesh-cell loop already fills, via the existing `append_geometry_quad()` —
  so particles ride the same one-draw-call-per-batch machinery proven at up
  to 16000 quads/batch (`src/render/DESIGN.md`).

**Known limitation, accepted through the "reuse existing opaque batching"
milestones**: `geometry_vertex` has no per-vertex color, so a particle's
sampled tint has no visual effect in the *deferred* path (only the forward
path's per-vertex `ImU32` tint applies it). Every particle from one emitter
also shares one depth (`PoseComponent::"depth"` of the *emitter* object, not
a genuine per-particle depth), and there is no back-to-front alpha blending
in the deferred geometry pass at all — overlap correctness there still comes
entirely from the real depth test, exactly as it does for ordinary opaque
mesh quads (`src/render/DESIGN.md`). A later milestone replaces this with a
dedicated alpha-blended pass (new blend-pipeline support in both GPU
backends, per-vertex tint, and a CPU back-to-front sort) — deliberately kept
separate from the spawn/simulation milestones above so simulation behavior
can be built and tested independently of that larger, riskier rendering
change.

## See also

- `src/animation/DESIGN.md` — the closest sibling subsystem; this directory
  mirrors its manager/component shape throughout.
- `src/render/DESIGN.md` — the forward/deferred rendering pipelines and
  batching machinery particle rendering reuses.
