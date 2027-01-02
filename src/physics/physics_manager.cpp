// MIT License © 2026 Binary Dice Games
/// @file physics_manager.cpp
/// @brief Registers and implements the per-session Box2D simulation driver.
//
// The sole translation unit that includes <box2d/box2d.h> -- see
// physics_manager.hpp's pimpl note.
#include <box2d/box2d.h>
#include <box2d/math_functions.h>

#include "src/config/config.hpp"
#include "src/logging/genie_log.hpp"
#include "src/math/field_vector_view.hpp"

#include "src/physics/collision_layers.hpp"
#include "src/physics/physics_manager.hpp"
#include "src/physics/physics_task_pool.hpp"

#include "src/scene/building_index.hpp"
#include "src/scene/floor_agent_component.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/object.hpp"
#include "src/scene/ref_param.hpp"
#include "src/scripting/script_attributes.hpp"
#include "src/scene/pose_component.hpp"
#include "src/scene/rigidbody_component.hpp"
#include "src/scene/scene.hpp"
#include "src/scene/shown_image.hpp"
#include "src/scene/sprite_component.hpp"
#include "src/scene/block_shape.hpp"
#include "src/scene/tilemap_collision.hpp"
#include "src/scene/tilemap_component.hpp"
#include "src/scene/trigger_component.hpp"
#include "src/assets/asset_manager.hpp"
#include "src/assets/atlas_asset.hpp"
#include "src/assets/tileset_asset.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstring>
#include <map>
#include <cmath>
#include <cstdint>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <thread>
#include <unordered_map>
#include <set>
#include <span>
#include <unordered_set>
#include <utility>

namespace bdg::genie {

using namespace bdg::bison;

namespace {

// Box2D docs' own recommended pattern (matches hello.html's own loop):
// a fixed sub-step, decoupled from the render framerate.
/// Steps a second without a `"physics.step_rate"`, and the rates it may have.
constexpr int32_t kDefaultStepRate = 60;
constexpr int32_t kMinStepRate = 30;
constexpr int32_t kMaxStepRate = 7680;
constexpr int kSubStepCount = 4;
// Caps how much time one tick() call may simulate, so a long stall (a
// debugger pause, a slow frame) doesn't force a burst of catch-up steps
// that itself takes even longer -- the classic "spiral of death." What a
// stall needs beyond it is dropped: the game runs slower for a moment.
constexpr float kMaxSecondsPerTick = 5.0f / 60.0f;

// genie's world is Y-down, matching screen space (see
// view_2d::to_screen() and spec/07_rendering/DESIGN.md's "Clip-space orientation",
// src/imgui/genie_ui_renderer.cpp) -- the opposite of Box2D's own
// b2DefaultWorldDef() gravity, {0, -10} (a Y-up assumption). Flip the sign
// so a Dynamic body falls down the screen, not up through it.
// Floor-plane scenes only: a vertical one has its own, `scene::gravity()`.
constexpr float kFloorGravityY = 10.0f;

b2BodyType body_type_of(key_t type) {
  if (type.id == "Dynamic"_key.id)
    return b2_dynamicBody;
  if (type.id == "Kinematic"_key.id)
    return b2_kinematicBody;
  return b2_staticBody;
}

// Packs object::"id" (a 32-bit bison::key_t hash) into Box2D's void*
// userData, so a contact event's shape can be resolved back to an object id
// with no separate reverse map (spec/11_physics/DESIGN.md's "`physics_manager`"
// section). Safe on every genie target (all 64-bit) since key_t::id is a
// uint32_t.
void* pack_id(key_t id) {
  return reinterpret_cast<void*>(static_cast<std::uintptr_t>(id.id));
}

key_t unpack_id(void* p) {
  return key_t{static_cast<hash_t>(reinterpret_cast<std::uintptr_t>(p))};
}

key_t scene_key(const scene& sc) {
  return key_t{sc.get_as<std::string>("name"_key, "")};
}

/// @brief The value of `"restitution_combine"` as a Box2D user material: the
///        order says which of two different ones is used, the highest.
uint64_t combine_of(key_t mode) {
  if (mode == "Average"_key)
    return 1;
  if (mode == "Multiply"_key)
    return 2;
  if (mode == "Minimum"_key)
    return 3;
  return 0; // Maximum, Box2D's own rule
}

float combine_restitution(float a, uint64_t mode_a, float b, uint64_t mode_b) {
  switch (std::max(mode_a, mode_b)) {
    case 1:
      return 0.5f * (a + b);
    case 2:
      return a * b;
    case 3:
      return std::min(a, b);
    default:
      return std::max(a, b);
  }
}

// query_static_overlap()'s b2World_OverlapAABB callback state -- stops at
// the first hit ("any overlap", not "every overlap").
struct overlap_query_result {
  bool found = false;
  b2BodyId body{};
};

bool overlap_callback(b2ShapeId shape_id, void* context) {
  auto* result = static_cast<overlap_query_result*>(context);
  result->found = true;
  result->body = b2Shape_GetBody(shape_id);
  return false;
}

// ray_cast()'s b2World_CastRay callback state: the closest accepted hit.
struct ray_query {
  const ray_cast_options* options = nullptr;
  std::optional<ray_cast_hit> hit;
  float fraction = 1.0f;
};

float ray_callback(b2ShapeId shape_id, b2Pos point, b2Vec2 normal, float fraction, void* context) {
  auto* query = static_cast<ray_query*>(context);
  const key_t id = unpack_id(b2Shape_GetUserData(shape_id));
  const bool ignored = query->options->ignore_object.id != 0U && id.id == query->options->ignore_object.id;
  // A hit of another slice's world may already be closer.
  if (query->hit && fraction >= query->fraction)
    return query->fraction;
  // A zero fraction is initial overlap: the ray starts inside the shape.
  if (fraction == 0.0f || ignored || (b2Shape_IsSensor(shape_id) && !query->options->include_triggers))
    return -1.0f; // filter out and carry on
  query->fraction = fraction;
  query->hit = ray_cast_hit{id, {static_cast<float>(point.x), static_cast<float>(point.y)}, {normal.x, normal.y}};
  return fraction; // clip the ray: later hits must be closer
}

// circle_cast()'s b2World_CastShape callback state.
struct circle_query {
  const ray_cast_options* options = nullptr;
  vec2 from;
  vec2 direction; ///< Unit length.
  float radius = 0.0f;
  std::optional<circle_cast_hit> hit;
  float fraction = 1.0f;
};

float circle_callback(b2ShapeId shape_id, b2Pos point, b2Vec2 normal, float fraction, void* context) {
  auto* query = static_cast<circle_query*>(context);
  const key_t id = unpack_id(b2Shape_GetUserData(shape_id));
  if (query->hit && fraction >= query->fraction)
    return query->fraction;
  if ((query->options->ignore_object.id != 0U && id.id == query->options->ignore_object.id) ||
      (b2Shape_IsSensor(shape_id) && !query->options->include_triggers))
    return -1.0f; // filter out and carry on
  const vec2 at{static_cast<float>(point.x), static_cast<float>(point.y)};
  vec2 n{normal.x, normal.y};
  if (fraction == 0.0f) {
    // It starts on this shape. One it only touches stops it when it moves into
    // it; one it is deep inside of, or leaves, does not.
    n = query->from - at;
    const float distance = std::sqrt(n.x * n.x + n.y * n.y);
    if (distance < 0.9f * query->radius)
      return -1.0f;
    n = n * (1.0f / distance);
    if (n.x * query->direction.x + n.y * query->direction.y > -1e-3f)
      return -1.0f;
  }
  query->fraction = fraction;
  query->hit = circle_cast_hit{{id, at, n}, {}};
  return fraction; // clip the cast: later hits must be closer
}

/// @brief The rotation and signed scale baked into a world transform.
struct rotation_scale {
  float rotation = 0.0f; ///< Radians.
  vec2 scale;            ///< Negative where the object is mirrored.
};

/// @brief Splits @p t, @p obj's world transform, exact for the rotation+scale
///        compositions from_trs()/compose() ever produce.
///
/// A mirrored transform alone does not tell which axis was mirrored, and a
/// horizontal flip read as a vertical one turns the body upside down. So the
/// pose's own signs decide; a mirrored parent adds a horizontal flip.
rotation_scale split_transform(const object& obj, const transform2d& t) {
  const pose_component* pose = obj.pose();
  const vec2 own = pose ? pose->scale() : vec2{1.0f, 1.0f};
  float sx = own.x < 0.0f ? -1.0f : 1.0f;
  const float sy = own.y < 0.0f ? -1.0f : 1.0f;
  if ((t.m00 * t.m11 - t.m01 * t.m10) * sx * sy < 0.0f)
    sx = -sx;
  return {std::atan2(sx * t.m10, sx * t.m00), {sx * std::hypot(t.m00, t.m10), sy * std::hypot(t.m01, t.m11)}};
}

/// @brief Whether @p obj's pose mirrors it, as bits: 1 horizontally, 2 vertically.
int mirror_of(const object& obj) {
  const pose_component* pose = obj.pose();
  if (!pose)
    return 0;
  const vec2 scale = pose->scale();
  return (scale.x < 0.0f ? 1 : 0) | (scale.y < 0.0f ? 2 : 0);
}

/// @brief The collision layer fields a shape's filter was made from.
struct layer_filter {
  std::string layer, collides_with;
  collision_filter filter;
};

struct tracked_body {
  int32_t slice = 0; ///< The world it is simulated in (`slice_of()`).
  b2BodyId body{};
  b2ShapeId shape{};
  b2BodyType type = b2_staticBody;
  bool remote = false; ///< kinematic replica of another app's body (spec/39_networking)
  std::int32_t last_velocity_request_id = 0;
  std::int32_t last_impulse_request_id = 0;
  std::int32_t last_position_request_id = 0;
  /// The material and damping fields `resync_body()` last applied: a
  /// setter runs only when its field changed
  /// (spec/59_main_loop_performance/DESIGN.md section 4.3).
  struct applied_material {
    float density, friction, restitution, gravity_scale, linear_damping, angular_damping;
    bool fixed_rotation;
    key_t restitution_combine;
  };
  std::optional<applied_material> material;
  layer_filter layers;
  /// The facing a `"Sprite"` shape was built for, or `std::nullopt` for any
  /// other shape (`resync_shape()`).
  std::optional<facing> shape_facing;
  int mirror = 0; ///< `mirror_of()` its object when the shape was built.
  /// `world_state::sync_pass` of the last `sync_pre_step()` that saw it.
  std::uint64_t seen_pass = 0;
  /// The object and component the body was last synced from by
  /// `sync_pre_step()`; valid while the scene's component generation is
  /// the one recorded in `world_state::synced_generation`.
  object* obj = nullptr;
  rigidbody_component* rb = nullptr;
  /// The plane position (x, and y or, in a vertical scene, the pose's z) and
  /// rotation `write_back()` last wrote to the pose, so `sync_pre_step()` can
  /// tell a sleeping body's pose was moved by someone else
  /// (spec/59_main_loop_performance/DESIGN.md section 4.1).
  bool has_written = false;
  float written_x = 0.0f;
  float written_y = 0.0f;
  float written_rotation = 0.0f;
  /// While its floor agent stands on a ramp, a copy of the body in the world
  /// of the ramp's other level (spec/54_tilemap_levels DESIGN 3.4), so it
  /// meets both levels' walls and bodies; null otherwise.
  b2BodyId companion = b2_nullBodyId;
  int32_t companion_slice = 0;
  /// The body's position and velocity before the step, for
  /// `merge_companions()`.
  b2Vec2 pre_position{};
  b2Vec2 pre_velocity{};
};

/// @brief Destroys @p tb's body and its ramp companion, if any.
void destroy_tracked_body(tracked_body& tb) {
  if (b2Body_IsValid(tb.companion))
    b2DestroyBody(tb.companion);
  tb.companion = b2_nullBodyId;
  b2DestroyBody(tb.body);
}

// A trigger's dedicated Box2D body is always static -- its position is
// driven *from* the scene graph (object::world_transform()), never
// computed by Box2D's own solver (spec/11_physics/DESIGN.md's "Trigger volumes"
// section). last_position/last_rotation is what it was last re-synced to, so
// resync_trigger_body() can skip b2Body_SetTransform() -- documented as "fairly
// expensive" -- when the owning object hasn't actually moved since the previous
// sub-step.
struct tracked_trigger {
  int32_t slice = 0;
  std::uint64_t seen_pass = 0; ///< As `tracked_body::seen_pass`.
  object* obj = nullptr; ///< As `tracked_body::obj`.
  const trigger_component* tr = nullptr;
  b2BodyId body{};
  std::vector<b2ShapeId> shapes; ///< One per convex piece of its shape.
  layer_filter layers;
  vec2 last_position{};
  float last_rotation = 0.0f;
  vec2 scale{};                    ///< What `shapes` were built with.
  std::uint32_t shape_revision = 0; ///< As `scale`.
};

/// @brief The sensor overlaps of one pair of objects.
struct trigger_overlap {
  key_t id_a, id_b;
  /// Overlapping pairs of (sensor shape, visitor shape): several when a
  /// trigger has pieces, both are triggers, or a body has a companion.
  std::set<std::pair<std::uint64_t, std::uint64_t>> shapes;
  bool inside = false; ///< "on_enter" was sent, "on_exit" not yet.
};

// A tilemap's static body (spec/30_tilemaps/DESIGN.md section 5.3): one
// body at the world origin whose shapes are the tile collision polygons in
// world space, kept per chunk so a repaint rebuilds only that chunk.
// config_stamp covers what invalidates every chunk at once (tileset
// identity/revision, the object's world transform, friction/restitution).
struct tracked_tilemap {
  std::map<int32_t, b2BodyId> bodies; ///< one static body per slice world
  uint64_t config_stamp = 0;
  std::map<std::pair<int32_t, int32_t>, std::vector<b2ShapeId>> chunk_shapes;
  std::map<std::pair<int32_t, int32_t>, uint64_t> chunk_revisions;
  /// Memo of everything the map's collision was last synced from: the config
  /// inputs, its height and `tilemap_component::revision()`. Equal on the next
  /// tick means nothing changed and the map is skipped in O(1)
  /// (spec/59_main_loop_performance/DESIGN.md section 4.2).
  uint64_t sync_memo = 0;
  bool has_sync_memo = false;
};

/// @brief The collision of a `TileSpriteComponent` (spec/56_scene_grid
///        DESIGN 3.5): its tiles' shapes on the object's rigidbody body, or
///        on a static body of its own that follows the pose.
struct tracked_tile_sprite {
  b2BodyId body{};    ///< The body the shapes are on.
  bool own = false;   ///< `body` is ours (the object has no rigidbody).
  int32_t slice = 0;  ///< The world an own body is in.
  uint64_t stamp = 0; ///< Tiles, tileset, scale and material the shapes were built from.
  std::vector<b2ShapeId> shapes;
};

/// @brief A block of a tilemap in a floor-plane world, to tell how high its
///        surface is (spec/71_block_shapes DESIGN 6.1).
struct solid_block {
  transform2d to_cells;               ///< World to the map's cells.
  tile_coord cell;
  const block_shape* shape = nullptr; ///< In the shape cache, which outlives every world.
  float base = 0.0f;                  ///< World height of its level.

