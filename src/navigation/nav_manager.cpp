// MIT License © 2026 Binary Dice Games
/// @file nav_manager.cpp
/// @brief Registers and implements the per-session navigation-mesh driver.
#include "src/navigation/nav_manager.hpp"
#include "src/assets/asset_manager.hpp"
#include "src/assets/tileset_asset.hpp"
#include "src/physics/physics_manager.hpp"
#include "src/scene/tilemap_collision.hpp"
#include "src/scene/tilemap_component.hpp"
#include "src/scene/tilemap_draw.hpp"
#include "src/scripting/script_attributes.hpp"
#include "src/scene/ref_param.hpp"

#include "src/scene/layer.hpp"
#include "src/scene/nav_blocking_component.hpp"
#include "src/scene/nav_terrain_component.hpp"
#include "src/scene/object.hpp"
#include "src/scene/rigidbody_component.hpp"
#include "src/scene/scene.hpp"

#include <algorithm>
#include <cmath>
#include <functional>
#include <string>
#include <unordered_map>
#include <unordered_set>

namespace bdg::genie {

using namespace bdg::bison;

namespace {

key_t scene_key(const scene& sc) {
  return key_t{sc.get_as<std::string>("name"_key, "")};
}

/// @brief The local shape of a `"shape"`/`"width"`/`"height"`/`"radius"`
///        component: a `rigidbody_component`'s is the one physics builds
///        (`rigidbody_collider()`); `nav_terrain_component` and
///        `nav_blocking_component` share the field convention.
body_collider local_shape(object& obj, const dynamic& comp, asset_manager* assets) {
  if (auto* rb = dynamic_cast<const rigidbody_component*>(&comp))
    return rigidbody_collider(obj, *rb, assets);
  body_collider out;
  out.circle = comp.get_as<key_t>("shape"_key, "Box"_key).id == "Circle"_key.id;
  out.radius = comp.get_as<float>("radius"_key, 0.5f);
  out.half = {0.5f * comp.get_as<float>("width"_key, 1.0f), 0.5f * comp.get_as<float>("height"_key, 1.0f)};
  return out;
}

/// @brief The world-space AABB @p shape occupies, given @p world.
rect shape_world_aabb(const transform2d& world, const body_collider& shape) {
  const vec2 half = shape.circle ? vec2{shape.radius, shape.radius} : shape.half;
  const vec2 c = shape.centre;
  return world.transform_rect(rect{{c.x - half.x, c.y - half.y}, {c.x + half.x, c.y + half.y}});
}

/// @brief True iff @p local (a point already transformed into the object's
///        own local space, i.e. `world.inverse().apply(world_point)`) is
///        inside @p shape.
bool point_in_shape_local(vec2 local, const body_collider& shape) {
  const vec2 p{local.x - shape.centre.x, local.y - shape.centre.y};
  if (shape.circle)
    return p.length() <= shape.radius;
  return std::abs(p.x) <= shape.half.x && std::abs(p.y) <= shape.half.y;
}

/// @brief Calls @p fn once per grid cell whose *center* falls inside
///        @p comp's shape (an exact, rotation-aware point-in-shape test via
///        `world.inverse()`, not just an AABB overlap -- see
///        `nav_manager.hpp`'s "Rasterizes scene geometry directly" doc
///        comment). Candidate cells are narrowed first to @p comp's world
///        AABB (`shape_world_aabb()`), so this never scans more of the grid
///        than the shape could possibly cover.
void for_each_cell_in_shape(const nav_grid& grid, object& obj, const dynamic& comp, asset_manager* assets,
                             const std::function<void(nav_cell_coord)>& fn) {
  const body_collider shape = local_shape(obj, comp, assets);
  transform2d world = obj.world_transform();
  rect world_aabb = shape_world_aabb(world, shape);
  transform2d inv = world.inverse();

  nav_cell_coord min_c = grid.world_to_cell(world_aabb.min);
  nav_cell_coord max_c = grid.world_to_cell(world_aabb.max);
  for (std::int32_t cy = min_c.cy; cy <= max_c.cy; ++cy) {
    for (std::int32_t cx = min_c.cx; cx <= max_c.cx; ++cx) {
      nav_cell_coord c{cx, cy};
      vec2 local = inv.apply(grid.cell_to_world(c));
      if (point_in_shape_local(local, shape))
        fn(c);
    }
  }
}

/// @brief Point-in-convex-polygon test (either winding).
bool point_in_convex(const std::vector<vec2>& poly, vec2 p) {
  bool pos = false, neg = false;
  for (size_t i = 0; i < poly.size(); ++i) {
    const vec2 a = poly[i];
    const vec2 b = poly[(i + 1) % poly.size()];
    const float cross = (b.x - a.x) * (p.y - a.y) - (b.y - a.y) * (p.x - a.x);
    pos = pos || cross > 0.0f;
    neg = neg || cross < 0.0f;
    if (pos && neg)
      return false;
  }
  return true;
}

/// @brief Calls @p fn for every grid cell whose centre lies in the world
///        polygon @p poly (spec/30_tilemaps/DESIGN.md section 5.3).
void for_each_cell_in_polygon(const nav_grid& grid, const std::vector<vec2>& poly,
                              const std::function<void(nav_cell_coord)>& fn) {
  if (poly.size() < 3)
    return;
  rect box{poly[0], poly[0]};
  for (vec2 p : poly) {
    box.min = {std::min(box.min.x, p.x), std::min(box.min.y, p.y)};
    box.max = {std::max(box.max.x, p.x), std::max(box.max.y, p.y)};
  }
  nav_cell_coord min_c = grid.world_to_cell(box.min);
  nav_cell_coord max_c = grid.world_to_cell(box.max);
  for (std::int32_t cy = min_c.cy; cy <= max_c.cy; ++cy)
    for (std::int32_t cx = min_c.cx; cx <= max_c.cx; ++cx)
      if (point_in_convex(poly, grid.cell_to_world({cx, cy})))
        fn({cx, cy});
}

/// @brief The tilemaps of @p sc's visible layers with a loaded tileset.
void for_each_baked_tilemap(scene& sc, asset_manager* assets,
    const std::function<void(object&, tilemap_component&, const tileset_asset&)>& fn) {
  sc.for_each_layer_ordered([&](key_t, layer& lyr) {
    if (!lyr.visible())
      return;
    lyr.for_each_descendant([&](object& obj) {
      auto* map = dynamic_cast<tilemap_component*>(obj.find_component("TilemapComponent"_key));
      if (!map)
        return;
      tileset_asset* ts = assets ? map->resolved_tileset(*assets) : map->cached_tileset();
      if (ts && ts->state() == "loaded"_key)
        fn(obj, *map, *ts);
    });
  });
}

/// @brief Per-scene baked state. `dynamic_saved_cells` holds exactly the
///        cells `tick()` itself has overridden to blocked because of a
///        `nav_blocking_component` -- see `nav_manager.hpp`'s "Static bake,
///        mutable dynamic overlay" doc comment.
struct scene_nav_state {
  std::optional<nav_grid> grid;
  float jump_height = 0.0f;
  float jump_distance = 0.0f;
  std::unordered_set<nav_cell_coord, nav_cell_coord_hash> dynamic_blocked_cells;
  std::unordered_map<nav_cell_coord, nav_cell, nav_cell_coord_hash> dynamic_saved_cells;
};

} // namespace

struct nav_manager::impl {
  std::unordered_map<key_t, scene_nav_state, key_t, key_t> scenes;

