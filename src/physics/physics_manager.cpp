// MIT License © 2026 Binary Dice Games
/// @file physics_manager.cpp
/// @brief Registers and implements the per-session Box2D simulation driver.
//
// The sole translation unit that includes <box2d/box2d.h> -- see
// physics_manager.hpp's pimpl note.
#include <box2d/box2d.h>
#include <box2d/math_functions.h>

#include "src/physics/physics_manager.hpp"

#include "src/scene/layer.hpp"
#include "src/scene/object.hpp"
#include "src/scene/pose_component.hpp"
#include "src/scene/rigidbody_component.hpp"
#include "src/scene/scene.hpp"

#include <chrono>
#include <cmath>
#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace bdg::genie {

using namespace bdg::bison;

namespace {

// Box2D docs' own recommended pattern (matches hello.html's own loop):
// a fixed sub-step, decoupled from the render framerate.
constexpr float kFixedTimeStep = 1.0f / 60.0f;
constexpr int kSubStepCount = 4;
// Caps how many fixed steps one tick() call may take, so a long stall (a
// debugger pause, a slow frame) doesn't force a burst of catch-up steps
// that itself takes even longer -- the classic "spiral of death."
constexpr int kMaxStepsPerTick = 5;

// genie's world is Y-down, matching screen space (see
// render_viewport_forward()'s to_screen() comment,
// src/imgui/genie_ui_renderer.cpp) -- the opposite of Box2D's own
// b2DefaultWorldDef() gravity, {0, -10} (a Y-up assumption). Flip the sign
// so a Dynamic body falls down the screen, not up through it.
constexpr float kDefaultGravityY = 10.0f;

b2BodyType body_type_of(key_t type) {
  if (type.id == "Dynamic"_key.id)
    return b2_dynamicBody;
  if (type.id == "Kinematic"_key.id)
    return b2_kinematicBody;
  return b2_staticBody;
}

// Packs object::"id" (a 32-bit bison::key_t hash) into Box2D's void*
// userData, so a contact event's shape can be resolved back to an object id
// with no separate reverse map (DESIGN.md §14.4). Safe on every genie
// target (all 64-bit) since key_t::id is a uint32_t.
void* pack_id(key_t id) {
  return reinterpret_cast<void*>(static_cast<std::uintptr_t>(id.id));
}

key_t unpack_id(void* p) {
  return key_t{static_cast<hash_t>(reinterpret_cast<std::uintptr_t>(p))};
}

key_t scene_key(const scene& sc) {
  return key_t{sc.get_as<std::string>("name"_key, "")};
}

// atan2(m10, m00) recovers the rotation angle from a transform2d built by
// from_trs()/compose() (both only ever combine rotation + scale, never an
// independent shear) -- see extract_scale()'s sibling doc note.
float extract_rotation_radians(const transform2d& t) {
  return std::atan2(t.m10, t.m00);
}

// Column lengths recover the (possibly non-uniform) world scale baked into
// a transform2d -- exact for the rotation+scale compositions from_trs()/
// compose() ever produce (DESIGN.md §14.4's scale-baking design decision).
vec2 extract_scale(const transform2d& t) {
  return {std::sqrt(t.m00 * t.m00 + t.m10 * t.m10), std::sqrt(t.m01 * t.m01 + t.m11 * t.m11)};
}

struct tracked_body {
  b2BodyId body{};
  b2ShapeId shape{};
  b2BodyType type = b2_staticBody;
  std::int32_t last_velocity_request_id = 0;
  std::int32_t last_impulse_request_id = 0;
};

struct world_state {
  b2WorldId world{};
  float accumulator = 0.0f;
  std::chrono::steady_clock::time_point last_tick;
  bool has_last_tick = false;
  std::unordered_map<key_t, tracked_body, key_t, key_t> bodies;
};

void create_body(world_state& state, object& obj, rigidbody_component& rb, key_t obj_id) {
  transform2d world = obj.world_transform();
  vec2 scale = extract_scale(world);

  b2BodyDef body_def = b2DefaultBodyDef();
  body_def.type = body_type_of(rb.get_as<key_t>("body_type"_key, "Static"_key));
  body_def.position = {world.tx, world.ty};
  body_def.rotation = b2MakeRot(extract_rotation_radians(world));
  body_def.gravityScale = rb.get_as<float>("gravity_scale"_key, 1.0f);
  body_def.linearDamping = rb.get_as<float>("linear_damping"_key, 0.0f);
  body_def.angularDamping = rb.get_as<float>("angular_damping"_key, 0.0f);
  body_def.motionLocks.angularZ = rb.get_as<bool>("fixed_rotation"_key, false);
  body_def.userData = pack_id(obj_id);

  b2BodyId body = b2CreateBody(state.world, &body_def);

  b2ShapeDef shape_def = b2DefaultShapeDef();
  shape_def.density = rb.get_as<float>("density"_key, 1.0f);
  shape_def.material.friction = rb.get_as<float>("friction"_key, 0.6f);
  shape_def.material.restitution = rb.get_as<float>("restitution"_key, 0.0f);
  // Always on: collision detection is the point of this integration (DESIGN.md
  // §14.5) -- there's no per-rigidbody opt-out field in this iteration.
  shape_def.enableContactEvents = true;
  shape_def.userData = pack_id(obj_id);

  tracked_body tb;
  tb.body = body;
  tb.type = body_def.type;
  // Seed request-id tracking from the field's *current* value, not 0, so a
  // pending command written before this body existed isn't immediately
  // (re-)applied the instant it's created -- only a genuinely new command
  // (bumped after creation) triggers resync_body()'s apply-once branch.
  tb.last_velocity_request_id = rb.get_as<std::int32_t>("velocity_request_id"_key, 0);
  tb.last_impulse_request_id = rb.get_as<std::int32_t>("impulse_request_id"_key, 0);

  if (rb.get_as<key_t>("shape"_key, "Box"_key).id == "Circle"_key.id) {
    float radius = rb.get_as<float>("radius"_key, 0.5f) * std::max(scale.x, scale.y);
    b2Circle circle{{0.0f, 0.0f}, radius};
    tb.shape = b2CreateCircleShape(body, &shape_def, &circle);
  } else {
    float half_w = 0.5f * rb.get_as<float>("width"_key, 1.0f) * scale.x;
    float half_h = 0.5f * rb.get_as<float>("height"_key, 1.0f) * scale.y;
    b2Polygon box = b2MakeBox(half_w, half_h);
    tb.shape = b2CreatePolygonShape(body, &shape_def, &box);
  }

  state.bodies.emplace(obj_id, tb);
}

// Re-applies rigidbody_component's material/body fields unconditionally
// every tick (cheap and simple -- DESIGN.md §14.7 open item), and consumes
// any new set_linear_velocity()/apply_linear_impulse() command since the
// last tick via the monotonic request-id idiom (DESIGN.md §14.3). Never
// called outside physics_manager's own stepping -- Box2D is not internally
// thread-safe.
void resync_body(tracked_body& tb, rigidbody_component& rb) {
  b2Shape_SetDensity(tb.shape, rb.get_as<float>("density"_key, 1.0f), /*updateBodyMass=*/true);
  b2Shape_SetFriction(tb.shape, rb.get_as<float>("friction"_key, 0.6f));
  b2Shape_SetRestitution(tb.shape, rb.get_as<float>("restitution"_key, 0.0f));

  b2Body_SetGravityScale(tb.body, rb.get_as<float>("gravity_scale"_key, 1.0f));
  b2Body_SetLinearDamping(tb.body, rb.get_as<float>("linear_damping"_key, 0.0f));
  b2Body_SetAngularDamping(tb.body, rb.get_as<float>("angular_damping"_key, 0.0f));
  b2MotionLocks locks{false, false, rb.get_as<bool>("fixed_rotation"_key, false)};
  b2Body_SetMotionLocks(tb.body, locks);

  auto velocity_request_id = rb.get_as<std::int32_t>("velocity_request_id"_key, 0);
  if (velocity_request_id != tb.last_velocity_request_id) {
    float vx = rb.get_as<float>("pending_velocity_x"_key, 0.0f);
    float vy = rb.get_as<float>("pending_velocity_y"_key, 0.0f);
    b2Body_SetLinearVelocity(tb.body, {vx, vy});
    tb.last_velocity_request_id = velocity_request_id;
  }

  auto impulse_request_id = rb.get_as<std::int32_t>("impulse_request_id"_key, 0);
  if (impulse_request_id != tb.last_impulse_request_id) {
    float ix = rb.get_as<float>("pending_impulse_x"_key, 0.0f);
    float iy = rb.get_as<float>("pending_impulse_y"_key, 0.0f);
    b2Body_ApplyLinearImpulseToCenter(tb.body, {ix, iy}, /*wake=*/true);
    tb.last_impulse_request_id = impulse_request_id;
  }
}

// Walks every RigidbodyComponent in the scene (skipping invisible layers,
// mirroring audio_manager::tick()'s identical traversal/visibility rule),
// creating or resyncing its live body, then evicts any previously-tracked
// object this walk didn't visit (self-healing, mirrors
// audio_manager::tick()'s eviction of stale live_sources -- no cooperation
// needed from object-removal code anywhere in genie).
void sync_pre_step(scene& sc, world_state& state) {
  std::unordered_set<key_t, key_t, key_t> seen_ids;
  sc.for_each_layer_ordered([&](key_t, layer& lyr) {
    if (!lyr.get_as<bool>("visible"_key, true))
      return;
    lyr.for_each_descendant([&](object& obj) {
      auto* rb = dynamic_cast<rigidbody_component*>(obj.find_component("RigidbodyComponent"_key));
      if (!rb)
        return;
      key_t obj_id = obj.get_as<key_t>("id"_key, key_t{0U});
      seen_ids.insert(obj_id);
      auto it = state.bodies.find(obj_id);
      if (it == state.bodies.end())
        create_body(state, obj, *rb, obj_id);
      else
        resync_body(it->second, *rb);
    });
  });

  for (auto it = state.bodies.begin(); it != state.bodies.end();) {
    if (!seen_ids.count(it->first)) {
      b2DestroyBody(it->second.body);
      it = state.bodies.erase(it);
    } else {
      ++it;
    }
  }
}

// Writes each Dynamic/Kinematic body's post-step position/rotation back
// into its owning object's pose_component (via the same dirty-tracking
// setters the editor/gizmo use, so quad-tree culling stays correct) and
// its observed velocity into the rigidbody_component's read-only
// "velocity_x"/"velocity_y" fields. Static bodies never move in Box2D, so
// they're skipped -- a static body's pose_component position is never
// overwritten by physics_manager (DESIGN.md §14.7 open item).
//
// Walks the scene tree directly (the same for_each_layer_ordered() +
// for_each_descendant() traversal sync_pre_step() uses -- mirrors
// audio_manager::tick() doing two full scene walks per tick, one for
// listener discovery and one for sources) rather than resolving
// state.bodies' object ids via scene::find_object(), since that index is
// only populated by an explicit reindex_objects() call a hand-built (not
// scene::load()-deserialized) scene may never have made.
void sync_post_step(scene& sc, world_state& state) {
  sc.for_each_layer_ordered([&](key_t, layer& lyr) {
    if (!lyr.get_as<bool>("visible"_key, true))
      return;
    lyr.for_each_descendant([&](object& obj) {
      auto* rb = dynamic_cast<rigidbody_component*>(obj.find_component("RigidbodyComponent"_key));
      if (!rb)
        return;
      key_t obj_id = obj.get_as<key_t>("id"_key, key_t{0U});
      auto it = state.bodies.find(obj_id);
      if (it == state.bodies.end())
        return;
      tracked_body& tb = it->second;
      if (tb.type == b2_staticBody)
        return;

      b2Vec2 velocity = b2Body_GetLinearVelocity(tb.body);
      (*rb)["velocity_x"_key] = velocity.x;
      (*rb)["velocity_y"_key] = velocity.y;

      if (auto* pose = dynamic_cast<pose_component*>(obj.find_component("PoseComponent"_key))) {
        b2Vec2 position = b2Body_GetPosition(tb.body);
        b2Rot rotation = b2Body_GetRotation(tb.body);
        pose->set_position(position.x, position.y);
        pose->set_rotation(b2Rot_GetAngle(rotation));
      }
    });
  });
}

// Drains this step's begin/end-touch contact events (DESIGN.md §14.5) and
// publishes a "collision_begin"/"collision_end" event per side (source_id
// = one object's id, params["other_id"] = the other's) -- what makes
// collision detection a genie-level, script-visible feature rather than an
// internal solver detail. Also dispatches those two channels itself right
// after sending: `event_manager::dispatch()` is caller-driven and never
// invoked implicitly by `send()`, and no other genie call site dispatches a
// physics-specific channel, so without this a queued collision event would
// sit undelivered forever. A no-op if @p events is null (mirrors every
// other `gs.event_manager`-guarded call site).
void publish_contact_events(world_state& state, event_manager* events) {
  if (!events)
    return;

  auto send_pair = [&](key_t channel, b2ShapeId shape_a, b2ShapeId shape_b) {
    key_t id_a = unpack_id(b2Body_GetUserData(b2Shape_GetBody(shape_a)));
    key_t id_b = unpack_id(b2Body_GetUserData(b2Shape_GetBody(shape_b)));
    events->send(channel, id_a, dynamic_ptr{key_t{0U}, {{"other_id"_key, field{id_b}}}});
    events->send(channel, id_b, dynamic_ptr{key_t{0U}, {{"other_id"_key, field{id_a}}}});
  };

  b2ContactEvents contact_events = b2World_GetContactEvents(state.world);
  for (int i = 0; i < contact_events.beginCount; ++i) {
    const b2ContactBeginTouchEvent& evt = contact_events.beginEvents[i];
    send_pair("collision_begin"_key, evt.shapeIdA, evt.shapeIdB);
  }
  for (int i = 0; i < contact_events.endCount; ++i) {
    const b2ContactEndTouchEvent& evt = contact_events.endEvents[i];
    send_pair("collision_end"_key, evt.shapeIdA, evt.shapeIdB);
  }

  events->dispatch({"collision_begin"_key, "collision_end"_key});
}

// One fixed Box2D step: resync live bodies from scene state, dispatch the
// "before_physics" drain point (DESIGN.md §11's already-anticipated
// channel) immediately before stepping, step, then sync results back and
// publish collision events.
void run_one_step(world_state& state, event_manager* events, scene& sc, float dt) {
  sync_pre_step(sc, state);
  if (events)
    events->dispatch({"before_physics"_key});
  b2World_Step(state.world, dt, kSubStepCount);
  sync_post_step(sc, state);
  publish_contact_events(state, events);
}

} // namespace