  /// World height of the surface nearest to world point @p p.
  float surface(vec2 p, float level_height) const {
    if (!shape->walkable || (shape->covers & kCoversTop))
      return base + shape->top * level_height;
    const vec2 local = to_cells.apply(p) - vec2{static_cast<float>(cell.x), static_cast<float>(cell.y)};
    const vec2 at{std::clamp(local.x, 0.001f, 0.999f), std::clamp(local.y, 0.001f, 0.999f)};
    for (int i = 0; i <= 10; ++i) // toward the middle until over the shape
      if (const auto h = shape->height_at(at + (vec2{0.5f, 0.5f} - at) * (static_cast<float>(i) * 0.1f)))
        return base + *h * level_height;
    return base + shape->top * level_height;
  }
};

/// @brief The parts of a tile box's sides that touch another box of its
///        tilemap: a body never meets them, only the seam where they begin.
struct covered_sides {
  vec2 low, high; ///< The box itself; Box2D's AABB is wider.
  /// Stretches along the left, right, top and bottom side, in world units.
  std::array<std::vector<std::pair<float, float>>, 4> stretches;
};

/// @brief What the pre-solve callback reads. Written between steps only; the
///        solver's threads read it.
struct contact_rules {
  /// The shapes of one-way platforms (`b2StoreShapeId`).
  std::unordered_set<uint64_t> one_way;
  std::unordered_map<uint64_t, covered_sides> seams; ///< By `b2StoreShapeId`.
  std::unordered_map<uint64_t, solid_block> blocks; ///< By `b2StoreShapeId`.
  /// World height of the feet of each floor agent's body (`b2StoreBodyId`).
  std::unordered_map<uint64_t, float> agents;
  float level_height = 32.0f;
  /// A body rising slower than this counts as resting on its platform.
  float resting_speed = 0.05f;
};

bool one_way_pre_solve(b2ShapeId a, b2ShapeId b, b2Vec2 normal, const contact_rules& rules);

/// @brief Whether a contact of a tile box is only with a seam: its side is
///        covered by its neighbours wherever the other shape is, or its corner
///        lies in a flat run of boxes. Without this, a body pushed against a
///        wall hangs on the box below, whose top it overlaps by the solver's
///        slop.
bool seam_contact(b2ShapeId a, b2ShapeId b, b2Vec2 normal, const contact_rules& rules) {
  constexpr float kAlongAxis = 0.99f;
  for (const bool first : {true, false}) {
    const auto it = rules.seams.find(b2StoreShapeId(first ? a : b));
    if (it == rules.seams.end())
      continue;
    const covered_sides& box = it->second;
    const auto covered = [&](int side, float low, float high) {
      const auto& stretches = box.stretches[side];
      return std::any_of(stretches.begin(), stretches.end(),
          [&](const auto& s) { return s.first <= low && high <= s.second; });
    };
    const b2Vec2 out = first ? normal : b2Vec2{-normal.x, -normal.y};
    const int side_x = out.x < 0.0f ? 0 : 1, side_y = out.y < 0.0f ? 2 : 3;
    const b2AABB other = b2Shape_GetAABB(first ? b : a);
    if (std::abs(out.x) > kAlongAxis) {
      const float low = std::max(box.low.y, other.lowerBound.y), high = std::min(box.high.y, other.upperBound.y);
      return low <= high && covered(side_x, low, high);
    }
    if (std::abs(out.y) > kAlongAxis) {
      const float low = std::max(box.low.x, other.lowerBound.x), high = std::min(box.high.x, other.upperBound.x);
      return low <= high && covered(side_y, low, high);
    }
    const vec2 corner{out.x < 0.0f ? box.low.x : box.high.x, out.y < 0.0f ? box.low.y : box.high.y};
    return covered(side_x, corner.y, corner.y) || covered(side_y, corner.x, corner.x);
  }
  return false;
}

/// @brief Box2D pre-solve: one-way platforms, and blocks, which a floor agent
///        walks onto when their surface is no more than a step up. @p context
///        is a `contact_rules`.
bool pre_solve(b2ShapeId a, b2ShapeId b, b2Pos, b2Vec2 normal, void* context) {
  const auto& rules = *static_cast<const contact_rules*>(context);
  if (seam_contact(a, b, normal, rules))
    return false;
  auto block = rules.blocks.find(b2StoreShapeId(a));
  const bool first = block != rules.blocks.end();
  if (!first)
    block = rules.blocks.find(b2StoreShapeId(b));
  if (block == rules.blocks.end())
    return one_way_pre_solve(a, b, normal, rules);
  const b2BodyId body = b2Shape_GetBody(first ? b : a);
  const auto feet = rules.agents.find(b2StoreBodyId(body));
  if (feet == rules.agents.end())
    return true;
  const b2Vec2 at = b2Body_GetPosition(body);
  return block->second.surface({at.x, at.y}, rules.level_height) >
      feet->second + (kBlockStepLevels + 1e-3f) * rules.level_height;
}

/// @brief Box2D pre-solve of a one-way platform (spec/55_side_view DESIGN
///        3.4): only a body coming down onto it, or resting on it, touches it,
///        and only its top: its ends hold nobody back. World y is down.
bool one_way_pre_solve(b2ShapeId a, b2ShapeId b, b2Vec2 normal, const contact_rules& rules) {
  const std::unordered_set<uint64_t>& platforms = rules.one_way;
  const bool first = platforms.count(b2StoreShapeId(a)) != 0;
  if (!first && !platforms.count(b2StoreShapeId(b)))
    return true;
  if ((first ? normal.y : -normal.y) > -0.5f)
    return false; // not out of its top
  const b2ShapeId platform = first ? a : b, other = first ? b : a;
  const float falling = b2Body_GetLinearVelocity(b2Shape_GetBody(other)).y;
  if (falling < -rules.resting_speed)
    return false;
  // Still mostly below the platform when it stops rising: fall back through.
  // The slack covers the platform's thickness and one step's fall.
  const b2AABB box = b2Shape_GetAABB(platform);
  const float slack = (box.upperBound.y - box.lowerBound.y) + std::max(falling, 0.0f) / 30.0f;
  return b2Shape_GetAABB(other).upperBound.y <= box.lowerBound.y + slack;
}

/// @brief One Box2D world: a level (spec/54_tilemap_levels DESIGN 3.4), or a
///        depth row of a vertical-plane scene (spec/55 DESIGN 3.4).
struct slice_world {
  b2WorldId world{};
};

struct world_state {
  /// Threads the worlds solve with (spec/59_main_loop_performance DESIGN
  /// 4.3); null: serial. Owned by `physics_manager::impl`.
  physics_task_pool* pool = nullptr;
  float gravity = kFloorGravityY; ///< Down the simulated plane, world units per second squared.
  /// The project's collision layers. Owned by `physics_manager::impl`.
  collision_layers* layers = nullptr;
  bool vertical = false;      ///< A vertical-plane scene (spec/55); else a world per level.
  /// The scene being stepped, whose grid places objects in slices (set for
  /// the step; may be null outside one).
  const scene* grid = nullptr;
  /// Read by the pre-solve callback; shared so its address survives moves of
  /// the state.
  std::shared_ptr<contact_rules> rules = std::make_shared<contact_rules>();
  float level_height = 32.0f; ///< The scene grid's cell size: world units per level.
  std::map<int32_t, slice_world> slices; ///< created on first use
  std::unordered_set<key_t, key_t, key_t> level_changed; ///< floor agents moved this step
  /// Floor agents standing on a ramp after the last step, with the slices
  /// of the ramp's two levels (low, high): their bodies are simulated in both.
  std::unordered_map<key_t, std::pair<int32_t, int32_t>, key_t, key_t> on_ramp;
  /// A floor agent falling off a ledge (spec/54_tilemap_levels DESIGN 3.2).
  struct fall {
    float speed = 0.0f; ///< Downward, world units per second.
    float from = 0.0f;  ///< The height it started at.
  };
  std::unordered_map<key_t, fall, key_t, key_t> falling;
  /// Fall events of this step: started, and landed with the height fallen.
  std::vector<key_t> fall_started;
  std::vector<std::pair<key_t, float>> landed;
  /// Bodies that have a ramp companion (`tracked_body::companion`).
  std::unordered_set<key_t, key_t, key_t> with_companion;
  std::unordered_map<key_t, tracked_tilemap, key_t, key_t> tilemaps;
  std::unordered_map<key_t, tracked_tile_sprite, key_t, key_t> tile_sprites;
  std::size_t tilemap_chunk_builds = 0;
  std::size_t tilemap_skips = 0; ///< Maps `sync_tilemaps()` skipped by their memo.
  std::size_t bodies_written = 0; ///< Poses `write_back()` wrote (test introspection).
  /// `scene::component_generation()` when `sync_pre_step()` last ran: while
  /// it is unchanged, the tracked objects and components are still attached
  /// and `sync_step()` may use them (spec/59_main_loop_performance/DESIGN.md
  /// section 4.1).
  uint64_t synced_generation = 0;
  bool synced = false;
  /// A floor agent changed level this tick: its bodies must move worlds, so
  /// the next step runs the full sync.
  bool resync_slices = false;
  float accumulator = 0.0f;
  int32_t last_steps = 0; ///< fixed steps the last step_scene() ran
  std::chrono::steady_clock::time_point last_tick;
  bool has_last_tick = false;
  uint64_t clock_generation = 0; ///< last physics_manager::reset_clock() applied
  std::unordered_map<key_t, tracked_body, key_t, key_t> bodies;
  std::unordered_map<key_t, tracked_trigger, key_t, key_t> triggers;
  /// By `unordered_pair_key()`.
  std::unordered_map<std::uint64_t, trigger_overlap> overlaps;
  /// The key in `overlaps` of each overlapping pair of shapes.
  std::map<std::pair<std::uint64_t, std::uint64_t>, std::uint64_t> overlap_of;
  // object ids seen (RigidbodyComponent and/or TriggerComponent) during this
  // step's sync_pre_step() walk, rebuilt every step -- lets
  // publish_sensor_events() resolve a sensor/visitor shape's object id back
  // to a real object& (to call on_enter/on_exit on) without a second full
  // scene-tree walk or a dependency on scene::reindex_objects() having ever
  // been called (mirrors sync_pre_step()/sync_post_step()'s own preference
  // for a direct tree walk over scene::find_object(), see their comments).
  std::unordered_map<key_t, object*, key_t, key_t> current_objects;
  /// Counts `sync_pre_step()` calls: bodies and triggers not stamped with
  /// the current pass are gone from the scene.
  std::uint64_t sync_pass = 0;
  /// Whether an object is a network replica (set for the step; may be null).
  const std::function<bool(const object&)>* is_remote = nullptr;
  /// The session's assets, for `"Sprite"` collider shapes (set for the step;
  /// may be null).
  asset_manager* assets = nullptr;
};

/// @brief The world @p obj is simulated in: its slice by the scene grid's
///        one rule, `scene::slice_of()` (spec/56_scene_grid/DESIGN.md 3.3) --
///        its depth row in a vertical scene, else its level.
int32_t slice_of(const world_state& state, const object& obj) {
  return state.grid ? state.grid->slice_of(obj) : 0;
}

void* enqueue_physics_task(b2TaskCallback* task, void* task_context, void* user_context) {
  return static_cast<physics_task_pool*>(user_context)->enqueue(task, task_context);
}

void finish_physics_task(void* user_task, void* user_context) {
  static_cast<physics_task_pool*>(user_context)->finish(user_task);
}

/// @brief The world of slice @p slice, created on first use.
b2WorldId world_of(world_state& state, int32_t slice) {
  auto [it, inserted] = state.slices.try_emplace(slice);
  if (inserted) {
    b2WorldDef def = b2DefaultWorldDef();
    def.gravity = {0.0f, state.gravity};
    if (state.pool) {
      // The stepping thread is worker 0; Box2D's results do not depend on
      // the count.
      def.workerCount = static_cast<int>(state.pool->thread_count()) + 1;
      def.enqueueTask = enqueue_physics_task;
      def.finishTask = finish_physics_task;
      def.userTaskContext = state.pool;
    }
    it->second.world = b2CreateWorld(&def);
    b2World_SetPreSolveCallback(it->second.world, pre_solve, state.rules.get());
    b2World_SetRestitutionCallback(it->second.world, combine_restitution);
  }
  return it->second.world;
}

/// @brief The filter of a rigidbody or trigger on @p layer that touches
///        @p collides_with; a floor agent passes through ramp blocks, since it
///        climbs them (spec/54_tilemap_levels DESIGN 3.4).
layer_filter make_filter(world_state& state, const object& obj, std::string layer, std::string collides_with) {
  layer_filter out{std::move(layer), std::move(collides_with), {}};
  out.filter = {state.layers->category(out.layer), state.layers->mask(out.collides_with)};
  if (obj.find_component("FloorAgentComponent"_key))
    out.filter.mask &= ~collision_layers::kRampBlocks;
  return out;
}

/// @brief Applies changed layer fields to @p shapes. @return Whether they had
///        changed.
bool resync_filter(world_state& state, const object& obj, layer_filter& now, const std::string& layer,
    const std::string& collides_with, std::span<const b2ShapeId> shapes) {
  if (now.layer == layer && now.collides_with == collides_with)
    return false;
  now = make_filter(state, obj, layer, collides_with);
  for (b2ShapeId shape : shapes) {
    b2Filter filter = b2Shape_GetFilter(shape);
    filter.categoryBits = now.filter.category;
    filter.maskBits = now.filter.mask;
    b2Shape_SetFilter(shape, filter);
  }
  return true;
}

/// @brief @p collider, a circle, scaled with its object (the body itself
///        carries the rotation).
b2Circle scaled_circle(const body_collider& collider, vec2 scale) {
  return {{collider.centre.x * scale.x, collider.centre.y * scale.y}, 
      collider.radius * std::max(std::abs(scale.x), std::abs(scale.y))};
}

/// @brief As `scaled_circle()`, for a box.
b2Polygon scaled_box(const body_collider& collider, vec2 scale) {
  return b2MakeOffsetBox(collider.half.x * std::abs(scale.x), collider.half.y * std::abs(scale.y),
      {collider.centre.x * scale.x, collider.centre.y * scale.y}, b2MakeRot(0.0f));
}

/// @brief Builds @p obj's body and its shape in the world of @p slice;
///        null while a "Sprite" shape waits for its atlas.
b2BodyId build_body(world_state& state, object& obj, rigidbody_component& rb, key_t obj_id, int32_t slice,
    b2ShapeId& shape) {
  // A "Sprite" shape waits for its atlas, so the body is built with it.
  const body_collider collider = rigidbody_collider(obj, rb, state.assets);
  if (collider.pending)
    return b2_nullBodyId;
  transform2d world = plane_transform(obj, state.vertical);
  const auto [rotation, scale] = split_transform(obj, world);

  b2BodyDef body_def = b2DefaultBodyDef();
  body_def.type = body_type_of(rb.get_as<key_t>("body_type"_key, "Static"_key));
  body_def.position = {world.tx, world.ty};
  body_def.rotation = b2MakeRot(rotation);
  body_def.gravityScale = rb.gravity_scale();
  body_def.linearDamping = rb.linear_damping();
  body_def.angularDamping = rb.angular_damping();
  body_def.motionLocks.angularZ = rb.fixed_rotation();
  body_def.userData = pack_id(obj_id);

  b2BodyId body = b2CreateBody(world_of(state, slice), &body_def);

  b2ShapeDef shape_def = b2DefaultShapeDef();
  shape_def.density = rb.density();
  const layer_filter layers = make_filter(state, obj, rb.collision_layer(), rb.collides_with());
  shape_def.filter.categoryBits = layers.filter.category;
  shape_def.filter.maskBits = layers.filter.mask;
  shape_def.material.friction = rb.friction();
  shape_def.material.restitution = rb.restitution();
  shape_def.material.userMaterialId = combine_of(rb.restitution_combine());
  // Always on: collision detection is the point of this integration
  // (spec/11_physics/DESIGN.md's "Collision events" section) -- there's no
  // per-rigidbody opt-out field in this iteration.
  shape_def.enableContactEvents = true;
  // Also always on, so any TriggerComponent's sensor shape can detect this
  // shape entering/exiting it (spec/11_physics/DESIGN.md's "Trigger volumes"
  // section) -- Box2D requires *both* shapes involved in a sensor overlap to
  // have this flag set, not just the sensor side.
  shape_def.enableSensorEvents = true;
  shape_def.userData = pack_id(obj_id);

  if (collider.circle) {
    const b2Circle circle = scaled_circle(collider, scale);
    shape = b2CreateCircleShape(body, &shape_def, &circle);
  } else {
    const b2Polygon box = scaled_box(collider, scale);
    shape = b2CreatePolygonShape(body, &shape_def, &box);
  }
  return body;
}

void create_body(world_state& state, object& obj, rigidbody_component& rb, key_t obj_id) {
  const int32_t slice = slice_of(state, obj);
  b2ShapeId shape{};
  const b2BodyId body = build_body(state, obj, rb, obj_id, slice, shape);
  if (B2_IS_NULL(body))
    return;

  tracked_body tb;
  tb.slice = slice;
  tb.body = body;
  tb.shape = shape;
  tb.type = b2Body_GetType(body);
  tb.layers = make_filter(state, obj, rb.collision_layer(), rb.collides_with());
  // Seed request-id tracking from the field's *current* value, not 0, so a
  // pending command written before this body existed isn't immediately
  // (re-)applied the instant it's created -- only a genuinely new command
  // (bumped after creation) triggers resync_body()'s apply-once branch.
  tb.last_velocity_request_id = rb.velocity_request_id();
  tb.last_impulse_request_id = rb.impulse_request_id();
  tb.last_position_request_id = rb.position_request_id();
  tb.mirror = mirror_of(obj);
  if (rb.get_as<key_t>("shape"_key, "Box"_key) == "Sprite"_key)
    tb.shape_facing = obj.world_facing();
  state.bodies.emplace(obj_id, tb);
}

/// @brief Gives @p tb the shape its object has now, when the object was
///        mirrored or, for a direction set with a collider per direction,
///        turned (spec/64_directional_sprites/DESIGN.md section 4). The body
///        stays, and with it its motion.
void resync_shape(world_state& state, tracked_body& tb, object& obj, const rigidbody_component& rb) {
  const int mirror = mirror_of(obj);
  bool rebuild = mirror != tb.mirror;
  facing now{};
  if (tb.shape_facing) {
    now = obj.world_facing();
    if (now != *tb.shape_facing) {
      auto* sprite = obj.component_as<sprite_component>();
      const shown_sprite_image shown = sprite ? shown_image(obj, *sprite, state.assets) : shown_sprite_image{};
      rebuild = rebuild || (shown.set && !shown.set->same_collider);
    }
  }
  if (rebuild) {
    const body_collider collider = rigidbody_collider(obj, rb, state.assets);
    if (collider.pending)
      return; // reloading: tried again next step
    const vec2 scale = split_transform(obj, plane_transform(obj, state.vertical)).scale;
    if (collider.circle) {
      const b2Circle circle = scaled_circle(collider, scale);
      b2Shape_SetCircle(tb.shape, &circle);
    } else {
      const b2Polygon box = scaled_box(collider, scale);
      b2Shape_SetPolygon(tb.shape, &box);
    }
    b2Body_ApplyMassFromShapes(tb.body);
    // Built again, with the new shape, by sync_companions().
    if (b2Body_IsValid(tb.companion))
      b2DestroyBody(tb.companion);
    tb.companion = b2_nullBodyId;
  }
  tb.mirror = mirror;
  if (tb.shape_facing)
    tb.shape_facing = now;
}

/// @brief Gives @p tt's body the shapes of @p tr at @p scale: a circle, or
///        one polygon per convex piece. None for a shape without an area.
void build_trigger_shapes(tracked_trigger& tt, const trigger_component& tr, key_t obj_id, vec2 scale) {
  for (b2ShapeId shape : tt.shapes)
    b2DestroyShape(shape, /*updateBodyMass=*/false);
  tt.shapes.clear();
  tt.scale = scale;
  tt.shape_revision = tr.shape_revision();

  b2ShapeDef shape_def = b2DefaultShapeDef();
  // A sensor shape generates overlap events but never a collision response
  // (spec/11_physics/DESIGN.md's "Trigger volumes" section) -- both flags are
  // required for enter/exit detection to fire at all; enableSensorEvents alone
  // (without isSensor) is what create_body() sets on ordinary rigidbody shapes,
  // so *they* can be detected by a trigger without themselves acting as one.
  shape_def.isSensor = true;
  shape_def.enableSensorEvents = true;
  shape_def.userData = pack_id(obj_id);
  shape_def.filter.categoryBits = tt.layers.filter.category;
  shape_def.filter.maskBits = tt.layers.filter.mask;

  const shape2d& shape = tr.shape();
  if (!shape.has_area() || scale.x == 0.0f || scale.y == 0.0f)
    return;
  if (shape.kind() == shape_kind::circle) {
    body_collider collider;
    collider.centre = shape.params().offset;
    collider.radius = shape.params().radius;
    const b2Circle circle = scaled_circle(collider, scale);
    tt.shapes.push_back(b2CreateCircleShape(tt.body, &shape_def, &circle));
    return;
  }
  for (const std::vector<vec2>& piece : shape.convex_pieces()) {
    b2Vec2 points[B2_MAX_POLYGON_VERTICES];
    const size_t count = std::min<size_t>(piece.size(), B2_MAX_POLYGON_VERTICES);
    for (size_t i = 0; i < count; ++i)
      points[i] = {piece[i].x * scale.x, piece[i].y * scale.y};
    const b2Hull hull = b2ComputeHull(points, static_cast<int>(count));
    if (hull.count < 3)
      continue; // a sliver
    const b2Polygon polygon = b2MakePolygon(&hull, 0.0f);
    tt.shapes.push_back(b2CreatePolygonShape(tt.body, &shape_def, &polygon));
  }
  if (shape.crosses_itself())
    log_warning(kLogPhysics,
        "the outline of trigger #" + std::to_string(obj_id.id) + " crosses itself, so nothing can enter it");
}

// Creates a trigger's dedicated static sensor body (spec/11_physics/DESIGN.md's
// "Trigger volumes" section) -- always b2_staticBody and always positioned from
// the owning object's *current* world_transform(), the opposite of
// create_body()'s Dynamic/Kinematic bodies (which Box2D's solver moves, later
// synced back into pose_component by sync_post_step()).
void create_trigger_body(world_state& state, object& obj, trigger_component& tr, key_t obj_id) {
  const transform2d world = plane_transform(obj, state.vertical);
  const auto [rotation, scale] = split_transform(obj, world);

  tracked_trigger tt;
  tt.last_position = {world.tx, world.ty};
  tt.last_rotation = rotation;
  tt.slice = slice_of(state, obj);
  tt.layers = make_filter(state, obj, tr.collision_layer(), tr.collides_with());

  b2BodyDef body_def = b2DefaultBodyDef();
  body_def.type = b2_staticBody;
  body_def.position = {world.tx, world.ty};
  body_def.rotation = b2MakeRot(rotation);
  body_def.userData = pack_id(obj_id);
  tt.body = b2CreateBody(world_of(state, tt.slice), &body_def);
  build_trigger_shapes(tt, tr, obj_id, scale);
  state.triggers.emplace(obj_id, std::move(tt));
}

// Re-syncs a trigger's static body to the owning object's *current*
// world_transform() every sub-step, so a trigger volume tracks a
// script/animation-driven object exactly like its render quad does.
// b2Body_SetTransform() is documented as "fairly expensive" (a teleport,
// re-scanning the broad-phase), so this is skipped whenever the transform
// hasn't actually changed since the last sub-step -- unlike
// resync_body()'s unconditional reapply (spec/11_physics/DESIGN.md's "Known
// limitations" section's material-fields entry), most triggers in a typical
// scene are stationary zones, not moving objects. The shapes are built again
// when the trigger's shape or scale changed; publish_sensor_events() keeps
// that from being an exit and an enter.
void resync_trigger_body(world_state& state, tracked_trigger& tt, object& obj, const trigger_component& tr) {
  resync_filter(state, obj, tt.layers, tr.collision_layer(), tr.collides_with(), tt.shapes);
  constexpr float kEpsilon = 1e-5f;
  const transform2d world = plane_transform(obj, state.vertical);
  const vec2 position{world.tx, world.ty};
  const auto [rotation, scale] = split_transform(obj, world);
  if (&tr != tt.tr || tr.shape_revision() != tt.shape_revision || std::abs(scale.x - tt.scale.x) > kEpsilon ||
      std::abs(scale.y - tt.scale.y) > kEpsilon)
    build_trigger_shapes(tt, tr, obj.id(), scale);
  if (std::abs(position.x - tt.last_position.x) <= kEpsilon &&
      std::abs(position.y - tt.last_position.y) <= kEpsilon &&
      std::abs(rotation - tt.last_rotation) <= kEpsilon)
    return;
  b2Body_SetTransform(tt.body, {position.x, position.y}, b2MakeRot(rotation));
  tt.last_position = position;
  tt.last_rotation = rotation;
}

// Re-applies rigidbody_component's material/body fields unconditionally
// every tick (cheap and simple -- see spec/11_physics/DESIGN.md's "Known
// limitations" section), and consumes any new
// set_linear_velocity()/apply_linear_impulse() command since the last tick via
// the monotonic request-id idiom (spec/11_physics/DESIGN.md's
// "`physics_manager`" section). Never called outside physics_manager's own
// stepping -- Box2D is not internally thread-safe.
void resync_body(world_state& state, tracked_body& tb, const object& obj, rigidbody_component& rb) {
  if (resync_filter(state, obj, tb.layers, rb.collision_layer(), rb.collides_with(), {&tb.shape, 1})) {
    // Built again, with the new filter, by sync_companions().
    if (b2Body_IsValid(tb.companion))
      b2DestroyBody(tb.companion);
    tb.companion = b2_nullBodyId;
  }
  const tracked_body::applied_material now{rb.density(), rb.friction(), rb.restitution(), rb.gravity_scale(),
      rb.linear_damping(), rb.angular_damping(), rb.fixed_rotation(), rb.restitution_combine()};
  const auto changed = [&](auto field) { return !tb.material || (*tb.material).*field != now.*field; };
  using m = tracked_body::applied_material;
  if (changed(&m::density))
    b2Shape_SetDensity(tb.shape, now.density, /*updateBodyMass=*/true);
  if (changed(&m::friction))
    b2Shape_SetFriction(tb.shape, now.friction);
  if (changed(&m::restitution))
    b2Shape_SetRestitution(tb.shape, now.restitution);
  if (changed(&m::restitution_combine))
    b2Shape_SetUserMaterial(tb.shape, combine_of(now.restitution_combine));
  if (changed(&m::gravity_scale)) {
    b2Body_SetGravityScale(tb.body, now.gravity_scale);
    if (tb.type == b2_dynamicBody)
      b2Body_SetAwake(tb.body, true); // it may sleep in mid-air, held by nothing
  }
  if (changed(&m::linear_damping))
    b2Body_SetLinearDamping(tb.body, now.linear_damping);
  if (changed(&m::angular_damping))
    b2Body_SetAngularDamping(tb.body, now.angular_damping);
  if (changed(&m::fixed_rotation))
    b2Body_SetMotionLocks(tb.body, b2MotionLocks{false, false, now.fixed_rotation});
  tb.material = now;

  auto velocity_request_id = rb.velocity_request_id();
  if (velocity_request_id != tb.last_velocity_request_id) {
    vec2 pending_velocity = rb.pending_velocity();
    b2Body_SetLinearVelocity(tb.body, {pending_velocity.x, pending_velocity.y});
    tb.last_velocity_request_id = velocity_request_id;
  }

  auto impulse_request_id = rb.impulse_request_id();
  if (impulse_request_id != tb.last_impulse_request_id) {
    vec2 pending_impulse = rb.pending_impulse();
    b2Body_ApplyLinearImpulseToCenter(tb.body, {pending_impulse.x, pending_impulse.y}, /*wake=*/true);
    tb.last_impulse_request_id = impulse_request_id;
  }
}

// Writes a simulated body's velocity and pose back into its object
// (rigidbody "velocity", the pose's position and rotation), and records what
// it wrote so a later sync can tell the pose was moved by someone else.
void write_back(world_state& state, tracked_body& tb) {
  object& obj = *tb.obj;
  b2Vec2 velocity = b2Body_GetLinearVelocity(tb.body);
  tb.rb->observe_velocity(velocity.x, velocity.y);

  auto* pose = obj.pose();
  if (!pose)
    return;
  b2Vec2 position = b2Body_GetPosition(tb.body);
  b2Rot rotation = b2Body_GetRotation(tb.body);
  tb.written_x = position.x;
  tb.written_rotation = b2Rot_GetAngle(rotation);
  if (state.vertical) {
    // The plane's y is height; the object keeps its depth.
    const float parents = height_of(obj) - pose->z();
    pose->set_z(-position.y - parents);
    pose->set_position_rotation(position.x, pose->position().y, tb.written_rotation);
    tb.written_y = pose->z();
  } else {
    pose->set_position_rotation(position.x, position.y, tb.written_rotation);
    tb.written_y = position.y;
  }
  tb.has_written = true;
  ++state.bodies_written;
}

/// @brief Applies a new `teleport()` request: moves the body and its pose.
void apply_teleport(world_state& state, tracked_body& tb, rigidbody_component& rb) {
  const std::int32_t request = rb.position_request_id();
  if (request == tb.last_position_request_id)
    return;
  tb.last_position_request_id = request;
  const vec2 to = rb.pending_position();
  b2Body_SetTransform(tb.body, {to.x, to.y}, b2Body_GetRotation(tb.body));
  if (tb.type != b2_staticBody)
    b2Body_SetAwake(tb.body, true);
  // Built again, at the new place, by sync_companions().
  if (b2Body_IsValid(tb.companion))
    b2DestroyBody(tb.companion);
  tb.companion = b2_nullBodyId;
  write_back(state, tb);
}

/// @brief Takes `"linear_friction"` off every moving `Dynamic` body's speed,
///        for a step of @p dt.
void apply_linear_friction(world_state& state, float dt) {
  for (auto& [id, tb] : state.bodies) {
    if (!tb.rb || tb.remote || tb.type != b2_dynamicBody)
      continue;
    const float friction = tb.rb->linear_friction();
    if (friction <= 0.0f || !b2Body_IsAwake(tb.body))
      continue;
    const b2Vec2 v = b2Body_GetLinearVelocity(tb.body);
    const float speed = std::sqrt(v.x * v.x + v.y * v.y);
    if (speed == 0.0f)
      continue;
    const float keep = std::max(0.0f, 1.0f - friction * dt / speed);
    b2Body_SetLinearVelocity(tb.body, {v.x * keep, v.y * keep});
  }
}

// Whether the pose of @p tb's object still holds what write_back() last put
// there (false before the first write).
bool pose_as_written(const world_state& state, const tracked_body& tb) {
  if (!tb.has_written)
    return false;
  auto* pose = tb.obj->pose();
  if (!pose)
    return true; // nothing to snap back
  const vec3 p = pose->position();
  const float plane_y = state.vertical ? p.z : p.y;
  return p.x == tb.written_x && plane_y == tb.written_y &&
      pose->get_as<float>("rotation"_key, 0.0f) == tb.written_rotation;
}

// Gives @p tb the type it should have now: its "body_type", also when that
// changes while the body exists, which keeps its place and, unless it becomes
// Static, its motion. A network replica's non-Static body
// (spec/39_networking/DESIGN.md section 10.2) is kinematic instead; its
// authority simulates it. Before resync_body(): Box2D ignores a velocity set
// on a static body.
void resync_type(world_state& state, tracked_body& tb, const object& obj, rigidbody_component& rb) {
  const b2BodyType natural = body_type_of(rb.body_type());
  tb.remote = natural != b2_staticBody && state.is_remote && *state.is_remote && (*state.is_remote)(obj);
  const b2BodyType type = tb.remote ? b2_kinematicBody : natural;
  if (type == tb.type)
    return;
  tb.type = type;
  b2Body_SetType(tb.body, type);
  if (type == b2_staticBody)
    rb.observe_velocity(0.0f, 0.0f); // static bodies are not written back
}

// Places a replica's body at the displayed (replicated) pose, moving with the
// replicated velocity, so local contacts with it stay plausible.
void drive_remote_body(world_state& state, tracked_body& tb, object& obj, rigidbody_component& rb) {
  if (!tb.remote)
    return;
  transform2d world = plane_transform(obj, state.vertical);
  b2Body_SetTransform(tb.body, {world.tx, world.ty}, b2MakeRot(split_transform(obj, world).rotation));
  const vec2 velocity = static_cast<vec2>(vec2_field_view(rb["velocity"_key]));
  b2Body_SetLinearVelocity(tb.body, {velocity.x, velocity.y});
}

// Visits every RigidbodyComponent/TriggerComponent in the scene (via
// scene::for_each_component(), which already skips invisible layers --
// mirroring audio_manager::tick()'s identical visibility rule, but sourced
// from each layer's component index instead of a full-tree walk), creating
// or resyncing each one's live body, then evicts any previously-tracked
// object neither pass visited this step (self-healing, mirrors
// audio_manager::tick()'s eviction of stale live_sources -- no cooperation
// needed from object-removal code anywhere in genie). An object may carry
// both components at once -- they're tracked in separate maps via two
// independent for_each_component() passes, so neither creation/eviction
// path short-circuits the other. Also rebuilds state.current_objects
// (spec/11_physics/DESIGN.md's "Trigger volumes" section) so
// publish_sensor_events() can resolve a sensor/visitor shape's object id back
// to a real object& later this same step.
void sync_tile_sprites(scene& sc, world_state& state);

void sync_pre_step(scene& sc, world_state& state) {
  state.current_objects.clear();
  sc.for_each_component<tilemap_component>("TilemapComponent"_key, [&](layer&, object& obj, tilemap_component&) {
    if (state.tilemaps.count(obj.id()))
      state.current_objects[obj.id()] = &obj;
  });
  const std::uint64_t pass = ++state.sync_pass;

  sc.for_each_component<rigidbody_component>(
      "RigidbodyComponent"_key, [&](layer&, object& obj, rigidbody_component& rb) {
        key_t obj_id = obj.id();
        state.current_objects[obj_id] = &obj;
        auto it = state.bodies.find(obj_id);
        if (it != state.bodies.end() && it->second.slice != slice_of(state, obj)) {
          // Moved to another level or row: rebuild the body in that world,
          // keeping its motion.
          const b2Vec2 velocity = b2Body_GetLinearVelocity(it->second.body);
          const float spin = b2Body_GetAngularVelocity(it->second.body);
          const b2BodyType type = it->second.type;
          destroy_tracked_body(it->second);
          state.bodies.erase(it);
          create_body(state, obj, rb, obj_id);
          it = state.bodies.find(obj_id);
          if (it != state.bodies.end() && type != b2_staticBody) {
            b2Body_SetLinearVelocity(it->second.body, velocity);
            b2Body_SetAngularVelocity(it->second.body, spin);
          }
        }
        if (it == state.bodies.end()) {
          create_body(state, obj, rb, obj_id);
          it = state.bodies.find(obj_id);
          if (it == state.bodies.end())
            return; // a "Sprite" shape waiting for its atlas
          resync_type(state, it->second, obj, rb);
        } else {
          resync_type(state, it->second, obj, rb);
          if (!it->second.remote)
            resync_body(state, it->second, obj, rb);
        }
        tracked_body& tb = it->second;
        tb.seen_pass = pass;
        tb.obj = &obj;
        tb.rb = &rb;
        if (!tb.remote)
          apply_teleport(state, tb, rb);
        resync_shape(state, tb, obj, rb);
        drive_remote_body(state, tb, obj, rb);
        // Only moving bodies are written back after a step
        // (sync_post_step()); a sleeping body whose pose someone moved is
        // snapped back to its body, as every step used to do.
        if (tb.type != b2_staticBody && !tb.remote && tb.has_written && !b2Body_IsAwake(tb.body) &&
            !pose_as_written(state, tb))
          write_back(state, tb);
      });

  sc.for_each_component<trigger_component>(
      "TriggerComponent"_key, [&](layer&, object& obj, trigger_component& tr) {
        key_t obj_id = obj.id();
        state.current_objects[obj_id] = &obj;
        auto it = state.triggers.find(obj_id);
        if (it != state.triggers.end() && it->second.slice != slice_of(state, obj)) {
          b2DestroyBody(it->second.body);
          state.triggers.erase(it);
          it = state.triggers.end();
        }
        if (it == state.triggers.end()) {
          create_trigger_body(state, obj, tr, obj_id);
          it = state.triggers.find(obj_id);
        } else {
          resync_trigger_body(state, it->second, obj, tr);
        }
        if (it != state.triggers.end()) {
          it->second.obj = &obj;
          it->second.tr = &tr;
          it->second.seen_pass = pass;
        }
      });

  for (auto it = state.bodies.begin(); it != state.bodies.end();) {
    if (it->second.seen_pass != pass) {
      destroy_tracked_body(it->second);
      it = state.bodies.erase(it);
    } else {
      ++it;
    }
  }

  for (auto it = state.triggers.begin(); it != state.triggers.end();) {
    if (it->second.seen_pass != pass) {
      b2DestroyBody(it->second.body);
      it = state.triggers.erase(it);
    } else {
      ++it;
    }
  }
  // After the bodies: a tile sprite's shapes go on its object's body.
  sync_tile_sprites(sc, state);
  state.synced_generation = sc.component_generation();
  state.synced = true;
  state.resync_slices = false;
}

// The per-step sync between the full ones (spec/59_main_loop_performance/
// DESIGN.md section 4.1): the tracked objects are known to be attached (the
// component generation is unchanged) and nothing moved them between
// worlds, so only what a step can change is applied -- new velocity and
// impulse requests (and the material fields resync_body() always
// reapplies), remote bodies' replicated motion, and triggers following
// objects that moved last step. A slice change made by an event handler
// between steps applies at the next tick's full sync.
void sync_step(world_state& state) {
  for (auto& [id, tb] : state.bodies) {
    if (!tb.obj || !tb.rb)
      continue;
    resync_type(state, tb, *tb.obj, *tb.rb);
    if (!tb.remote) {
      resync_body(state, tb, *tb.obj, *tb.rb);
      apply_teleport(state, tb, *tb.rb);
    }
    resync_shape(state, tb, *tb.obj, *tb.rb);
    drive_remote_body(state, tb, *tb.obj, *tb.rb);
  }
  for (auto& [id, tt] : state.triggers)
    if (tt.obj && tt.tr)
      resync_trigger_body(state, tt, *tt.obj, *tt.tr);
}

uint64_t stamp_mix(uint64_t h, uint64_t v) {
  return h ^ (v + 0x9E3779B97F4A7C15ull + (h << 6) + (h >> 2));
}

uint64_t stamp_float(float f) {
  uint32_t u = 0;
  std::memcpy(&u, &f, sizeof(u));
  return u;
}

void destroy_chunk(contact_rules& rules, tracked_tilemap& tm, const std::pair<int32_t, int32_t>& key) {
  auto it = tm.chunk_shapes.find(key);
  if (it == tm.chunk_shapes.end())
    return;
  for (b2ShapeId shape : it->second) {
    rules.one_way.erase(b2StoreShapeId(shape));
    rules.seams.erase(b2StoreShapeId(shape));
    rules.blocks.erase(b2StoreShapeId(shape));
    if (b2Shape_IsValid(shape))
      b2DestroyShape(shape, /*updateBodyMass=*/false);
  }
  tm.chunk_shapes.erase(it);
}

// Builds/rebuilds every tilemap's static collision body
// (spec/30_tilemaps/DESIGN.md section 5.3): a chunk whose revision changed
// is rebuilt; a changed tileset, transform or material rebuilds them all.
// Runs once per tick, before the sub-steps, since tiles change per frame at
// most. Tilemaps with "collision" off, an unloaded tileset or no collidable
// tiles have no body; tilemaps no longer present are destroyed.
void add_polygons(b2BodyId body, const b2ShapeDef& shape_def, const transform2d& world,
    const std::vector<collision_polygon>& polygons, std::vector<b2ShapeId>& shapes) {
  for (const collision_polygon& poly : polygons) {
    if (poly.size() < 3 || poly.size() > B2_MAX_POLYGON_VERTICES)
      continue;
    b2Vec2 points[B2_MAX_POLYGON_VERTICES];
    for (size_t i = 0; i < poly.size(); ++i) {
      vec2 w = world.apply(poly[i]);
      points[i] = {w.x, w.y};
    }
    b2Hull hull = b2ComputeHull(points, static_cast<int>(poly.size()));
    if (hull.count < 3)
      continue;
    b2Polygon polygon = b2MakePolygon(&hull, 0.0f);
    shapes.push_back(b2CreatePolygonShape(body, &shape_def, &polygon));
  }
}

/// @brief For each of @p polygons, a row's solid ones, the sides its
///        neighbours cover (`covered_sides`), in the space of @p world, which
///        only scales and moves. A polygon that is no upright box covers and
///        has none. The one-way platforms @p planks cover left and right sides
///        only, for a body that walks on from a plank.
std::vector<covered_sides> find_covered_sides(
    const std::vector<collision_polygon>& polygons,
    const std::vector<collision_polygon>& planks,
    const transform2d& world) {
  struct box {
    vec2 low, high;
    size_t index;
  };
  std::vector<covered_sides> out(polygons.size());
  std::vector<box> boxes;
  float widest = 0.0f;
  for (size_t i = 0; i < polygons.size() + planks.size(); ++i) {
    const collision_polygon& polygon = i < polygons.size() ? polygons[i] : planks[i - polygons.size()];
    if (polygon.size() != 4)
      continue;
    box b{world.apply(polygon[0]), world.apply(polygon[0]), i};
    for (const vec2 p : polygon) {
      const vec2 w = world.apply(p);
      b.low = {std::min(b.low.x, w.x), std::min(b.low.y, w.y)};
      b.high = {std::max(b.high.x, w.x), std::max(b.high.y, w.y)};
    }
    const bool upright = std::all_of(polygon.begin(), polygon.end(), [&](vec2 p) {
      const vec2 w = world.apply(p);
      return (w.x == b.low.x || w.x == b.high.x) && (w.y == b.low.y || w.y == b.high.y);
    });
    if (!upright)
      continue;
    widest = std::max(widest, b.high.x - b.low.x);
    boxes.push_back(b);
  }
  std::sort(boxes.begin(), boxes.end(), [](const box& a, const box& b) { return a.low.x < b.low.x; });
  for (const box& b : boxes) {
    if (b.index >= polygons.size())
      continue;
    const float slack = 1e-3f * std::min(b.high.x - b.low.x, b.high.y - b.low.y);
    out[b.index].low = b.low;
    out[b.index].high = b.high;
    auto& stretches = out[b.index].stretches;
    auto it = std::lower_bound(boxes.begin(), boxes.end(), b.low.x - widest - slack,
        [](const box& other, float x) { return other.low.x < x; });
    for (; it != boxes.end() && it->low.x <= b.high.x + slack; ++it) {
      const box& n = *it;
      if (n.index == b.index)
        continue;
      const bool along_y = std::min(n.high.y, b.high.y) > std::max(n.low.y, b.low.y);
      const bool along_x = n.index < polygons.size() && std::min(n.high.x, b.high.x) > std::max(n.low.x, b.low.x);
      // It lies on the line of the side and reaches beyond it.
      if (along_y && n.low.x < b.low.x - slack && n.high.x >= b.low.x - slack)
        stretches[0].push_back({n.low.y, n.high.y});
      if (along_y && n.high.x > b.high.x + slack && n.low.x <= b.high.x + slack)
        stretches[1].push_back({n.low.y, n.high.y});
      if (along_x && n.low.y < b.low.y - slack && n.high.y >= b.low.y - slack)
        stretches[2].push_back({n.low.x, n.high.x});
      if (along_x && n.high.y > b.high.y + slack && n.low.y <= b.high.y + slack)
        stretches[3].push_back({n.low.x, n.high.x});
    }
    // Neighbours side by side cover as one. The ends reach a little further:
    // the other shape overlaps the wall it slides along.
    for (auto& side : stretches) {
      std::sort(side.begin(), side.end());
      std::vector<std::pair<float, float>> merged;
      for (const auto& [from, to] : side)
        if (!merged.empty() && from <= merged.back().second + slack)
          merged.back().second = std::max(merged.back().second, to);
        else
          merged.push_back({from, to});
      for (auto& [from, to] : merged) {
        from -= slack;
        to += slack;
      }
      side = std::move(merged);
    }
  }
  return out;
}

void sync_tilemaps(scene& sc, world_state& state, asset_manager* assets) {
  std::unordered_set<key_t, key_t, key_t> seen;
  sc.for_each_component<tilemap_component>("TilemapComponent"_key, [&](layer&, object& obj, tilemap_component& map) {
    map.bind_owner(obj);
    if (map.tile_sprite() || !map.collision_enabled())
      return; // a tile sprite collides on its object's body: sync_tile_sprites()
    const tileset_asset* ts =
        collision_tileset(map, assets ? map.resolved_tileset(*assets) : map.cached_tileset());
    if (!ts)
      return;
    const key_t obj_id = obj.id();
    seen.insert(obj_id);
    const transform2d world = map.world_transform(ts);
    const float friction = map.get_as<float>("friction"_key, 0.6f);
    const float restitution = map.get_as<float>("restitution"_key, 0.0f);
    uint64_t stamp = 1;
    stamp = stamp_mix(stamp, reinterpret_cast<std::uintptr_t>(ts));
    stamp = stamp_mix(stamp, static_cast<uint64_t>(ts->revision()));
    for (float f : {world.m00, world.m01, world.m10, world.m11, world.tx, world.ty, friction, restitution})
      stamp = stamp_mix(stamp, stamp_float(f));
    const vec2 cell = map.cell_size(ts);
    stamp = stamp_mix(stamp, stamp_float(cell.x));
    stamp = stamp_mix(stamp, stamp_float(cell.y));
    stamp = stamp_mix(stamp, stamp_float(map.wall_thickness()));
    // One path per plane for every map (spec/57_one_tilemap_model DESIGN
    // 3.3): the floor plane collides each level in its own world; the
    // vertical plane collides each depth row in its own.
    const bool slices = state.vertical;
    // The map's own level offsets its tiles' levels.
    const int32_t base = state.vertical ? 0 : map.grid_level(ts);
    stamp = stamp_mix(stamp, static_cast<uint64_t>(static_cast<uint32_t>(base)));
    const float height = slices ? map.grid_elevation(ts) * state.level_height : 0.0f;

    // O(1) memo: the config inputs, the height and the map's own revision
    // (which bumps on every tile change and page switch) -- equal means no
    // chunk can have changed since the last sync.
    uint64_t memo = stamp_mix(stamp, stamp_float(height));
    memo = stamp_mix(memo, map.revision());
    memo = stamp_mix(memo, slices ? 2u : 1u);
    if (auto memo_it = state.tilemaps.find(obj_id);
        memo_it != state.tilemaps.end() && memo_it->second.has_sync_memo && memo_it->second.sync_memo == memo) {
      ++state.tilemap_skips;
      return;
    }
    state.tilemaps[obj_id].sync_memo = memo;
    state.tilemaps[obj_id].has_sync_memo = true;

    if (slices) {
      // One rebuild of every row when anything changes.
      stamp = stamp_mix(stamp, stamp_float(height));
      for (const face_ref& at : map.filled())
        for (tile_coord chunk : map.chunk_coords(std::nullopt, at)) {
          stamp = stamp_mix(stamp, static_cast<uint64_t>(map.chunk_revision(chunk, at)));
          stamp = stamp_mix(stamp, static_cast<uint64_t>(static_cast<uint32_t>(at.level * 16 +
              static_cast<int32_t>(at.face))));
        }
    }

    tracked_tilemap& tm = state.tilemaps[obj_id];
    // The map's static body in slice @p slice's world.
    const auto body_in = [&](int32_t slice) {
      auto [bit, inserted] = tm.bodies.try_emplace(slice);
      if (inserted) {
        b2BodyDef body_def = b2DefaultBodyDef();
        body_def.type = b2_staticBody;
        body_def.userData = pack_id(obj_id);
        bit->second = b2CreateBody(world_of(state, slice), &body_def);
      }
      return bit->second;
    };
    if (tm.config_stamp != stamp) {
      while (!tm.chunk_shapes.empty())
        destroy_chunk(*state.rules, tm, tm.chunk_shapes.begin()->first);
      tm.chunk_revisions.clear();
      tm.config_stamp = stamp;
    }

    b2ShapeDef shape_def = b2DefaultShapeDef();
    shape_def.material.friction = friction;
    shape_def.material.restitution = restitution;
    shape_def.enableContactEvents = true;
    shape_def.enableSensorEvents = true;
    shape_def.userData = pack_id(obj_id);

    std::set<std::pair<int32_t, int32_t>> present;
    if (slices) {
      const std::pair<int32_t, int32_t> key{0, 0};
      present.insert(key);
      if (tm.chunk_shapes.count(key))
        return;
      ++state.tilemap_chunk_builds;
      std::vector<b2ShapeId>& shapes = tm.chunk_shapes[key];
      const transform2d plane{world.m00, 0.0f, 0.0f, world.m11, world.tx, -height};
      for (const slice_collision& slice : tilemap_slice_collision(map, *ts)) {
        const b2BodyId body = body_in(map.row_slice(ts, slice.row));
        std::vector<collision_polygon> solid;
        for (const auto* polygons : {&slice.polygons, &slice.platforms, &slice.walls})
          solid.insert(solid.end(), polygons->begin(), polygons->end());
        std::vector<covered_sides> covered = find_covered_sides(solid, slice.one_way, plane);
        for (size_t i = 0; i < solid.size(); ++i) {
          const auto& sides = covered[i].stretches;
          const bool seams = std::any_of(sides.begin(), sides.end(), [](const auto& s) { return !s.empty(); });
          const size_t before = shapes.size();
          shape_def.enablePreSolveEvents = seams; // see `seam_contact()`
          add_polygons(body, shape_def, plane, {solid[i]}, shapes);
          if (seams && shapes.size() > before)
            state.rules->seams[b2StoreShapeId(shapes.back())] = std::move(covered[i]);
        }
        // Jumped up through from below (see `one_way_pre_solve()`).
        const size_t first = shapes.size();
        shape_def.enablePreSolveEvents = true;
        add_polygons(body, shape_def, plane, slice.one_way, shapes);
        shape_def.enablePreSolveEvents = false;
        for (size_t i = first; i < shapes.size(); ++i)
          state.rules->one_way.insert(b2StoreShapeId(shapes[i]));
      }
      return;
    }
    for (tile_coord chunk : tilemap_level_collision_chunks(map)) {
      const std::pair<int32_t, int32_t> key{chunk.x, chunk.y};
      present.insert(key);
      const uint64_t rev = tilemap_level_collision_revision(map, chunk);
      auto rit = tm.chunk_revisions.find(key);
      if (rit != tm.chunk_revisions.end() && rit->second == rev)
        continue;
      destroy_chunk(*state.rules, tm, key);
      tm.chunk_revisions[key] = rev;
      ++state.tilemap_chunk_builds;
      std::vector<b2ShapeId> shapes;
      // Each level's floors and walls in its own world; a ramp's side
      // guards in its level's world and the one above, since a ramp
      // belongs to both (spec/54_tilemap_levels DESIGN 3.4).
      std::set<int32_t> wall_levels, ramp_levels;
      for (const face_ref& at : map.faces()) {
        if (at.face == tile_face::floor)
          add_polygons(body_in(base + at.level), shape_def, world,
              tilemap_chunk_collision(map, *ts, chunk, {}, at), shapes);
        else if (is_ramp(at.face))
          ramp_levels.insert(at.level);
        else
          wall_levels.insert(at.level);
      }
      // Blocks, each with its height: floor agents step onto low ones
      // (`pre_solve()`).
      for (const int32_t level : map.block_levels()) {
        wall_levels.insert(level); // thin walls with a color
        for (const block_footprint& f : tilemap_chunk_block_collision(map, *ts, chunk, level)) {
          const size_t first = shapes.size();
          shape_def.enablePreSolveEvents = true;
          add_polygons(body_in(base + level), shape_def, world, {f.polygon}, shapes);
          shape_def.enablePreSolveEvents = false;
          transform2d to_cells = inverse_transform(world);
          to_cells.m00 /= cell.x;
          to_cells.m01 /= cell.x;
          to_cells.tx /= cell.x;
          to_cells.m10 /= cell.y;
          to_cells.m11 /= cell.y;
          to_cells.ty /= cell.y;
          for (size_t i = first; i < shapes.size(); ++i)
            state.rules->blocks[b2StoreShapeId(shapes[i])] = {to_cells, f.cell, f.shape,
                static_cast<float>(base + level) * state.level_height};
        }
      }
      for (const building_footprint& f : tilemap_chunk_building_collision(map, *ts, chunk))
        add_polygons(body_in(base + f.level), shape_def, world, {f.polygon}, shapes);
      for (int32_t level : wall_levels)
        add_polygons(body_in(base + level), shape_def, world,
            tilemap_chunk_wall_collision(map, *ts, chunk, 0.0f, level), shapes);
      for (int32_t level : ramp_levels) {
        const auto guards = tilemap_chunk_ramp_guards(map, *ts, chunk, level);
        add_polygons(body_in(base + level), shape_def, world, guards, shapes);
        add_polygons(body_in(base + level + 1), shape_def, world, guards, shapes);
        b2ShapeDef block_def = shape_def;
        block_def.filter.categoryBits = collision_layers::kRampBlocks;
        const auto blocks = tilemap_chunk_ramp_blocks(map, *ts, chunk, level);
        add_polygons(body_in(base + level), block_def, world, blocks, shapes);
        add_polygons(body_in(base + level + 1), block_def, world, blocks, shapes);
      }
      tm.chunk_shapes[key] = std::move(shapes);
    }
    std::vector<std::pair<int32_t, int32_t>> gone;
    for (const auto& [key, shapes] : tm.chunk_shapes)
      if (!present.count(key))
        gone.push_back(key);
    for (const auto& key : gone) {
      destroy_chunk(*state.rules, tm, key);
      tm.chunk_revisions.erase(key);
    }
  });
  for (auto it = state.tilemaps.begin(); it != state.tilemaps.end();) {
    if (!seen.count(it->first)) {
      for (auto& [slice, body] : it->second.bodies)
        b2DestroyBody(body);
      it = state.tilemaps.erase(it);
    } else {
      ++it;
    }
  }
}

/// @brief Destroys @p ts's shapes (when their body still exists) and its own
///        body.
void release_tile_sprite(tracked_tile_sprite& ts) {
  if (b2Body_IsValid(ts.body)) {
    for (b2ShapeId shape : ts.shapes)
      if (b2Shape_IsValid(shape))
        b2DestroyShape(shape, /*updateBodyMass=*/true);
    if (ts.own)
      b2DestroyBody(ts.body);
  }
  ts.shapes.clear();
  ts.body = b2_nullBodyId;
  ts.own = false;
}

// Gives every TileSpriteComponent with collision its tiles' shapes, on the
// object's rigidbody body when it has one (so they move with it), else on a
// static body of its own placed at the object's pose in its slice's world
// (spec/56_scene_grid/DESIGN.md 3.5). Runs every step after the bodies are
// synced, since a body can be rebuilt (a slice change) or the pose moved.
void sync_tile_sprites(scene& sc, world_state& state) {
  std::unordered_set<key_t, key_t, key_t> seen;
  sc.for_each_component<tilemap_component>("TileSpriteComponent"_key, [&](layer&, object& obj, tilemap_component& map) {
    map.bind_owner(obj);
    if (!map.collision_enabled())
      return;
    tileset_asset* ts = state.assets ? map.resolved_tileset(*state.assets) : map.cached_tileset();
    if (!ts || ts->state() != "loaded"_key)
      return;
    const key_t obj_id = obj.id();
    seen.insert(obj_id);
    state.current_objects[obj_id] = &obj;
    tracked_tile_sprite& tracked = state.tile_sprites[obj_id];

    const transform2d world = plane_transform(obj, state.vertical);
    b2BodyId body = b2_nullBodyId;
    collision_filter filter; // its rigidbody's, when it has one
    if (auto it = state.bodies.find(obj_id); it != state.bodies.end()) {
      body = it->second.body;
      filter = it->second.layers.filter;
      if (tracked.own)
        release_tile_sprite(tracked);
    } else {
      const int32_t slice = slice_of(state, obj);
      if (!tracked.own || tracked.slice != slice || !b2Body_IsValid(tracked.body)) {
        release_tile_sprite(tracked);
        b2BodyDef body_def = b2DefaultBodyDef();
        body_def.type = b2_staticBody;
        body_def.userData = pack_id(obj_id);
        tracked.body = b2CreateBody(world_of(state, slice), &body_def);
        tracked.own = true;
        tracked.slice = slice;
      }
      body = tracked.body;
      const b2Transform xf = b2Body_GetTransform(body);
      const float angle = split_transform(obj, world).rotation;
      if (xf.p.x != world.tx || xf.p.y != world.ty || b2Rot_GetAngle(xf.q) != angle)
        b2Body_SetTransform(body, {world.tx, world.ty}, b2MakeRot(angle));
    }

    const float friction = map.get_as<float>("friction"_key, 0.6f);
    const float restitution = map.get_as<float>("restitution"_key, 0.0f);
    const std::vector<tile_coord> chunks = tilemap_collision_chunks(map);
    uint64_t stamp = 1;
    stamp = stamp_mix(stamp, reinterpret_cast<std::uintptr_t>(ts));
    stamp = stamp_mix(stamp, static_cast<uint64_t>(ts->revision()));
    for (float f : {world.m00, world.m01, world.m10, world.m11, friction, restitution})
      stamp = stamp_mix(stamp, stamp_float(f));
    stamp = stamp_mix(stamp_mix(stamp, filter.category), filter.mask);
    for (tile_coord chunk : chunks)
      stamp = stamp_mix(stamp, tilemap_collision_revision(map, chunk));
    const bool same_body = tracked.body.index1 == body.index1 && tracked.body.world0 == body.world0 &&
        tracked.body.generation == body.generation;
    if (same_body && tracked.stamp == stamp && !tracked.shapes.empty())
      return;
    if (b2Body_IsValid(tracked.body))
      for (b2ShapeId shape : tracked.shapes)
        if (b2Shape_IsValid(shape))
          b2DestroyShape(shape, /*updateBodyMass=*/true);
    tracked.shapes.clear();
    tracked.body = body;
    tracked.stamp = stamp;

    // The tiles in the body's frame: the plane transform without the body's
    // own position and rotation, i.e. the pose's scale.
    const float angle = split_transform(obj, world).rotation;
    const float c = std::cos(-angle), s = std::sin(-angle);
    const transform2d unrotate{c, -s, s, c, 0.0f, 0.0f};
    transform2d local = world;
    local.tx = local.ty = 0.0f;
    local = transform2d::compose(unrotate, local);

    b2ShapeDef shape_def = b2DefaultShapeDef();
    shape_def.material.friction = friction;
    shape_def.material.restitution = restitution;
    shape_def.enableContactEvents = true;
    shape_def.enableSensorEvents = true;
    shape_def.userData = pack_id(obj_id);
    shape_def.filter.categoryBits = filter.category;
    shape_def.filter.maskBits = filter.mask;
    for (tile_coord chunk : chunks)
      add_polygons(body, shape_def, local, tilemap_chunk_collision(map, *ts, chunk), tracked.shapes);
  });
  for (auto it = state.tile_sprites.begin(); it != state.tile_sprites.end();) {
    if (!seen.count(it->first)) {
      release_tile_sprite(it->second);
      it = state.tile_sprites.erase(it);
    } else {
      ++it;
    }
  }
}

// Writes each Dynamic/Kinematic body's post-step position/rotation back
// into its owning object's pose_component (via the same dirty-tracking
// setters the editor/gizmo use, so quad-tree culling stays correct) and
// its observed velocity into the rigidbody_component's read-only
// "velocity" field. Static bodies never move in Box2D, so
// they're skipped -- a static body's pose_component position is never
// overwritten by physics_manager (see spec/11_physics/DESIGN.md's "Known
// limitations" section).
//
// Writes back the bodies Box2D moved this step (spec/59_main_loop_performance/
// DESIGN.md section 4.1): b2World_GetBodyEvents() lists every awake body,
// plus a body once more in the step it falls asleep, so awake bodies are
// written exactly as a walk over every body would and sleeping ones cost
// nothing -- no pose write and no culling re-index. Static bodies never move;
// a replica's pose and velocity come from the network. The tracked object
// pointers are valid: sync_pre_step()/sync_step() ran for this step with an
// unchanged component generation, and no event handler has run since.
void sync_post_step(world_state& state) {
  for (const auto& [slice, sw] : state.slices) {
    const b2BodyEvents events = b2World_GetBodyEvents(sw.world);
    for (int i = 0; i < events.moveCount; ++i) {
      const b2BodyMoveEvent& move = events.moveEvents[i];
      auto it = state.bodies.find(unpack_id(move.userData));
      if (it == state.bodies.end())
        continue;
      tracked_body& tb = it->second;
      // A tile sprite's own body shares its object's id.
      if (!B2_ID_EQUALS(tb.body, move.bodyId) || !tb.obj || !tb.rb)
        continue;
      if (tb.type == b2_staticBody || tb.remote)
        continue;
      write_back(state, tb);
    }
  }
}

// Drains this step's begin/end-touch contact events
// (spec/11_physics/DESIGN.md's "Collision events" section) and publishes a
// "collision_begin"/"collision_end" event per side (source_id = one object's
// id, params["other_id"] = the other's) -- what makes collision detection a
// genie-level, script-visible feature rather than an internal solver detail.
// Also dispatches those two channels itself right after sending:
// `event_manager::dispatch()` is caller-driven and never invoked implicitly by
// `send()`, and no other genie call site dispatches a physics-specific channel,
// so without this a queued collision event would sit undelivered forever. A
// no-op if @p events is null (mirrors every other `gs.event_manager`-guarded
// call site).
void publish_contact_events(world_state& state, event_manager* events) {
  if (!events)
    return;

  /// How two shapes met: `normal` points from the first to the second.
  struct impact {
    vec2 point, normal;
    float speed = 0.0f;
  };
  auto send_pair = [&](key_t channel, b2ShapeId shape_a, b2ShapeId shape_b, const impact* hit = nullptr) {
    // An end event may name a shape destroyed since (a repainted tile).
    if (!b2Shape_IsValid(shape_a) || !b2Shape_IsValid(shape_b))
      return;
    key_t id_a = unpack_id(b2Body_GetUserData(b2Shape_GetBody(shape_a)));
    key_t id_b = unpack_id(b2Body_GetUserData(b2Shape_GetBody(shape_b)));
    const auto send = [&](key_t self, key_t other, float side) {
      dynamic_ptr params{key_t{0U}, {{"other_id"_key, field{other}}}};
      if (hit) {
        (*params)["speed"_key] = hit->speed;
        (*params)["point"_key] = std::vector<float>{hit->point.x, hit->point.y};
        (*params)["normal"_key] = std::vector<float>{side * hit->normal.x, side * hit->normal.y};
      }
      events->send(channel, self, std::move(params));
    };
    send(id_a, id_b, -1.0f);
    send(id_b, id_a, 1.0f);
  };
  // Read after the step that solved the contact, so the manifold holds the
  // approach speed from before it.
  const auto impact_of = [](const b2ContactBeginTouchEvent& evt) {
    impact out;
    if (!b2Contact_IsValid(evt.contactId))
      return out;
    const b2ContactData data = b2Contact_GetData(evt.contactId);
    const b2Manifold& manifold = data.manifold;
    out.normal = {manifold.normal.x, manifold.normal.y};
    if (manifold.pointCount == 0)
      return out;
    const b2Pos centre = b2Body_GetWorldCenter(b2Shape_GetBody(data.shapeIdA));
    for (int i = 0; i < manifold.pointCount; ++i) {
      const b2ManifoldPoint& p = manifold.points[i];
      const vec2 at{static_cast<float>(centre.x) + p.anchorA.x, static_cast<float>(centre.y) + p.anchorA.y};
      out.point = out.point + at * (1.0f / static_cast<float>(manifold.pointCount));
      out.speed = std::max(out.speed, -p.normalVelocity);
    }
    return out;
  };

  for (const auto& [slice, sw] : state.slices) {
    b2ContactEvents contact_events = b2World_GetContactEvents(sw.world);
    for (int i = 0; i < contact_events.beginCount; ++i) {
      const b2ContactBeginTouchEvent& evt = contact_events.beginEvents[i];
      if (!b2Shape_IsValid(evt.shapeIdA) || !b2Shape_IsValid(evt.shapeIdB))
        continue;
      const impact hit = impact_of(evt);
      send_pair("collision_begin"_key, evt.shapeIdA, evt.shapeIdB, &hit);
    }
    for (int i = 0; i < contact_events.endCount; ++i) {
      const b2ContactEndTouchEvent& evt = contact_events.endEvents[i];
      send_pair("collision_end"_key, evt.shapeIdA, evt.shapeIdB);
    }
  }

  events->dispatch({"collision_begin"_key, "collision_end"_key});
}

// Combines the two normalized object ids of an overlap into one key for
// dedup_seen's set, so (a, b) and (b, a) collapse to the same entry
// regardless of which side's sensor query reported it first.
std::uint64_t unordered_pair_key(key_t a, key_t b) {
  std::uint32_t lo = std::min(a.id, b.id);
  std::uint32_t hi = std::max(a.id, b.id);
  return (static_cast<std::uint64_t>(hi) << 32) | lo;
}

// Resolves a (possibly already-destroyed -- see b2SensorEndTouchEvent's own
// doc comment) shape id back to its owning object's id, via the same
// userData-packing mechanism contact events use (14.3). Returns key_t{0U}
// (an id no real object ever has, spec/04_scene_graph/DESIGN.md's "Core types"
// section: object::create() always assigns a nonzero one) if the shape is no
// longer valid.
key_t resolve_shape_owner(b2ShapeId shape) {
  if (!b2Shape_IsValid(shape))
    return key_t{0U};
  return unpack_id(b2Body_GetUserData(b2Shape_GetBody(shape)));
}

// Calls @p method_name on @p obj_id's object, with params["other_id"] =
// @p other_id, iff that object is reachable via state.current_objects
// (populated this same step by sync_pre_step()) *and* actually defines the
// method -- an object "registers" for on_enter/on_exit purely by having a
// bison method of that name reachable through findMethod(), either at the
// class level (a scripted object subclass, object.hpp's "Subclassing for
// scripting/extension") or per-instance (obj.addMethod("on_enter"_rkey,
// ...)); an object with neither is a normal, silent no-op, not an error.
void call_trigger_method(world_state& state, key_t method_name, key_t obj_id, key_t other_id) {
  auto it = state.current_objects.find(obj_id);
  if (it == state.current_objects.end() || !it->second)
    return;
  object& obj = *it->second;
  if (!obj.findMethod(method_name))
    return;
  dynamic params;
  params["other_id"_key] = other_id;
  obj.call(method_name, params);
}

// Notifies both sides of one trigger enter/exit overlap
// (spec/11_physics/DESIGN.md's "Trigger volumes" section): direct bison method
// calls (on both objects, always attempted) plus an event_manager channel pair
// (only if @p events is non-null), mirroring publish_contact_events()'s own
// per-side "collision_begin"/"collision_end" shape exactly, just with a second,
// in-process notification path alongside it.
void notify_trigger_overlap(world_state& state, event_manager* events, key_t method_name, key_t channel,
                             key_t id_a, key_t id_b) {
  call_trigger_method(state, method_name, id_a, id_b);
  call_trigger_method(state, method_name, id_b, id_a);

  if (!events)
    return;
  events->send(channel, id_a, dynamic_ptr{key_t{0U}, {{"other_id"_key, field{id_b}}}});
  events->send(channel, id_b, dynamic_ptr{key_t{0U}, {{"other_id"_key, field{id_a}}}});
}

// Drains this step's sensor begin/end-touch events (spec/11_physics/DESIGN.md's
// "Trigger volumes" section) and notifies both sides of each overlap.
//
// Counted per pair of objects, over the whole batch: Box2D reports every pair
// of shapes, and two objects can have several -- a trigger has a shape per
// convex piece (spec/74_shapes), two triggers each sense the other, and a
// body on a ramp has a companion. So on_enter is sent when the first pair of
// shapes touches and on_exit when the last one parts; passing from one piece
// to the next, or building the pieces again, is neither. An object that is
// gone gets no on_exit. Always dispatches the two channels itself, same
// reasoning as publish_contact_events().
void publish_sensor_events(world_state& state, event_manager* events) {
  // Ordered by first event, so that handlers run in a repeatable order.
  std::vector<std::uint64_t> touched;
  for (const auto& [slice, sw] : state.slices) {
    const b2SensorEvents batch = b2World_GetSensorEvents(sw.world);
    for (int i = 0; i < batch.endCount; ++i) {
      // The shapes may be destroyed by now, so the pair is looked up by them.
      const std::pair shapes{
          b2StoreShapeId(batch.endEvents[i].sensorShapeId), b2StoreShapeId(batch.endEvents[i].visitorShapeId)};
      if (auto it = state.overlap_of.find(shapes); it != state.overlap_of.end()) {
        touched.push_back(it->second);
        state.overlaps[it->second].shapes.erase(shapes);
        state.overlap_of.erase(it);
      }
    }
    for (int i = 0; i < batch.beginCount; ++i) {
      const b2SensorBeginTouchEvent& evt = batch.beginEvents[i];
      const key_t id_a = resolve_shape_owner(evt.sensorShapeId);
      const key_t id_b = resolve_shape_owner(evt.visitorShapeId);
      if (id_a.id == 0U || id_b.id == 0U)
        continue;
      const std::uint64_t pair = unordered_pair_key(id_a, id_b);
      const std::pair shapes{b2StoreShapeId(evt.sensorShapeId), b2StoreShapeId(evt.visitorShapeId)};
      trigger_overlap& overlap = state.overlaps[pair];
      overlap.id_a = id_a;
      overlap.id_b = id_b;
      overlap.shapes.insert(shapes);
      state.overlap_of[shapes] = pair;
      touched.push_back(pair);
    }
  }

  const auto present = [&](key_t id) {
    return state.triggers.count(id) || state.bodies.count(id) || state.tilemaps.count(id) ||
        state.tile_sprites.count(id);
  };
  for (std::uint64_t pair : touched) {
    auto it = state.overlaps.find(pair);
    if (it == state.overlaps.end() || it->second.inside == !it->second.shapes.empty())
      continue; // settled by an earlier entry, or back to what it was
    const key_t id_a = it->second.id_a, id_b = it->second.id_b;
    const bool entered = it->second.inside = !it->second.shapes.empty();
    if (!entered)
      state.overlaps.erase(it);
    if (entered)
      notify_trigger_overlap(state, events, "on_enter"_key, "trigger_enter"_key, id_a, id_b);
    else if (present(id_a) && present(id_b))
      notify_trigger_overlap(state, events, "on_exit"_key, "trigger_exit"_key, id_a, id_b);
  }

  if (events)
    events->dispatch({"trigger_enter"_key, "trigger_exit"_key});
}

// Gives the body of every floor agent on a ramp (state.on_ramp, from the
// last step's follow_floors()) a companion in the world of the ramp's other
// level, and removes it once the agent left the ramp (spec/54_tilemap_levels
// DESIGN 3.4): a ramp belongs to both levels, so the agent meets the walls
// and bodies of both. The companion starts each step where the body is,
// moving as it does. Replicas and static bodies get none.
void sync_companions(world_state& state) {
  if (state.on_ramp.empty() && state.with_companion.empty())
    return;
  std::unordered_set<key_t, key_t, key_t> ids = std::move(state.with_companion);
  state.with_companion.clear();
  for (const auto& [id, slices] : state.on_ramp)
    ids.insert(id);
  for (key_t id : ids) {
    auto body_it = state.bodies.find(id);
    if (body_it == state.bodies.end())
      continue;
    tracked_body& tb = body_it->second;
    std::optional<int32_t> wanted;
    if (auto it = state.on_ramp.find(id); it != state.on_ramp.end() && tb.type != b2_staticBody && !tb.remote &&
        tb.obj && tb.rb)
      wanted = tb.slice == it->second.second ? it->second.first : it->second.second;
    if (b2Body_IsValid(tb.companion) && (!wanted || *wanted != tb.companion_slice)) {
      b2DestroyBody(tb.companion);
      tb.companion = b2_nullBodyId;
    }
    tb.pre_position = b2Body_GetPosition(tb.body);
    tb.pre_velocity = b2Body_GetLinearVelocity(tb.body);
    if (!wanted)
      continue;
    if (!b2Body_IsValid(tb.companion)) {
      b2ShapeId shape{};
      tb.companion = build_body(state, *tb.obj, *tb.rb, id, *wanted, shape);
      tb.companion_slice = *wanted;
      if (!b2Body_IsValid(tb.companion))
        continue;
    }
    state.with_companion.insert(id);
    b2Body_SetType(tb.companion, tb.type);
    const b2Transform xf = b2Body_GetTransform(tb.body);
    const b2Transform at = b2Body_GetTransform(tb.companion);
    if (xf.p.x != at.p.x || xf.p.y != at.p.y || b2Rot_GetAngle(xf.q) != b2Rot_GetAngle(at.q))
      b2Body_SetTransform(tb.companion, xf.p, xf.q);
    b2Body_SetLinearVelocity(tb.companion, tb.pre_velocity);
    b2Body_SetAngularVelocity(tb.companion, b2Body_GetAngularVelocity(tb.body));
    b2Body_SetAwake(tb.companion, b2Body_IsAwake(tb.body));
  }
}

// After a step, joins each body's motion with its companion's: per axis, the
// one that moved less along the body's velocity before the step (with no
// velocity on that axis: the one moved further, i.e. pushed), so a wall or a
// body of either level stops it. The body takes the joint result, and is
// written back if that changed it.
void merge_companions(world_state& state) {
  for (key_t id : state.with_companion) {
    auto body_it = state.bodies.find(id);
    if (body_it == state.bodies.end() || !b2Body_IsValid(body_it->second.companion))
      continue;
    tracked_body& tb = body_it->second;
    const b2Vec2 p1 = b2Body_GetPosition(tb.body), p2 = b2Body_GetPosition(tb.companion);
    const b2Vec2 v1 = b2Body_GetLinearVelocity(tb.body), v2 = b2Body_GetLinearVelocity(tb.companion);
    const auto second = [](float from, float a, float b, float along) {
      const float da = a - from, db = b - from;
      if (along > 0.0f)
        return db < da;
      if (along < 0.0f)
        return db > da;
      return std::abs(db) > std::abs(da);
    };
    const bool x2 = second(tb.pre_position.x, p1.x, p2.x, tb.pre_velocity.x);
    const bool y2 = second(tb.pre_position.y, p1.y, p2.y, tb.pre_velocity.y);
    if (!x2 && !y2)
      continue;
    const b2Vec2 position{x2 ? p2.x : p1.x, y2 ? p2.y : p1.y};
    const b2Vec2 velocity{x2 ? v2.x : v1.x, y2 ? v2.y : v1.y};
    b2Body_SetTransform(tb.body, position, b2Body_GetRotation(tb.body));
    b2Body_SetLinearVelocity(tb.body, velocity);
    if (tb.obj && tb.rb)
      write_back(state, tb);
  }
}

// Keeps every FloorAgentComponent's elevation on the surface under it
// (spec/54_tilemap_levels DESIGN 3.2) after a step of a scene in the
// floor plane, over the scene's volume maps: a ramp beats a floor, a floor a
// drop, and among drops the highest floor wins. A level change is recorded
// in state.level_changed; the next step's sync_pre_step() moves the object's
// bodies to the new level's world.
void follow_floors(scene& sc, world_state& state, float dt) {
  state.on_ramp.clear();
  if (state.vertical)
    return;
  struct volume_map {
    const tilemap_component* map;
    transform2d to_local;
    vec2 cell;
    float base; ///< the map's own level
  };
  std::vector<volume_map> maps;
  sc.for_each_component<tilemap_component>("TilemapComponent"_key, [&](layer&, object& obj, tilemap_component& map) {
    // Ramps and upper floors carry an agent; a flat map's level-0 floor is
    // the ground the agent already stands on.
    if (map.tile_sprite() || !map.has_structure())
      return;
    const tileset_asset* ts =
        collision_tileset(map, state.assets ? map.resolved_tileset(*state.assets) : map.cached_tileset());
    if (!ts)
      return;
    const vec2 cell = map.grid(ts).cell_size();
    if (cell.x <= 0.0f || cell.y <= 0.0f)
      return;
    maps.push_back({&map, inverse_transform(map.world_transform(ts)), cell,
        static_cast<float>(map.grid_level(ts))});
  });
  if (maps.empty())
    return;
  const float gravity = sc.gravity();
  std::unordered_map<key_t, world_state::fall, key_t, key_t> still_falling;
  sc.for_each_component<floor_agent_component>(
      "FloorAgentComponent"_key, [&](layer&, object& obj, floor_agent_component&) {
        auto* pose = obj.component_as<pose_component>();
        if (!pose)
          return;
        const transform2d world = obj.world_transform();
        const float height = height_of(obj);
        // In levels: floor_contact_at() and ramp heights work in levels.
        const float elevation = height / state.level_height;
        const auto cell_point = [&](const volume_map& vm) {
          const vec2 local = vm.to_local.apply({world.tx, world.ty});
          return vec2{local.x / vm.cell.x, local.y / vm.cell.y};
        };
        float target = elevation; // in levels
        auto fall_it = state.falling.find(obj.id());
        if (fall_it == state.falling.end()) {
          std::optional<floor_contact> best;
          float best_base = 0.0f;
          for (const volume_map& vm : maps) {
            const floor_contact c = floor_contact_at(*vm.map, cell_point(vm), elevation - vm.base);
            const float at = c.elevation + vm.base;
            if (!best || c.on > best->on || (c.on == best->on && c.on != floor_contact::kind::ramp && at > target)) {
              best = c;
              target = at;
              best_base = vm.base;
            }
          }
          if (best && best->on == floor_contact::kind::ramp) {
            const int32_t low = best->level + static_cast<int32_t>(std::lround(best_base));
            state.on_ramp[obj.id()] = {low, low + 1};
          }
          if (best && best->on == floor_contact::kind::drop && target < elevation - 1e-6f && gravity > 0.0f) {
            // Off a ledge: fall from here over the next steps.
            fall_it = state.falling.emplace(obj.id(), world_state::fall{0.0f, height}).first;
            state.fall_started.push_back(obj.id());
          }
        }
        float new_height = target * state.level_height;
        if (fall_it != state.falling.end()) {
          // Lands on the highest surface at or below it, which may change as
          // it moves over the floors below.
          float below = std::min(elevation, 0.0f);
          bool any = false;
          for (const volume_map& vm : maps) {
            const float at = surface_below(*vm.map, cell_point(vm), elevation - vm.base) + vm.base;
            below = any ? std::max(below, at) : at;
            any = true;
          }
          world_state::fall f = fall_it->second;
          f.speed += gravity * dt;
          new_height = height - f.speed * dt;
          if (new_height <= below * state.level_height) {
            new_height = below * state.level_height;
            state.landed.emplace_back(obj.id(), f.from - new_height);
          } else {
            still_falling[obj.id()] = f;
          }
        }
        if (std::abs(new_height - height) <= 1e-6f * state.level_height)
          return;
        pose->set_z(pose->z() + (new_height - height));
        if (sc.slice_at(new_height) != sc.slice_at(height)) {
          state.level_changed.insert(obj.id());
          state.resync_slices = true;
        }
      });
  state.falling = std::move(still_falling);
}

// Sends "falling" for each floor agent that walked off a ledge this step and
// "landed" (params "value": the height fallen, world units) for each that
// reached the surface below.
void publish_fall_events(world_state& state, event_manager* events) {
  if (state.fall_started.empty() && state.landed.empty())
    return;
  if (events) {
    for (key_t id : state.fall_started)
      events->send("falling"_key, id, dynamic_ptr{key_t{0U}, {}});
    for (const auto& [id, fallen] : state.landed)
      events->send("landed"_key, id, dynamic_ptr{key_t{0U}, {{"value"_key, field{fallen}}}});
    events->dispatch({"falling"_key, "landed"_key});
  }
  state.fall_started.clear();
  state.landed.clear();
}

// Sends "level_changed" (params "value": the new level) for each floor agent
// follow_floors() moved to another level this step.
void publish_level_events(scene& sc, world_state& state, event_manager* events) {
  if (state.level_changed.empty())
    return;
  if (events) {
    sc.for_each_component<floor_agent_component>(
        "FloorAgentComponent"_key, [&](layer&, object& obj, floor_agent_component&) {
          if (!state.level_changed.count(obj.id()))
            return;
          const int32_t level = sc.slice_of(obj);
          events->send("level_changed"_key, obj.id(), dynamic_ptr{key_t{0U}, {{"value"_key, field{level}}}});
        });
    events->dispatch({"level_changed"_key});
  }
  state.level_changed.clear();
}

// Tells the pre-solve callback how high each floor agent stands.
void sync_agent_feet(scene& sc, world_state& state) {
  contact_rules& rules = *state.rules;
  rules.agents.clear();
  rules.level_height = state.level_height;
  if (state.vertical || rules.blocks.empty())
    return;
  sc.for_each_component<floor_agent_component>(
      "FloorAgentComponent"_key, [&](layer&, object& obj, floor_agent_component&) {
        auto it = state.bodies.find(obj.id());
        if (it == state.bodies.end())
          return;
        const float feet = height_of(obj);
        rules.agents[b2StoreBodyId(it->second.body)] = feet;
        if (b2Body_IsValid(it->second.companion))
          rules.agents[b2StoreBodyId(it->second.companion)] = feet;
      });
}

// One fixed Box2D step: resync live bodies from scene state, dispatch the
// "before_physics" drain point (an already-anticipated channel in
// spec/08_events/DESIGN.md) immediately before stepping, step, then sync
// results back and publish collision/trigger events.
//
// @p first_of_tick runs the full scene sync (sync_pre_step()); later steps
// of the same tick run the light sync_step() unless objects were added or
// removed, or a floor agent changed level, since the last full one
// (spec/59_main_loop_performance/DESIGN.md section 4.1).
void run_one_step(world_state& state, event_manager* events, scene& sc, float dt, bool first_of_tick) {
  if (first_of_tick || !state.synced || state.resync_slices || sc.component_generation() != state.synced_generation)
    sync_pre_step(sc, state);
  else
    sync_step(state);
  if (events)
    events->dispatch({"before_physics"_key});
  apply_linear_friction(state, dt);
  sync_companions(state);
  sync_agent_feet(sc, state);
  for (const auto& [slice, sw] : state.slices)
    b2World_Step(sw.world, dt, kSubStepCount);
  merge_companions(state);
  sync_post_step(state);
  follow_floors(sc, state, dt);
  publish_contact_events(state, events);
  publish_sensor_events(state, events);
  publish_level_events(sc, state, events);
  publish_fall_events(state, events);
}

} // namespace

shape2d body_collider::shape() const {
  return shape2d({.kind = circle ? shape_kind::circle : shape_kind::box,
      .offset = centre,
      .width = 2.0f * half.x,
      .height = 2.0f * half.y,
      .radius = radius});
}

body_collider rigidbody_collider(object& obj, const rigidbody_component& rb, asset_manager* assets) {
  const shape2d& shape = rb.shape();
  const vec2 offset = shape.params().offset;
  body_collider out;
  out.centre = offset;
  if (shape.kind() == shape_kind::circle) {
    out.circle = true;
    out.radius = shape.params().radius;
    return out;
  }
  out.half = {0.5f * shape.params().width, 0.5f * shape.params().height};
  if (shape.kind() != shape_kind::none || !assets)
    return out;
  auto* mesh = obj.component_as<sprite_component>();
  if (!mesh)
    return out;
  // The state first: an atlas that finishes loading after its image was looked
  // up would seem to be loaded without having the image.
  const atlas_asset* atlas = mesh->source(*assets).atlas();
  if (!atlas)
    return out;
  const key_t state = atlas->state();
  if (state != "loaded"_key) {
    out.pending = state != "failed"_key;
    return out;
  }
  const shown_sprite_image shown = shown_image(obj, *mesh, assets);
  const atlas_image_entry* entry = shown.entry;
  if (!entry || !entry->collider || entry->pixel_size.x <= 0 || entry->pixel_size.y <= 0)
    return out;
  // The image's collider, mapped onto the mesh quad.
  const vec2 pivot = shown.pivot;
  const vec2 size = shown.size;
  const vec2 px = entry->pixel_size;
  auto local = [&](vec2 p) { return image_point_local({p.x / px.x, p.y / px.y}, pivot, size); };
  const atlas_collider c = shown.mirrored ? mirrored_shape(*entry->collider, px.x) : *entry->collider;
  if (c.shape == atlas_collider::kind::Box) {
    const vec2 a = local(c.box.min);
    const vec2 b = local(c.box.max);
    out.centre = {0.5f * (a.x + b.x) + offset.x, 0.5f * (a.y + b.y) + offset.y};
    out.half = {0.5f * std::abs(b.x - a.x), 0.5f * std::abs(b.y - a.y)};
  } else {
    const vec2 centre = local(c.centre);
    out.circle = true;
    out.centre = {centre.x + offset.x, centre.y + offset.y};
    out.radius = c.radius * 0.5f * (std::abs(size.x / px.x) + std::abs(size.y / px.y));
  }
  return out;
}

// ── impl ──────────────────────────────────────────────────────────────────────

struct physics_manager::impl {
  /// `"physics.workers"`, or `set_workers()`: threads solving each step,
  /// the stepping thread included; 1 (the default) is serial, 0 picks
  /// `auto_workers()`. Read when the first world state is created.
  std::optional<int32_t> workers;
  /// `"physics.step_rate"`, or `set_step_rate()`: fixed steps a second.
  std::optional<int32_t> step_rate;
  /// `"physics.units_per_meter"`, or `set_units_per_meter()`.
  std::optional<float> units_per_meter;
  /// `"physics.layers"`, read again when the settings change.
  collision_layers layers;
  uint64_t layers_revision = 0;
  /// Declared before `worlds`: outlives every world using it.
  std::unique_ptr<physics_task_pool> pool;
  std::unordered_map<key_t, world_state, key_t, key_t> worlds;
  uint64_t clock_generation = 0; ///< bumped by reset_clock()
  float clock_preroll = 0.0f;
  std::atomic<uint64_t> reset_generation{0}; ///< bumped by reset_worlds()
  uint64_t applied_reset_generation = 0;

