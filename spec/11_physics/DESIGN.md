# 11_physics — physics & collision (`src/physics`)

See [../01_core_architecture/DESIGN.md](../01_core_architecture/DESIGN.md) for the overall architecture.

## Scope and library choice

genie's physics is built on [Box2D v3](https://box2d.org) (`extern/box2d`,
genie's own submodule — like miniaudio, wish has no use for it). Box2D v3's
id-based C API (`b2WorldId`/`b2BodyId`/`b2ShapeId` opaque handles) is what
every reference below means by "Box2D." It is vendored via
`add_subdirectory(extern/box2d)` in the root `CMakeLists.txt`; its own
`CMakeLists.txt` already guards its samples/unit-tests/benchmarks/docs behind
`if(PROJECT_IS_TOP_LEVEL)`, which is false here, so no `CACHE FORCE`
overrides are needed (unlike miniaudio).

**Every genie CMake target touching Box2D links it `PRIVATE`.** No
`<box2d/...>` header is included outside `src/physics/physics_manager.cpp` —
the same pimpl discipline `audio_manager` established for miniaudio
(`spec/10_audio/DESIGN.md`). `physics_manager::impl` is an opaque, forward-declared
struct defined only in that translation unit.

## `rigidbody_component` (`src/scene/rigidbody_component.hpp/.cpp`)

A `component` (`spec/04_scene_graph/DESIGN.md` for the base pattern) that configures a
Box2D body + shape for the owning `object`. Fields: `"body_type"` (`key_t`,
`"Static"_key`/`"Dynamic"_key`/`"Kinematic"_key`, mapped to `b2BodyType`), the
shape fields of spec/74_shapes/DESIGN.md section 3.2 with
`"shape"` (`key_t`, `"Box"_key`/`"Circle"_key`, or `"Sprite"_key`: the
shown atlas image's collider on the `SpriteComponent` quad, spec/27_sprite_sorting/DESIGN.md section 3.7), `"offset"` (`vec2`, the
collider centre in object-local space, scaled with the object — needed when
the origin is an image pivot rather than the sprite centre), box
`"width"`/`"height"` or circle `"radius"`, material fields `"density"`/`"friction"`/`"restitution"`
(defaulted to match Box2D's own `b2DefaultShapeDef()` values — `1.0`/`0.6`/
`0.0` — rather than inventing new defaults), `"fixed_rotation"`,
`"gravity_scale"`, `"linear_damping"`/`"angular_damping"`,
`"linear_friction"` and `"restitution_combine"`.

**`"body_type"` may change while playing.** `resync_type()` sets it on the living
body before the next step. The body keeps its place, and its velocity unless it
becomes `Static`. A velocity set together with the new type counts for that type.
The same function makes a network replica's body kinematic.

**`"linear_friction"`** is a constant deceleration, which Box2D does not have:
`apply_linear_friction()` takes it off every awake `Dynamic` body's speed before
each step, so a ball rolling on a top-down table stops at a definite point.

**`"restitution_combine"`** is stored as the shape's user material and read by
the world's restitution callback. Box2D takes the larger value; the rules are
ordered `Maximum` < `Average` < `Multiply` < `Minimum` and the higher of the two
bodies' rules is used, so one body can opt out of the default without touching
tilemaps and walls.

The resulting local shape comes from `rigidbody_collider()`
(`physics_manager.hpp`), which `physics_manager`, the editor's physics overlay
and `nav_manager::bake()` all call, so they cannot disagree. A `"Sprite"`
shape whose image has no collider is the `"width"`/`"height"` box, and one whose
atlas is loading is pending. It reads the atlas's state before it looks up the
image: the other way round, an atlas that finishes in between seems to be loaded
and to lack the image, and the body would keep the box. The shape is
read when the body is created: changing it during play takes effect on the
next Play.

**Holds zero live engine state** — no `b2BodyId` is ever stored on the
component, the same principle `audio_source` follows for its live `ma_sound`.
`physics_manager` owns the id-keyed (`object::"id"`) map from object to live
body. A component holding no handle also has nothing for a duplicated clone
id to corrupt.