  scene_nav_state* find(key_t name) {
    auto it = scenes.find(name);
    return it == scenes.end() ? nullptr : &it->second;
  }
};

nav_bake_params nav_bake_params_from_scene(const scene& sc) {
  nav_bake_params params;
  params.cell_size = sc.get_as<float>("nav_grid_cell_size"_key, params.cell_size);
  params.mode =
      sc.get_as<key_t>("nav_mode"_key, "Topdown"_key).id == "Sideview"_key.id ? nav_mode::sideview : nav_mode::topdown;
  params.jump_height = sc.get_as<float>("nav_jump_height"_key, params.jump_height);
  params.jump_distance = sc.get_as<float>("nav_jump_distance"_key, params.jump_distance);
  params.agent_radius = sc.get_as<float>("nav_agent_radius"_key, params.agent_radius);
  params.bounds_margin = sc.get_as<float>("nav_bounds_margin"_key, params.bounds_margin);
  return params;
}

// ── construction ────────────────────────────────────────────────────────

nav_manager_ptr nav_manager::instantiate(event_manager_ptr events) {
  return std::make_shared<nav_manager>(
      dynamic::instantiate("genie"_key, "__GenieNavManager"_key), std::move(events));
}

nav_manager::nav_manager(dynamic&& base, event_manager_ptr events)
    : dynamic(std::move(base)), events_(std::move(events)), impl_(std::make_unique<impl>()) {}

nav_manager::~nav_manager() = default;

// ── bake() ──────────────────────────────────────────────────────────────

void nav_manager::bake(scene& sc, const nav_bake_params& params) {
  scene_nav_state& state = impl_->scenes[scene_key(sc)];
  state = scene_nav_state{}; // discard any previous bake and dynamic overlay.

  // Pass 0: auto-derive bounds as the union of every candidate blocking/
  // terrain shape's world AABB, expanded by bounds_margin -- genie's own
  // world extent is effectively unbounded (layer::kWorldExtent), so a grid
  // sized to "the whole world" is never safe (see nav_grid.hpp's own class
  // doc comment).
  std::optional<rect> bounds;
  auto expand_bounds = [&](const rect& r) {
    if (!bounds) {
      bounds = r;
      return;
    }
    bounds->min = {std::min(bounds->min.x, r.min.x), std::min(bounds->min.y, r.min.y)};
    bounds->max = {std::max(bounds->max.x, r.max.x), std::max(bounds->max.y, r.max.y)};
  };

  auto for_each_static_and_terrain = [&](const std::function<void(object&, dynamic&, bool /*is_blocking*/)>& fn) {
    sc.for_each_layer_ordered([&](key_t, layer& lyr) {
      if (!lyr.visible())
        return;
      lyr.for_each_descendant([&](object& obj) {
        if (auto* rb = dynamic_cast<rigidbody_component*>(obj.find_component("RigidbodyComponent"_key))) {
          if (rb->get_as<key_t>("body_type"_key, "Static"_key).id == "Static"_key.id)
            fn(obj, *rb, /*is_blocking=*/true);
        }
        if (auto* nt = dynamic_cast<nav_terrain_component*>(obj.find_component("NavTerrainComponent"_key)))
          fn(obj, *nt, /*is_blocking=*/false);
      });
    });
  };

  auto assets = assets_.lock();
  for_each_static_and_terrain([&](object& obj, dynamic& comp, bool) {
    expand_bounds(shape_world_aabb(obj.world_transform(), local_shape(obj, comp, assets.get())));
  });
  for_each_baked_tilemap(sc, assets.get(), [&](object&, tilemap_component& map, const tileset_asset&) {
    for (tile_coord chunk : tilemap_collision_chunks(map))
      expand_bounds(tilemap_chunk_world_rect(map, chunk));
  });

  if (!bounds)
    return; // nothing to bake -- state stays a fresh, un-baked scene_nav_state.

  bounds->min -= vec2{params.bounds_margin, params.bounds_margin};
  bounds->max += vec2{params.bounds_margin, params.bounds_margin};

  nav_grid grid(params.cell_size, params.mode);

  // Pass 1: mark every cell within bounds open.
  nav_cell_coord min_c = grid.world_to_cell(bounds->min);
  nav_cell_coord max_c = grid.world_to_cell(bounds->max);
  for (std::int32_t cy = min_c.cy; cy <= max_c.cy; ++cy)
    for (std::int32_t cx = min_c.cx; cx <= max_c.cx; ++cx)
      grid.mark_open({cx, cy});

  // Pass 2: block cells covered by Static rigidbody_component shapes.
  std::vector<nav_cell_coord> newly_blocked;
  for_each_static_and_terrain([&](object& obj, dynamic& comp, bool is_blocking) {
    if (!is_blocking)
      return;
    for_each_cell_in_shape(grid, obj, comp, assets.get(), [&](nav_cell_coord c) {
      grid.mark_blocked(c);
      newly_blocked.push_back(c);
    });
  });
  // Tile collision (spec/30_tilemaps/DESIGN.md section 5.3): every
  // non-None shape blocks, ramps included (navigation is top-down).
  for_each_baked_tilemap(sc, assets.get(), [&](object& obj, tilemap_component& map, const tileset_asset& ts) {
    const transform2d world = map.world_transform(&ts);
    for (tile_coord chunk : map.chunk_coords())
      for (const collision_polygon& poly : tilemap_chunk_collision(map, ts, chunk)) {
        std::vector<vec2> world_poly;
        for (vec2 p : poly)
          world_poly.push_back(world.apply(p));
        for_each_cell_in_polygon(grid, world_poly, [&](nav_cell_coord c) {
          grid.mark_blocked(c);
          newly_blocked.push_back(c);
        });
      }
  });

  // Pass 3: grow every blocked cell outward by agent_radius (Minkowski-sum
  // padding), so a point-based A* still respects agent size.
  if (params.agent_radius > 0.0f && !newly_blocked.empty()) {
    std::int32_t radius_cells = static_cast<std::int32_t>(std::ceil(params.agent_radius / params.cell_size));
    std::vector<nav_cell_coord> dilated;
    for (const nav_cell_coord& c : newly_blocked) {
      for (std::int32_t dy = -radius_cells; dy <= radius_cells; ++dy)
        for (std::int32_t dx = -radius_cells; dx <= radius_cells; ++dx)
          dilated.push_back({c.cx + dx, c.cy + dy});
    }
    for (const nav_cell_coord& c : dilated)
      grid.mark_blocked(c);
  }

  // Tile walls block the steps across them, not whole cells
  // (spec/53_view_directions/DESIGN.md section 3.7). Grown here by the exact
  // agent radius, so a doorway is not closed by the dilation above.
  for_each_baked_tilemap(sc, assets.get(), [&](object&, tilemap_component& map, const tileset_asset& ts) {
    const transform2d world = map.world_transform(&ts);
    for (tile_coord chunk : tilemap_collision_chunks(map))
      for (const collision_polygon& poly :
          tilemap_chunk_wall_collision(map, ts, chunk, std::max(0.0f, params.agent_radius))) {
        std::vector<vec2> world_poly;
        for (vec2 p : poly)
          world_poly.push_back(world.apply(p));
        grid.add_wall(std::move(world_poly));
      }
  });

  // Pass 4: apply terrain cost for nav_terrain_component shapes -- after
  // blocking, so a cost zone overlapping an obstacle never re-opens it
  // (apply_terrain_cost() is itself already a no-op on a blocked cell, but
  // running this pass last keeps the ordering intent explicit).
  for_each_static_and_terrain([&](object& obj, dynamic& comp, bool is_blocking) {
    if (is_blocking)
      return;
    float multiplier = comp.get_as<float>("cost_multiplier"_key, 1.0f);
    for_each_cell_in_shape(grid, obj, comp, assets.get(), [&](nav_cell_coord c) { grid.apply_terrain_cost(c, multiplier); });
  });
  // Tile "nav_cost" multipliers.
  for_each_baked_tilemap(sc, assets.get(), [&](object& obj, tilemap_component& map, const tileset_asset& ts) {
    const transform2d world = map.world_transform(&ts);
    const tile_grid tgrid = map.grid(&ts);
    map.for_each_chunk([&](tile_coord chunk, const int32_t* ids) {
      for (int32_t i = 0; i < kTileChunkCells; ++i) {
        if (!ids[i])
          continue;
        auto cost = ts.property(ids[i], "nav_cost");
        if (!cost || !std::holds_alternative<float>(*cost) || std::get<float>(*cost) == 1.0f)
          continue;
        auto poly = tgrid.cell_polygon(
            {chunk.x * kTileChunkSize + i % kTileChunkSize, chunk.y * kTileChunkSize + i / kTileChunkSize});
        std::vector<vec2> world_poly;
        for (int k = 0; k < poly.count; ++k)
          world_poly.push_back(world.apply(poly.points[static_cast<size_t>(k)]));
        const float multiplier = std::get<float>(*cost);
        for_each_cell_in_polygon(grid, world_poly, [&](nav_cell_coord c) { grid.apply_terrain_cost(c, multiplier); });
      }
    });
  });

  if (params.mode == nav_mode::sideview)
    grid.recompute_standable();

  state.grid = std::move(grid);
  state.jump_height = params.jump_height;
  state.jump_distance = params.jump_distance;
}

// ── tick() ──────────────────────────────────────────────────────────────

void nav_manager::release_scene_state() {
  impl_->scenes.clear();
}

void nav_manager::tick(scene& sc) {
  scene_nav_state* state = impl_->find(scene_key(sc));
  if (!state || !state->grid)
    return;

  std::unordered_set<nav_cell_coord, nav_cell_coord_hash> new_blocked;
  auto assets = assets_.lock();
  sc.for_each_component<nav_blocking_component>(
      "NavBlockingComponent"_key, [&](layer&, object& obj, nav_blocking_component& nb) {
        if (!nb.blocking())
          return;
        for_each_cell_in_shape(*state->grid, obj, nb, assets.get(), [&](nav_cell_coord c) { new_blocked.insert(c); });
      });

  bool changed = false;
  for (const nav_cell_coord& c : new_blocked) {
    if (state->dynamic_blocked_cells.count(c))
      continue; // already blocked as of last tick -- no transition.
    auto saved = state->grid->find_cell(c);
    if (saved && saved->walkable) {
      state->dynamic_saved_cells[c] = *saved;
      state->grid->mark_blocked(c);
    }
    changed = true;
  }
  for (const nav_cell_coord& c : state->dynamic_blocked_cells) {
    if (new_blocked.count(c))
      continue; // still blocked -- no transition.
    auto it = state->dynamic_saved_cells.find(c);
    if (it != state->dynamic_saved_cells.end()) {
      state->grid->set_cell_state(c, it->second);
      state->dynamic_saved_cells.erase(it);
    }
    changed = true;
  }
  state->dynamic_blocked_cells = std::move(new_blocked);

  if (changed && events_) {
    events_->send("nav_grid_changed"_key, key_t{}, nullptr);
    // Dispatched right here, same reasoning as physics_manager's own
    // publish_contact_events()/notify_trigger_overlap(): dispatch() is
    // caller-driven and never invoked implicitly by send(), and no other
    // genie call site dispatches this channel, so without this a queued
    // "nav_grid_changed" event would never actually reach a subscriber.
    events_->dispatch({"nav_grid_changed"_key});
  }
}

// ── find_path() / introspection ────────────────────────────────────────

std::optional<std::vector<vec2>> nav_manager::find_path(scene& sc, vec2 start, vec2 end, bool allow_flight) const {
  scene_nav_state* state = impl_->find(scene_key(sc));
  if (!state || !state->grid)
    return std::nullopt;
  return state->grid->find_path(start, end, state->jump_height, state->jump_distance, allow_flight);
}

void nav_manager::for_each_wall(scene& sc, const std::function<void(const std::vector<vec2>&)>& fn) const {
  if (const scene_nav_state* state = impl_->find(scene_key(sc)); state && state->grid)
    state->grid->for_each_wall(fn);
}

bool nav_manager::debug_is_baked(scene& sc) const {
  scene_nav_state* state = impl_->find(scene_key(sc));
  return state && state->grid.has_value();
}

std::size_t nav_manager::debug_cell_count(scene& sc) const {
  scene_nav_state* state = impl_->find(scene_key(sc));
  return state && state->grid ? state->grid->cell_count() : 0;
}

bool nav_manager::debug_cell_walkable(scene& sc, vec2 world_point) const {
  scene_nav_state* state = impl_->find(scene_key(sc));
  if (!state || !state->grid)
    return false;
  return state->grid->is_walkable(state->grid->world_to_cell(world_point));
}

bool nav_manager::debug_cell_dynamically_blocked(scene& sc, vec2 world_point) const {
  scene_nav_state* state = impl_->find(scene_key(sc));
  if (!state || !state->grid)
    return false;
  return state->dynamic_blocked_cells.count(state->grid->world_to_cell(world_point)) > 0;
}

void nav_manager::for_each_cell_in_view(scene& sc, const rect& view_bounds,
                                         const std::function<void(const nav_overlay_cell&)>& fn) const {
  scene_nav_state* state = impl_->find(scene_key(sc));
  if (!state || !state->grid)
    return;
  state->grid->for_each_cell([&](nav_cell_coord c, const nav_cell& cell) {
    rect cell_rect = state->grid->cell_rect(c);
    if (!cell_rect.intersects(view_bounds))
      return;
    nav_overlay_cell info;
    info.world_rect = cell_rect;
    info.walkable = cell.walkable;
    info.dynamically_blocked = state->dynamic_blocked_cells.count(c) > 0;
    info.terrain_cost = cell.terrain_cost;
    fn(info);
  });
}

// ── registration ────────────────────────────────────────────────────────

void register_nav_manager() {
  auto proto = dynamic_ptr{"__GenieNavManager"_rkey, {}};
  proto->addMethod(
      "bake"_rkey,
      method{
          [](dynamic& self, const dynamic& p) -> dynamic {
            auto* sc =
                dynamic_cast<scene*>(resolve_ref_param(p, "scene"_key).get());
            if (!sc)
              return dynamic{};
            static_cast<nav_manager&>(self).bake(*sc, nav_bake_params_from_scene(*sc));
            return dynamic{};
          },
          attr<DisplayName>("bake"),
          attr<Scriptable>(),
          attr<ScriptArgs>(std::vector<std::string>{"scene"}),
          attr<Description>(
              "Rebuilds a scene's navigation grid from scratch using its own nav_* "
              "configuration fields (nav_bake_params_from_scene()), rasterizing every "
              "Static RigidbodyComponent and NavTerrainComponent currently in the scene. "
              "Params: \"scene\" (object).")});
  proto->addMethod(
      "find_path"_rkey,
      method{
          [](dynamic& self, const dynamic& p) -> dynamic {
            dynamic result;
            result["found"_key] = false;
            // Always present: a lone "found" field would reach scripts as a
            // bare bool (single-field results are unwrapped).
            result["points"_key] = std::make_shared<dynamic>(key_t{0U});
            auto* sc =
                dynamic_cast<scene*>(resolve_ref_param(p, "scene"_key).get());
            if (!sc)
              return result;
            vec2 start{p.as<float>("start_x"_key), p.as<float>("start_y"_key)};
            vec2 end{p.as<float>("end_x"_key), p.as<float>("end_y"_key)};
            bool allow_flight = p.get_as<bool>("allow_flight"_key, false);
            auto path = static_cast<nav_manager&>(self).find_path(*sc, start, end, allow_flight);
            result["found"_key] = path.has_value();
            if (path) {
              dynamic points{key_t{0U}};
              for (std::size_t i = 0; i < path->size(); ++i) {
                dynamic pt;
                pt["x"_key] = (*path)[i].x;
                pt["y"_key] = (*path)[i].y;
                points[i] = std::make_shared<dynamic>(std::move(pt));
              }
              result["points"_key] = std::make_shared<dynamic>(std::move(points));
            }
            return result;
          },
          attr<DisplayName>("find_path"),
          attr<Scriptable>(),
          attr<ScriptArgs>(std::vector<std::string>{"scene", "start_x:float", "start_y:float", "end_x:float", "end_y:float"}),
          attr<Description>("Finds a cost-weighted path between two arbitrary world points in a "
                            "scene's already-baked grid. Params: \"scene\" (object), \"start_x\"/"
                            "\"start_y\" (float), \"end_x\"/\"end_y\" (float), \"allow_flight\" (bool, "
                            "optional, default false). Returns \"found\" (bool) and, if found, "
                            "\"points\" (array of {\"x\", \"y\"}).")});
  (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("Nav Manager"));
  (*proto)[dynamic::CLASS].addAttribute(
      attr<Description>("Per-session navigation-mesh driver: bakes a cost-weighted grid per scene from "
                        "Static RigidbodyComponent/NavTerrainComponent geometry, keeps it in sync with "
                        "NavBlockingComponent dynamic obstacles every tick, and answers find_path() "
                        "queries between arbitrary world points."));
  dynamic::addClass("genie"_key, std::move(proto));
}

} // namespace bdg::genie