// ── impl ──────────────────────────────────────────────────────────────────────

struct physics_manager::impl {
  std::unordered_map<key_t, world_state, key_t, key_t> worlds;

  world_state& world_for(key_t scene_name) {
    auto it = worlds.find(scene_name);
    if (it != worlds.end())
      return it->second;
    b2WorldDef def = b2DefaultWorldDef();
    def.gravity = {0.0f, kDefaultGravityY};
    world_state state;
    state.world = b2CreateWorld(&def);
    return worlds.emplace(scene_name, std::move(state)).first->second;
  }

  ~impl() {
    for (auto& [name, state] : worlds)
      b2DestroyWorld(state.world);
  }
};

// ── construction ──────────────────────────────────────────────────────────────

physics_manager_ptr physics_manager::instantiate(event_manager_ptr events) {
  return std::make_shared<physics_manager>(
      dynamic::instantiate("genie"_key, "__GeniePhysicsManager"_key), std::move(events));
}

physics_manager::physics_manager(dynamic&& base, event_manager_ptr events)
    : dynamic(std::move(base)), events_(std::move(events)), impl_(std::make_unique<impl>()) {}

physics_manager::~physics_manager() = default;

// ── tick() / debug_step() ────────────────────────────────────────────────────

void physics_manager::step_scene(scene& sc, float total_dt) {
  world_state& state = impl_->world_for(scene_key(sc));
  state.accumulator += total_dt;
  int steps = 0;
  while (state.accumulator >= kFixedTimeStep && steps < kMaxStepsPerTick) {
    run_one_step(state, events_.get(), sc, kFixedTimeStep);
    state.accumulator -= kFixedTimeStep;
    ++steps;
  }
}