**Commands, not direct calls.** `set_linear_velocity(x, y)`/
`apply_linear_impulse(x, y)`/`teleport(x, y)` only write plain fields
(`vec2 pending_velocity` + `"velocity_request_id"`, `vec2 pending_impulse` +
`"impulse_request_id"` — each a single vector field, per the root
DESIGN.md's vector-field decision, not separate `*_x`/`*_y` fields) and bump
a monotonic request id — mirroring `audio_source::"play_request_id"` —
rather than touching Box2D directly. This is a hard requirement, not just
style consistency: **Box2D is not internally thread-safe** (unlike
miniaudio, which `audio_manager` relies on for genuine concurrent access),
so no `b2*` call may ever happen outside `physics_manager`'s own stepping.
`vec2 velocity` is the read-only counterpart, overwritten every step from
`b2Body_GetLinearVelocity()` for observability/scripting — a plain write to
it is inert. `set_linear_velocity()` writes it too, so a script that changes
one axis and keeps the other (`set_linear_velocity(run, rb.velocity.y)`) does
not take back a jump requested earlier in the same frame, or in a frame
without a physics step.

**Mirrored objects.** A transform with a negative determinant does not tell
which axis was mirrored, and a horizontal flip read as a vertical one turns
the body upside down. `split_transform()` takes the signs from the pose's own
scale, and a mirrored parent as one more horizontal flip; the collider's
offset is mirrored with the object. A shape is rebuilt when its object is
mirrored or turned back while playing.

## `physics_manager` (`src/physics/physics_manager.hpp/.cpp`)

Per-session singleton (mirrors `asset_manager`/`scene_manager`/
`event_manager`/`editor_manager`/`audio_manager`), registered
`"__GeniePhysicsManager"`, reachable as `genie::context::physics_manager`.
Constructed via `physics_manager::instantiate(event_manager_ptr)`, taking the
session's `event_manager` as a constructor dependency so collision/trigger
events can be published as they're discovered.

**Solver threads.** Worlds can solve on a `physics_task_pool` shared by
the manager's worlds, through Box2D's task callbacks (`"physics.workers"`,
`set_workers()`; serial by default). Results do not depend on the count
(spec/59_main_loop_performance/DESIGN.md section 4.3).

**One `b2WorldId` per scene, not per session.** `scene_manager` can hold
several independent scenes at once; unlike audio's single mixed output,
there's no reason to co-simulate unrelated scenes in one Box2D world. Each
scene gets its own world, created lazily on first `tick()`/`debug_step()` for
that scene name. A volume scene splits further: one world per level, or per
depth row in the vertical plane, created as bodies need them
(spec/54_tilemap_levels/DESIGN.md section 3.4, D4). Every scene `scene_manager` currently has loaded is
simulated exactly once per frame — see `update_session()`'s doc comment
(`src/server/session_tick.cpp`) — regardless of whether zero, one, or
several `Viewport`s currently display it.

**Fixed timestep, decoupled from the render framerate.** `physics_manager`
keeps its own `std::chrono::steady_clock`-based accumulator per scene and
steps Box2D in fixed steps, by default 1/60 s (`b2World_Step(world, 1.0f/60.0f, 4)`,
matching [hello.html](https://box2d.org/documentation/hello.html)'s own
recommended `timeStep`/`subStepCount`), capped at 5/60 s per `tick()` call to
avoid a stall turning into a catch-up spiral. Time over the cap is dropped, not
owed: the scene slows down for that frame instead of running too fast
afterwards, which went on even while the game was paused. `tick()` is the real per-frame
hook, called once per loaded scene from `update_session()`
(`src/server/session_tick.cpp`), right before `audio_manager->tick()` (so
a body that moved this frame is already at its post-step position by the time
audio reads `world_transform()` for spatialization) — `update_session()` is
called once per frame regardless of render mode, so every scene-scoped
manager's relative tick order is identical under both Forward and Deferred.
`debug_step(scene&,
float dt_seconds)` is a test-only entry point that steps once, immediately,
by an exact `dt_seconds`, bypassing the accumulator entirely — every
behavioral test in `genie_physics_tests` uses this instead of real sleeping.

**Slow frames.** One `tick()` simulates at most 5/60 s. What a longer frame needs
beyond that is dropped, so the game runs slower for a moment: kept in the
accumulator, it would pile up below 12 frames a second and go on moving bodies
after the game was paused.

**Step rate.** `"physics.step_rate"` (config, so a project's settings) or
`set_step_rate()` sets the steps a second. It exists for small, fast bodies.
Box2D finds contacts once a step, so the error in the direction of a hit grows
with the distance moved in a step: with 4 sub-steps, a ball that moves 58 % of its
width per step is deflected by up to 34 degrees wrong, 2 % by less than 1. More
sub-steps do not help, and Box2D's bullet flag only stops tunnelling: slower hits
stay wrong. The measurements are in `examples/billiards/docs/NOTES.md`.

**Body lifecycle**, per fixed sub-step (`run_one_step()`), mirroring
`audio_manager::tick()`'s shape (spec/59_main_loop_performance/DESIGN.md
section 4.1 for the per-tick split):
1. **Sync.** The first step of a tick runs the full `sync_pre_step()`: it
   visits every `RigidbodyComponent`/`TriggerComponent` of the visible layers
   (`scene::for_each_component()`). A newly-seen rigidbody object gets
   a body created from its **current world transform** (position + rotation
   from `world_transform()`, not `pose_component`'s local fields — Box2D
   bodies are top-level, not parented) and its `rigidbody_component` fields;
   an already-tracked one gets its material/body fields re-applied
   unconditionally (cheap and simple — see Known limitations) and any new
   velocity/impulse command applied via the request-id comparison; a body
   whose object changed slice moves to that slice's world. The same pass
   rebuilds `world_state::current_objects` (`key_t -> object*`), used
   later to resolve a sensor event back to an `object&` (see Trigger
   volumes), records each tracked body's object and component, and stores
   `scene::component_generation()`. Later steps of the same tick run the
   light `sync_step()` over those records (requests, materials, remote
   bodies, triggers) unless the generation changed (an event handler added
   or removed objects) or a floor agent changed level, which run the full
   sync again. A slice change made by an event handler between steps
   applies at the next tick.
2. `event_manager::dispatch({"before_physics"_key})` — immediately before
   stepping, giving other systems a defined checkpoint to react right before
   this exact sub-step.
3. `b2World_Step()`.
4. `sync_post_step()` writes back the bodies Box2D reports moved
   (`b2World_GetBodyEvents()`: every awake body, and a body once more in the
   step it falls asleep): post-step position/rotation into `pose_component`
   via its dirty-tracking setters (so quad-tree culling stays correct,
   `spec/07_rendering/DESIGN.md`) and velocity into
   `rigidbody_component::"velocity"`. Static and remote bodies are skipped.
   A sleeping body costs nothing; if something moved its pose meanwhile,
   the next full sync writes the body's pose back over it, so a body's pose
   still always follows its body.
5. Any previously-tracked object the full sync didn't visit is evicted —
   self-healing, mirroring `audio_manager`'s identical eviction of stale
   `live_sources`, no cooperation needed from any object-removal code path.
6. `publish_contact_events()` / `publish_sensor_events()` (see Collision
   events, Trigger volumes).

**Coordinate conventions.** genie's world is Y-down, matching screen space —
the opposite of Box2D's own `b2DefaultWorldDef()` gravity assumption, `{0,
-10}` (Y-up). `physics_manager` overrides this to `{0, +10}` per world so a
`Dynamic` body actually falls down the screen. Rotation needs no such
correction: both `transform2d::from_trs()`/`compose()` and Box2D's
`b2Rot`/`b2MakeRot` build the same standard `[[c,-s],[s,c]]` matrix, so
`b2Body_GetRotation()` → `b2Rot_GetAngle()` (radians) feeds directly into
`pose_component::set_rotation()` with no sign flip. A body's initial rotation
is recovered from its world transform the same way: `atan2(m10, m00)`.

**Scale is baked into the shape at body-creation time, not tracked live.**
Box2D bodies are rigid (position + rotation only, no live non-uniform
scale). At creation, `physics_manager` extracts the object's current world
scale as the two composite-matrix column lengths (`sqrt(m00² + m10²)`,
`sqrt(m01² + m11²)`) — exact for the rotation+scale compositions
`from_trs()`/`compose()` ever produce — and pre-multiplies it into the box
half-extents / circle radius passed to `b2MakeBox()`/`b2CreateCircleShape()`.
See Known limitations.

**Body → object-id resolution via Box2D's own `userData`.** Both
`b2BodyDef`/`b2ShapeDef` carry a `void* userData`, expressly for this
purpose. `object::"id"` (a `bison::key_t`, i.e. a `uint32_t` hash) is packed
directly into that pointer at creation
(`reinterpret_cast<void*>(static_cast<std::uintptr_t>(id.id))`) — safe on
every genie target (all 64-bit) — giving contact/sensor-event resolution an
O(1) lookup with no separate reverse map to maintain.

### Tilemap bodies

Each `tilemap_component` with `"collision"` on gets one static body, its
shapes built in world space per 16 × 16 chunk from the tiles' `collision`
property (`None`, `Full`, `RampLeft`, `RampRight`, with `ramp_heights`;
`Sprite`, the tile image's atlas collider) by
the pure `tilemap_chunk_collision()` (`src/scene/tilemap_collision`):
`Full` runs merge into rectangles and continuing ramps into one polygon, so bodies roll
along without catching on tile seams. In a vertical scene the shapes of a
row that still meet (a wall on a floor face, two chunks) keep the parts of
their sides that a neighbour covers (`covered_sides`); the pre-solve callback
drops a contact with a covered part or corner (`seam_contact()`), on which a
body pushed against a wall would hang. Once per tick, before the step, a
chunk whose revision (or the tileset's) changed is rebuilt; repainting at
run time takes effect on the next step. A map whose config inputs, height
and `tilemap_component::revision()` all equal the previous tick's is skipped
in O(1) (spec/59_main_loop_performance/DESIGN.md section 4.2). Contacts name
the tilemap object.
`set_asset_manager()` lets the manager resolve tilesets itself. See
[spec/30_tilemaps/DESIGN.md](../30_tilemaps/DESIGN.md) section 5.3.

### Test-only introspection

`debug_live_body_count(scene&)`, `debug_live_trigger_count(scene&)`,
`debug_tilemap_shape_count(scene&, key_t)`, `debug_tilemap_chunk_builds(scene&)`,
`debug_tilemap_skips(scene&)`, `debug_bodies_written(scene&)` —
mirror `audio_manager`'s `debug_*` hooks exactly, same "test-only, not part
of the real gameplay API" contract.

## Ray casting

Game logic needs to ask what lies along a line: ground and wall checks, line
of sight, hitscan weapons.

```cpp
struct ray_cast_options {
  bison::key_t ignore_object{0U};  // usually the caster itself
  bool include_triggers = false;
  std::optional<int32_t> slice;    // one level or depth row
  bool all_slices = false;
};
struct ray_cast_hit {
  bison::key_t object_id;
  vec2 point;      // world units
  vec2 normal;     // unit length, out of the surface hit
  float distance;  // from `from`
};
std::optional<ray_cast_hit> ray_cast(scene& sc, vec2 from, vec2 to,
                                     const ray_cast_options& options = {}) const;
```

- Returns the **closest** hit on the segment `from`-`to`, over rigidbody
  shapes of every body type, tilemap collision shapes (the tilemap object's
  id) and, on request, trigger sensors.
- A shape containing `from` is not reported (Box2D ignores initial overlap).
- Each level or depth row is a Box2D world of its own. A cast looks in `slice`; when
  unset, in the world of `ignore_object`'s body, and only without one in every world.
  Casting everywhere by default let a platformer's hero stand on scenery behind it,
  which its body could not touch. `all_slices` (scripts: `all_levels`) asks for it.
- No hit, a zero-length segment, or a scene without a physics world yet (before
  its first physics tick) gives `std::nullopt`.
- It sees the world as of the last physics step: an object moved or created
  since then is where that step left it.
- Filtering uses `b2World_CastRay()` with a callback, not
  `b2World_CastRayClosest()`, which cannot skip the ignored object or sensors.
- Threading: call with the session write lock held (script callbacks, extension
  hooks and RMI methods), never from a thread that can run during a step.
- Scripts and RMI clients get the same query as a bison method `ray_cast` on
  `__GeniePhysicsManager`, shaped like `nav_manager`'s `find_path`:
  parameters `scene`, `from_x`, `from_y`, `to_x`, `to_y`, optional `ignore`
  (object) and `include_triggers`; the result always holds `hit`, `object_id`,
  `x`, `y`, `normal_x`, `normal_y` and `distance`.

**`circle_cast(scene, from, to, radius, options)`** is the same query for a
moving circle (`b2World_CastShape()`), for the path of a ball or a character. The
result adds `centre`, where the circle stops. Box2D reports a shape touched at the
start without a normal; the callback derives it, and counts the shape only if the
circle moves into it, so a cast can start at the end of the last one. Scripts and
RMI: method `circle_cast`, with `centre_x`/`centre_y`.

`options.layers` (scripts: `layers`) limits a cast to shapes on some
[collision layers](#collision-layers).

Not included: returning every hit, and casts of other shapes.

## Collision layers

`"collision_layer"` and `"collides_with"` on `rigidbody_component` and
`trigger_component` become Box2D's category and mask bits; two shapes touch
when each one's list has the other's layer.

- **Names, declared by the project** (setting `"physics.layers"`), rather than bit
  numbers or a matrix: a scene file reads well, an unknown name is a warning, and
  an object can change what it touches while playing, which a project-wide matrix
  cannot express. `collision_layers` (`src/physics/collision_layers.hpp`) maps
  them; names are at most 32.
- **`Default`** always exists and holds tilemaps; an empty list means everything, so
  a project without layers behaves as before. `None` touches nothing.
- **Reserved bits:** bit 1 marks ramp blocks (spec/54_tilemap_levels 3.4), which
  belong to `Default` in lists; bit 63 is in every mask, so that a cast, whose category
  it is, also meets shapes that touch nothing.
- A changed field is applied at the next step, compared as strings with the ones last
  applied. A tile sprite's shapes take the filter of their object's rigidbody.

## Units and gravity

- A vertical scene falls with its `"gravity"`, checked every step. Floor-plane
  worlds keep the fixed 10 along +y, as before: top-down bodies set `"gravity_scale"` 0.
- `"physics.units_per_meter"` sets Box2D's `b2SetLengthUnitsPerMeter()`: its tolerances,
  the speed at which overlaps are resolved (3 metres a second) and the
  speed limit (400) are lengths. With 1 in a pixel game a hero landing at 200 units a
  second is pushed out of the ground over most of a second. It is
  global to the process and must precede the worlds, so it is a project setting read
  with the first scene, not a field of a scene. The default stays 1: existing
  games are tuned to it.

## Collision events

Box2D computes contact begin/end-touch events internally
(`b2ShapeDef::enableContactEvents`, set unconditionally `true` for every
rigidbody shape — there is no per-rigidbody opt-out field). After each
`b2World_Step()`, `physics_manager` drains `b2World_GetContactEvents()`'s
begin/end arrays and, for each, resolves both shapes' object ids (via
`userData`) and publishes a `"collision_begin"_key`/`"collision_end"_key`
event **per side** through `event_manager::send()` — `source_id` = one
object's id, `params["other_id"]` = the other's; a begin event also has
`"speed"` (the approach speed before the solver, from the manifold), `"point"` and
`"normal"` (out of the other object) — so each object's own
subscribers see the collision from their own point of view (generic pub/sub
mechanism: `spec/08_events/DESIGN.md`). This is what makes collision detection a
genie-level, script-visible feature rather than an internal solver detail.

`event_manager::dispatch()` is caller-driven and never invoked implicitly by
`send()`, and no other genie call site dispatches a physics-specific
channel, so `physics_manager` also dispatches
`{"collision_begin"_key, "collision_end"_key}` itself, immediately after
sending, right within the same `tick()`/`debug_step()` call. Without this, a
queued collision event would sit undelivered forever.

## Wiring

`genie::context` holds `physics_manager_ptr physics_manager`;
`genie::context::attach_managers()`/`find_manager()` construct/
special-case it exactly like the other session services (`spec/05_server/DESIGN.md`),
right after `audio_manager` (so it can take the
already-constructed `event_manager` as a dependency). `register_engine_classes()`
registers `rigidbody_component`/`trigger_component` in the component block
and `physics_manager` in the manager block, after `audio_manager`.

## Known limitations

- **Runtime `pose_component` scale changes after body creation don't affect
  an already-created collider.** Scale is baked into the shape once, at
  creation — Box2D has no live non-uniform-scale concept for a rigid body. A
  script that rescales an object with an existing live body will see its
  render quad resize but its collider stay the original size. A
  trigger's sensor follows its fields and scale.
- **Only `"Box"`/`"Circle"` bodies.** A body tracks one Box2D shape; triggers
  may be polygons and splines. Box2D's capsules, segments and chains are not
  exposed as component fields.
- **`rigidbody_component`'s material fields are re-applied unconditionally
  every sub-step rather than change-detected.** Cheap and simple, but means a
  script mutating `"friction"` (etc.) takes effect on the very next sub-step,
  not necessarily the same render frame it was written in.
- **`bison::key_t`'s width vs. `void*`** — the `userData`-packing trick is
  safe on every current genie target (`hash_t = uint32_t`), but a future
  64-bit-hash `key_t` would need a fallback (an explicit reverse map) to keep
  working.

## Trigger volumes (`trigger_component`)

A trigger is a shape that detects overlap without ever producing a collision
*response* — the "invisible pickup zone" / "damage hitbox" /
"level-transition volume" pattern. Box2D v3's primitive for this is a
**sensor shape** (`b2ShapeDef::isSensor`), which generates its own begin/
end-touch overlap events (`b2World_GetSensorEvents()`) completely separate
from the ordinary contact/collision-response system. `trigger_component`
(`src/scene/trigger_component.hpp/.cpp`, a `component` per
`spec/04_scene_graph/DESIGN.md`) and `physics_manager` create/track/simulate a
dedicated sensor body for it, alongside — not instead of — a
`rigidbody_component`'s ordinary body.

**Fields**: the shape fields (spec/74_shapes/DESIGN.md section 3.2), `Box`,
`Circle`, `Polygon` or closed `Spline`, one sensor shape per convex piece of at
most 8 corners. Enter and exit are counted per pair of objects, so passing
between pieces is neither; a changed shape rebuilds the sensor. There is no
`"body_type"` or material fields: a trigger is always a sensor, never
something the solver applies forces to, so density/friction/restitution/
gravity_scale/damping are all meaningless for it. Like `rigidbody_component`,
it holds zero live engine state — no `b2BodyId` on the component itself;
`physics_manager` tracks live trigger bodies in their own map
(`world_state::triggers`), independent of `world_state::bodies`.

**A trigger's dedicated body is always `b2_staticBody`, and position sync
runs the *opposite* direction from a rigidbody's.** A `Dynamic`/`Kinematic`
rigidbody's body is simulated by Box2D and synced *back* into
`pose_component` every sub-step. A trigger has no mass and is never something
Box2D computes a position for — its owning object's `pose_component` (itself
possibly script/animation-driven, not physics-driven) is always the
authority, so `physics_manager` instead calls `b2Body_SetTransform()` to push
the object's *current* `world_transform()` onto the trigger's body, every
sub-step. `b2Body_SetTransform()` is documented as "fairly expensive" (a
teleport, re-scanning the broad-phase), so this is skipped whenever the
transform hasn't changed since the last sub-step (a plain float comparison,
no Box2D call) — most triggers in a typical scene are stationary zones, not
moving objects, unlike `rigidbody_component`'s material fields, which
unconditionally reapply every sub-step regardless of change (an accepted
cost there because those are cheap setters, not a documented-expensive
teleport).

**An object needs no `RigidbodyComponent` to have a trigger** — the two are
tracked in `physics_manager`'s own independent maps
(`world_state::bodies`/`::triggers`), both keyed by `object::"id"`, so a pure
"zone" object with only a `TriggerComponent` works exactly like the common
pickup/level-transition-volume case, and an object may carry *both*
components at once (their own independent bodies, e.g. a player's solid
rigidbody plus a separate "hurtbox" trigger) without either interfering with
the other.

**Both sides of an overlap are notified through two independent,
complementary paths** — this is what makes a trigger different from a plain
`"collision_begin"`/`"collision_end"` contact, which only ever goes through
`event_manager`:

1. **Direct bison method calls**, in-process, no RMI/event_manager involved:
   `physics_manager` calls `"on_enter"_key`/`"on_exit"_key` (params:
   `"other_id"` (`key_t`)) on *both* the object carrying the
   `TriggerComponent` and the object whose shape entered/exited it, via
   plain `bison::dynamic::call()`. Neither object is required to define
   these methods — `physics_manager` checks `findMethod()` first and
   silently skips the call if absent, so this is opt-in per object, not a
   contract every `object` must implement. An object "registers" for the
   callback the same way any bison object gains a method: a scripted
   `object` subclass adding `on_enter`/`on_exit` via `addMethod()` in its own
   `register_*()` function (`object.hpp`'s "Subclassing for
   scripting/extension" section), or a one-off per-instance
   `obj.addMethod("on_enter"_key, method{...})` call with no subclass at
   all.
2. **`event_manager` channels** — `"trigger_enter"_key`/`"trigger_exit"_key`,
   one event per side (`source_id` = one object's id, `params["other_id"]` =
   the other's), published and dispatched by `physics_manager` the same way
   (and at the same point) `"collision_begin"`/`"collision_end"` are. For
   code that isn't either object itself (a HUD, a quest tracker) but still
   wants to react to one specific object entering/exiting a trigger, via
   `event_manager::subscribe()` (`spec/08_events/DESIGN.md`).

Both paths fire from the same resolved pair of object ids, computed once per
overlap — neither is "the" source of truth over the other; an object can use
either, both, or neither.

**Both shapes of an overlap must have `enableSensorEvents` set** — Box2D's
own requirement (not just the sensor side) — so `create_body()`'s rigidbody
shapes also set `shape_def.enableSensorEvents = true` unconditionally, the
same way `enableContactEvents` is always on: otherwise an ordinary rigidbody
shape would be invisible to any trigger's sensor query, silently.

**Resolving a sensor/visitor shape id back to an `object&`** (needed for the
bison method call, not just the event's `source_id`/`other_id` `key_t`
values) reuses the same pattern `sync_pre_step()`/`sync_post_step()` use to
avoid a `scene::find_object()` dependency: `world_state` holds a
`current_objects` map (`key_t -> object*`), rebuilt every `sync_pre_step()`
call from the same tree walk that creates/resyncs bodies and triggers, and
consulted later in the same step when sensor events are drained.

**Sensor-vs-sensor overlap deduplication.** Box2D's sensor system runs each
registered sensor shape's own independent query, so two overlapping
`TriggerComponent`s each report the *same* physical overlap from their own
side: one `b2SensorBeginTouchEvent` with `(sensor=A, visitor=B)`, a second
with `(sensor=B, visitor=A)`. Naively processing both would call
`on_enter`/send `"trigger_enter"` **twice** per side instead of once.
`publish_sensor_events()` deduplicates by unordered object-id pair (a
combined `uint64_t` key, min id in the low 32 bits, max in the high 32)
within one step's batch, separately for begin and end, so each overlap —
trigger-vs-trigger or trigger-vs-ordinary-rigidbody alike — notifies each
side exactly once. A trigger overlapping an ordinary (non-sensor) shape only
ever produces the one event Box2D's sensor system generates for it in the
first place, so the dedup set is a no-op there; it only actually collapses
anything in the trigger-vs-trigger case.

Which shapes it notices follows its [collision layers](#collision-layers).

## See also

- [../04_scene_graph/DESIGN.md](../04_scene_graph/DESIGN.md) — the `component`/`object` pattern
  `rigidbody_component`/`trigger_component` follow, and `pose_component`'s
  dirty-tracking setters used to sync simulated positions back to the scene.
- [../08_events/DESIGN.md](../08_events/DESIGN.md) — the `event_manager` pub/sub
  mechanism used to publish collision and trigger events.

## Vertical-plane scenes

A volume scene with `"physics_plane"` `Vertical` simulates (x, -height) with
one filter bit per depth row:
[../55_side_view/DESIGN.md](../55_side_view/DESIGN.md) section 3.4.