  void destroy_worlds() {
    for (auto& [name, state] : worlds)
      for (auto& [slice, sw] : state.slices)
        b2DestroyWorld(sw.world);
    worlds.clear();
  }

  world_state& world_for(key_t scene_name) {
    const uint64_t requested = reset_generation.load(std::memory_order_acquire);
    if (requested != applied_reset_generation) {
      destroy_worlds();
      applied_reset_generation = requested;
    }
    auto it = worlds.find(scene_name);
    if (it != worlds.end())
      return it->second;
    // Its Box2D worlds, one per slice, are created as bodies need them.
    log_info(kLogPhysics, "created physics state for scene");
    if (worlds.empty())
      apply_units();
    world_state state;
    state.rules->resting_speed = 0.05f * b2GetLengthUnitsPerMeter();
    state.pool = task_pool();
    return worlds.emplace(scene_name, std::move(state)).first->second;
  }

  /// Box2D keeps this for the whole process, and worlds must be made after it.
  void apply_units() {
    if (!units_per_meter)
      units_per_meter = config::get_as<float>("physics.units_per_meter",
          static_cast<float>(config::get_as<int32_t>("physics.units_per_meter", 1)));
    const float units = std::clamp(*units_per_meter, 0.01f, 10000.0f);
    if (b2GetLengthUnitsPerMeter() != units)
      b2SetLengthUnitsPerMeter(units);
  }