void physics_manager::tick(scene& sc) {
  auto now = std::chrono::steady_clock::now();
  world_state& state = impl_->world_for(scene_key(sc));

  float total_dt = 0.0f;
  if (state.has_last_tick)
    total_dt = std::chrono::duration<float>(now - state.last_tick).count();
  state.last_tick = now;
  state.has_last_tick = true;

  step_scene(sc, total_dt);
}

void physics_manager::debug_step(scene& sc, float dt_seconds) {
  world_state& state = impl_->world_for(scene_key(sc));
  run_one_step(state, events_.get(), sc, dt_seconds);
}

// ── introspection ─────────────────────────────────────────────────────────────

std::size_t physics_manager::debug_live_body_count(scene& sc) const {
  auto it = impl_->worlds.find(scene_key(sc));
  return it == impl_->worlds.end() ? 0 : it->second.bodies.size();
}

vec2 physics_manager::debug_body_position(scene& sc, key_t object_id) const {
  auto world_it = impl_->worlds.find(scene_key(sc));
  if (world_it == impl_->worlds.end())
    return {};
  auto body_it = world_it->second.bodies.find(object_id);
  if (body_it == world_it->second.bodies.end())
    return {};
  b2Vec2 p = b2Body_GetPosition(body_it->second.body);
  return {p.x, p.y};
}

float physics_manager::debug_body_rotation(scene& sc, key_t object_id) const {
  auto world_it = impl_->worlds.find(scene_key(sc));
  if (world_it == impl_->worlds.end())
    return 0.0f;
  auto body_it = world_it->second.bodies.find(object_id);
  if (body_it == world_it->second.bodies.end())
    return 0.0f;
  return b2Rot_GetAngle(b2Body_GetRotation(body_it->second.body));
}

// ── registration ──────────────────────────────────────────────────────────────

void register_physics_manager() {
  auto proto = dynamic_ptr{"__GeniePhysicsManager"_key, {}};
  (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("Physics Manager"));
  (*proto)[dynamic::CLASS].addAttribute(
      attr<Description>("Per-session Box2D simulation driver: steps every scene's physics world in "
                        "fixed sub-steps, syncs RigidbodyComponent bodies with their owning objects' "
                        "PoseComponent, and publishes collision_begin/collision_end events."));
  dynamic::addClass("genie"_key, std::move(proto));
}

} // namespace bdg::genie