  collision_layers& current_layers() {
    if (layers_revision != config::revision()) {
      layers_revision = config::revision();
      layers = collision_layers::from_config();
    }
    return layers;
  }

  /// What a step of @p sc needs to know of its scene and session.
  world_state& prepare(scene& sc, const std::function<bool(const object&)>* is_remote, asset_manager* assets) {
    world_state& state = world_for(scene_key(sc));
    state.is_remote = is_remote;
    state.assets = assets;
    state.layers = &current_layers();
    state.vertical = sc.vertical_physics();
    state.grid = &sc;
    state.level_height = sc.cell_size();
    const float gravity = state.vertical ? sc.gravity() : kFloorGravityY;
    if (gravity != state.gravity) {
      state.gravity = gravity;
      for (auto& [slice, sw] : state.slices)
        b2World_SetGravity(sw.world, {0.0f, gravity});
    }
    return state;
  }

  /// The pool for `workers` - 1 threads, started on first use; null when
  /// serial.
  physics_task_pool* task_pool() {
    if (!workers)
      workers = config::get_as<int32_t>("physics.workers", 1);
    const int32_t threads = std::clamp(*workers == 0 ? auto_workers() : *workers, 1, 8) - 1;
    if (threads == 0)
      return nullptr;
    if (!pool)
      pool = std::make_unique<physics_task_pool>(static_cast<std::size_t>(threads));
    return pool.get();
  }

  /// min(hardware threads - 1, 4), at least 1: leaves a core to the
  /// renderer and the other workers.
  static int32_t auto_workers() {
    const auto hw = static_cast<int32_t>(std::thread::hardware_concurrency());
    return std::clamp(hw - 1, 1, 4);
  }

  ~impl() { destroy_worlds(); }
};

// ── construction ──────────────────────────────────────────────────────────────

physics_manager_ptr physics_manager::instantiate(event_manager_ptr events) {
  return std::make_shared<physics_manager>(
      dynamic::instantiate("genie"_key, "__GeniePhysicsManager"_key), std::move(events));
}

physics_manager::physics_manager(dynamic&& base, event_manager_ptr events)
    : dynamic(std::move(base)), events_(std::move(events)), impl_(std::make_unique<impl>()) {}

physics_manager::~physics_manager() = default;

void physics_manager::set_workers(int32_t workers) {
  if (!impl_->worlds.empty())
    throw std::runtime_error("genie::physics_manager: set_workers() after a scene was stepped");
  impl_->workers = workers;
  impl_->pool.reset();
}

void physics_manager::set_step_rate(int32_t steps_per_second) {
  impl_->step_rate = std::clamp(steps_per_second, kMinStepRate, kMaxStepRate);
}

void physics_manager::set_units_per_meter(float units) {
  if (!impl_->worlds.empty())
    throw std::runtime_error("genie::physics_manager: set_units_per_meter() after a scene was stepped");
  impl_->units_per_meter = units;
}

int32_t physics_manager::step_rate() {
  if (!impl_->step_rate)
    set_step_rate(config::get_as<int32_t>("physics.step_rate", kDefaultStepRate));
  return *impl_->step_rate;
}

std::size_t physics_manager::worker_count() {
  physics_task_pool* pool = impl_->task_pool();
  return pool ? pool->thread_count() + 1 : 1;
}

// ── tick() / debug_step() ────────────────────────────────────────────────────

void physics_manager::step_scene(scene& sc, float total_dt) {
  auto assets = assets_.lock();
  world_state& state = impl_->prepare(sc, &is_remote_, assets.get());
  sync_tilemaps(sc, state, assets.get());
  state.accumulator += total_dt;
  const int32_t rate = step_rate();
  const float time_step = 1.0f / static_cast<float>(rate);
  const int max_steps = static_cast<int>(std::lround(std::ceil(kMaxSecondsPerTick * static_cast<float>(rate) - 1e-3f)));
  int steps = 0;
  while (state.accumulator >= time_step && steps < max_steps) {
    if (before_step_)
      before_step_(sc, time_step);
    run_one_step(state, events_.get(), sc, time_step, /*first_of_tick=*/steps == 0);
    state.accumulator -= time_step;
    ++steps;
  }
  // What is over the limit is dropped, not owed: else the scene would run too
  // fast for a while, even after the game was paused.
  if (state.accumulator >= time_step)
    state.accumulator = std::fmod(state.accumulator, time_step);
  state.last_steps = steps;
}

void physics_manager::reset_clock(float preroll_seconds) {
  // Applied lazily by tick(), so a world created after the reset honors it.
  ++impl_->clock_generation;
  impl_->clock_preroll = preroll_seconds;
}

void physics_manager::forget_objects(const std::vector<key_t>& ids) {
  for (auto& [name, state] : impl_->worlds) {
    for (key_t id : ids) {
      if (auto it = state.bodies.find(id); it != state.bodies.end()) {
        destroy_tracked_body(it->second);
        state.bodies.erase(it);
      }
      if (auto it = state.triggers.find(id); it != state.triggers.end()) {
        b2DestroyBody(it->second.body);
        state.triggers.erase(it);
      }
      if (auto it = state.tilemaps.find(id); it != state.tilemaps.end()) {
        for (auto& [slice, body] : it->second.bodies)
          b2DestroyBody(body);
        state.tilemaps.erase(it);
      }
      if (auto it = state.tile_sprites.find(id); it != state.tile_sprites.end()) {
        release_tile_sprite(it->second);
        state.tile_sprites.erase(it);
      }
      state.current_objects.erase(id);
    }
  }
}

void physics_manager::reset_worlds() {
  impl_->reset_generation.fetch_add(1, std::memory_order_acq_rel);
}

void physics_manager::tick(scene& sc) {
  auto now = std::chrono::steady_clock::now();
  world_state& state = impl_->world_for(scene_key(sc));
  if (state.clock_generation != impl_->clock_generation) {
    state.clock_generation = impl_->clock_generation;
    state.last_tick = now - std::chrono::duration_cast<std::chrono::steady_clock::duration>(
                                std::chrono::duration<float>(impl_->clock_preroll));
    state.has_last_tick = true;
  }

  float total_dt = 0.0f;
  if (state.has_last_tick)
    total_dt = std::chrono::duration<float>(now - state.last_tick).count();
  state.last_tick = now;
  state.has_last_tick = true;

  step_scene(sc, scaled_dt(game_time_, total_dt));
}

void physics_manager::debug_step(scene& sc, float dt_seconds) {
  auto assets = assets_.lock();
  world_state& state = impl_->prepare(sc, &is_remote_, assets.get());
  sync_tilemaps(sc, state, assets.get());
  if (before_step_)
    before_step_(sc, dt_seconds);
  run_one_step(state, events_.get(), sc, dt_seconds, /*first_of_tick=*/true);
}

// ── introspection ─────────────────────────────────────────────────────────────

std::size_t physics_manager::debug_live_body_count(scene& sc) const {
  auto it = impl_->worlds.find(scene_key(sc));
  return it == impl_->worlds.end() ? 0 : it->second.bodies.size();
}

std::size_t physics_manager::debug_live_trigger_count(scene& sc) const {
  auto it = impl_->worlds.find(scene_key(sc));
  return it == impl_->worlds.end() ? 0 : it->second.triggers.size();
}

std::size_t physics_manager::live_contact_count(scene& sc) const {
  auto it = impl_->worlds.find(scene_key(sc));
  if (it == impl_->worlds.end())
    return 0;
  std::size_t n = 0;
  for (const auto& [slice, sw] : it->second.slices)
    n += static_cast<std::size_t>(b2World_GetCounters(sw.world).contactCount);
  return n;
}

int32_t physics_manager::last_step_count(scene& sc) const {
  auto it = impl_->worlds.find(scene_key(sc));
  return it == impl_->worlds.end() ? 0 : it->second.last_steps;
}

std::size_t physics_manager::debug_tilemap_shape_count(scene& sc, key_t object_id) const {
  auto world_it = impl_->worlds.find(scene_key(sc));
  if (world_it == impl_->worlds.end())
    return 0;
  auto it = world_it->second.tilemaps.find(object_id);
  if (it == world_it->second.tilemaps.end())
    return 0;
  std::size_t n = 0;
  for (const auto& [key, shapes] : it->second.chunk_shapes)
    n += shapes.size();
  return n;
}

std::size_t physics_manager::debug_tilemap_chunk_builds(scene& sc) const {
  auto world_it = impl_->worlds.find(scene_key(sc));
  return world_it == impl_->worlds.end() ? 0 : world_it->second.tilemap_chunk_builds;
}

std::size_t physics_manager::debug_bodies_written(scene& sc) const {
  auto world_it = impl_->worlds.find(scene_key(sc));
  return world_it == impl_->worlds.end() ? 0 : world_it->second.bodies_written;
}

std::size_t physics_manager::debug_tilemap_skips(scene& sc) const {
  auto world_it = impl_->worlds.find(scene_key(sc));
  return world_it == impl_->worlds.end() ? 0 : world_it->second.tilemap_skips;
}

static b2QueryFilter query_filter(collision_layers& layers, const ray_cast_options& options) {
  b2QueryFilter filter = b2DefaultQueryFilter();
  // Whatever a shape touches, a cast meets it.
  filter.categoryBits = collision_layers::kQuery;
  if (!options.layers.empty())
    filter.maskBits = layers.mask(options.layers);
  return filter;
}

/// @brief The one world a cast looks in; `std::nullopt` for every one.
static std::optional<int32_t> cast_slice(const world_state& state, const ray_cast_options& options) {
  if (options.all_slices)
    return std::nullopt;
  if (options.slice)
    return options.slice;
  if (const auto body = state.bodies.find(options.ignore_object); body != state.bodies.end())
    return body->second.slice;
  if (const auto trigger = state.triggers.find(options.ignore_object); trigger != state.triggers.end())
    return trigger->second.slice;
  return std::nullopt;
}

std::optional<ray_cast_hit> physics_manager::ray_cast(
    scene& sc, vec2 from, vec2 to, const ray_cast_options& options) const {
  // A requested reset_worlds() makes the existing worlds stale.
  if (impl_->reset_generation.load(std::memory_order_acquire) != impl_->applied_reset_generation)
    return std::nullopt;
  auto world_it = impl_->worlds.find(scene_key(sc));
  const float dx = to.x - from.x;
  const float dy = to.y - from.y;
  const float length = std::sqrt(dx * dx + dy * dy);
  if (world_it == impl_->worlds.end() || !(length > 0.0f))
    return std::nullopt;
  ray_query query;
  query.options = &options;
  const b2QueryFilter filter = query_filter(impl_->current_layers(), options);
  const std::optional<int32_t> only = cast_slice(world_it->second, options);
  // The closest hit over the requested slice, or every slice (ray_callback()
  // keeps only hits closer than the best so far).
  for (const auto& [slice, sw] : world_it->second.slices)
    if (!only || *only == slice)
      b2World_CastRay(sw.world, b2Pos{from.x, from.y}, b2Vec2{dx, dy}, filter, ray_callback, &query);
  if (query.hit)
    query.hit->distance = query.fraction * length;
  return query.hit;
}

std::optional<circle_cast_hit> physics_manager::circle_cast(
    scene& sc, vec2 from, vec2 to, float radius, const ray_cast_options& options) const {
  if (impl_->reset_generation.load(std::memory_order_acquire) != impl_->applied_reset_generation)
    return std::nullopt;
  auto world_it = impl_->worlds.find(scene_key(sc));
  const vec2 d = to - from;
  const float length = std::sqrt(d.x * d.x + d.y * d.y);
  if (world_it == impl_->worlds.end() || !(length > 0.0f) || !(radius > 0.0f))
    return std::nullopt;
  circle_query query;
  query.options = &options;
  const b2QueryFilter filter = query_filter(impl_->current_layers(), options);
  query.from = from;
  query.direction = d * (1.0f / length);
  query.radius = radius;
  const b2Vec2 centre{0.0f, 0.0f};
  const b2ShapeProxy proxy = b2MakeProxy(&centre, 1, radius);
  const std::optional<int32_t> only = cast_slice(world_it->second, options);
  for (const auto& [slice, sw] : world_it->second.slices)
    if (!only || *only == slice)
      b2World_CastShape(
          sw.world, b2Pos{from.x, from.y}, &proxy, b2Vec2{d.x, d.y}, filter, circle_callback, &query);
  if (query.hit) {
    query.hit->distance = query.fraction * length;
    query.hit->centre = from + d * query.fraction;
  }
  return query.hit;
}

bool physics_manager::query_static_overlap(scene& sc, vec2 point, float radius, vec2& out_body_center) const {
  auto world_it = impl_->worlds.find(scene_key(sc));
  if (world_it == impl_->worlds.end())
    return false;

  b2AABB aabb{{point.x - radius, point.y - radius}, {point.x + radius, point.y + radius}};
  overlap_query_result result;
  // b2Pos origin (large-world coordinate offsetting) -- unused elsewhere in
  // this codebase, so always {0, 0}.
  for (const auto& [slice, sw] : world_it->second.slices) {
    b2World_OverlapAABB(sw.world, b2Vec2{0.0f, 0.0f}, aabb, b2DefaultQueryFilter(), overlap_callback, &result);
    if (result.found)
      break;
  }
  if (!result.found)
    return false;
  b2Vec2 pos = b2Body_GetPosition(result.body);
  out_body_center = {pos.x, pos.y};
  return true;
}

// ── registration ──────────────────────────────────────────────────────────────

/// @brief The optional parameters of the cast methods.
static ray_cast_options cast_options(const dynamic& p) {
  ray_cast_options options;
  if (auto* ignore = dynamic_cast<object*>(resolve_ref_param(p, "ignore"_key).get()))
    options.ignore_object = ignore->id();
  options.include_triggers = p.get_as<bool>("include_triggers"_key, false);
  options.layers = p.get_as<std::string>("layers"_key, "");
  if (p.findField("level"_key))
    options.slice = p.get_as<int32_t>("level"_key, 0);
  options.all_slices = p.get_as<bool>("all_levels"_key, false);
  return options;
}

void register_physics_manager() {
  // The names of the contact values in "collision_begin": scripts read them by name.
  (void)"speed"_rkey;
  (void)"point"_rkey;
  (void)"normal"_rkey;
  auto proto = dynamic_ptr{"__GeniePhysicsManager"_rkey, {}};
  proto->addMethod(
      "ray_cast"_rkey,
      method{
          [](dynamic& self, const dynamic& p) -> dynamic {
            // Every field is always present: a lone "hit" would reach scripts
            // as a bare bool.
            dynamic result;
            result["hit"_key] = false;
            result["object_id"_key] = key_t{0U};
            result["x"_key] = 0.0f;
            result["y"_key] = 0.0f;
            result["normal_x"_key] = 0.0f;
            result["normal_y"_key] = 0.0f;
            result["distance"_key] = 0.0f;
            auto* sc = dynamic_cast<scene*>(resolve_ref_param(p, "scene"_key).get());
            if (!sc)
              return result;
            const ray_cast_options options = cast_options(p);
            const vec2 from{p.as<float>("from_x"_key), p.as<float>("from_y"_key)};
            const vec2 to{p.as<float>("to_x"_key), p.as<float>("to_y"_key)};
            if (auto hit = static_cast<physics_manager&>(self).ray_cast(*sc, from, to, options)) {
              result["hit"_key] = true;
              result["object_id"_key] = hit->object_id;
              result["x"_key] = hit->point.x;
              result["y"_key] = hit->point.y;
              result["normal_x"_key] = hit->normal.x;
              result["normal_y"_key] = hit->normal.y;
              result["distance"_key] = hit->distance;
            }
            return result;
          },
          attr<DisplayName>("ray_cast"),
          attr<Scriptable>(),
          attr<ScriptArgs>(std::vector<std::string>{
              "scene", "from_x:float", "from_y:float", "to_x:float", "to_y:float"}),
          attr<Description>("Closest physics shape on a segment. Params: \"scene\" (object), \"from_x\", "
                            "\"from_y\", \"to_x\", \"to_y\" (float), optional \"ignore\" (object), "
                            "\"include_triggers\" (bool), \"layers\" (string: only shapes on these collision "
                            "layers, comma-separated), \"level\" (int: a floor-plane scene's level or "
                            "depth row; default the one of \"ignore\"'s body, without one every one) and "
                            "\"all_levels\" (bool: every one). Result: \"hit\", \"object_id\", \"x\", \"y\", "
                            "\"normal_x\", \"normal_y\", \"distance\".")});
  proto->addMethod(
      "circle_cast"_rkey,
      method{
          [](dynamic& self, const dynamic& p) -> dynamic {
            dynamic result;
            result["hit"_key] = false;
            result["object_id"_key] = key_t{0U};
            for (key_t name : {"x"_key, "y"_key, "normal_x"_key, "normal_y"_key, "distance"_key, "centre_x"_key,
                     "centre_y"_key})
              result[name] = 0.0f;
            auto* sc = dynamic_cast<scene*>(resolve_ref_param(p, "scene"_key).get());
            if (!sc)
              return result;
            const vec2 from{p.as<float>("from_x"_key), p.as<float>("from_y"_key)};
            const vec2 to{p.as<float>("to_x"_key), p.as<float>("to_y"_key)};
            if (auto hit = static_cast<physics_manager&>(self).circle_cast(
                    *sc, from, to, p.as<float>("radius"_key), cast_options(p))) {
              result["hit"_key] = true;
              result["object_id"_key] = hit->object_id;
              result["x"_key] = hit->point.x;
              result["y"_key] = hit->point.y;
              result["normal_x"_key] = hit->normal.x;
              result["normal_y"_key] = hit->normal.y;
              result["distance"_key] = hit->distance;
              result["centre_x"_key] = hit->centre.x;
              result["centre_y"_key] = hit->centre.y;
            }
            return result;
          },
          attr<DisplayName>("circle_cast"),
          attr<Scriptable>(),
          attr<ScriptArgs>(std::vector<std::string>{
              "scene", "from_x:float", "from_y:float", "to_x:float", "to_y:float", "radius:float"}),
          attr<Description>("The first physics shape a circle meets when it moves along a segment: the path of a "
                            "ball. Params as ray_cast, and \"radius\" (float). Result: as ray_cast, where "
                            "\"distance\" is how far the circle got, and \"centre_x\", \"centre_y\": its centre "
                            "there.")});
  (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("Physics Manager"));
  (*proto)[dynamic::CLASS].addAttribute(
      attr<Description>("Per-session Box2D simulation driver: steps every scene's physics world in "
                        "fixed sub-steps, syncs RigidbodyComponent bodies with their owning objects' "
                        "PoseComponent, and publishes collision_begin/collision_end events."));
  dynamic::addClass("genie"_key, std::move(proto));
}

} // namespace bdg::genie
