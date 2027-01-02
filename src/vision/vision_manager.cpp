// MIT License © 2026 Binary Dice Games
/// @file vision_manager.cpp
#include "src/vision/vision_manager.hpp"

#include "src/assets/asset_manager.hpp"
#include "src/config/config.hpp"
#include "src/events/event_manager.hpp"
#include "src/logging/genie_log.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/light_component.hpp"
#include "src/scene/object.hpp"
#include "src/scene/occluder_component.hpp"
#include "src/scene/occluder_index.hpp"
#include "src/scene/pose_component.hpp"
#include "src/scene/scene.hpp"
#include "src/scene/sprite_component.hpp"
#include "src/scene/tilemap_component.hpp"
#include "src/scene/vision_component.hpp"
#include "src/scene/vision_map_component.hpp"
#include "src/scripting/script_attributes.hpp"
#include "src/server/scene_manager.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <string>

namespace bdg::genie {

using namespace bdg::bison;

namespace {

/// Most cells one eye or light asks a map to update.
constexpr int64_t kMaxCellsPerSource = 65536;
/// Rows kept before the cache starts over.
constexpr size_t kMaxCachedRows = 256;

float config_bias() {
  return std::max(
      genie::config::get_as<float>("render.occlusion_bias", 1.0f), 0.0f);
}
int config_samples() {
  return std::clamp(
      genie::config::get_as<int32_t>("render.occlusion_resolution", 1024),
      64,
      4096);
}
size_t config_max_edges() {
  return static_cast<size_t>(std::max(
      genie::config::get_as<int32_t>("render.occlusion_max_edges", 4096), 16));
}

vec2 footprint_center(object& obj) {
  const auto* pose = obj.component_as<pose_component>();
  return pose ? pose->sort_offset() : vec2{0.0f, 0.0f};
}

vec2 floor_point(object& obj) {
  return obj.world_transform().apply(footprint_center(obj));
}

/// The floor point and the four corners of the footprint (DESIGN 3.4).
std::vector<vec2> sample_points(object& obj) {
  float width = 0.0f;
  float depth = 8.0f;
  if (const auto* occ = obj.component_as<occluder_component>()) {
    width = occ->footprint_width();
    depth = occ->footprint_depth();
  }
  if (width <= 0.0f) {
    if (const auto* sprite = obj.component_as<sprite_component>())
      width = sprite->width();
  }
  const vec2 c = footprint_center(obj);
  const transform2d world = obj.world_transform();
  std::vector<vec2> out{world.apply(c)};
  if (width > 0.0f && depth > 0.0f) {
    const float hw = width * 0.5f;
    const float hd = depth * 0.5f;
    for (const vec2 d :
         {vec2{-hw, -hd}, vec2{hw, -hd}, vec2{hw, hd}, vec2{-hw, hd}})
      out.push_back(world.apply(c + d));
  }
  return out;
}

/// The level whose occluders count for @p obj standing at @p floor; a
/// vertical-plane scene has none.
int32_t level_under(const scene& sc, layer& lyr, const object& obj, vec2 floor) {
  return sc.vertical_physics() ? 0 : storey_under(lyr, floor, height_of(obj)).level;
}

bool any_eye_on(const std::vector<sight::eye>& eyes, uint32_t channel) {
  return std::any_of(eyes.begin(), eyes.end(), [&](const sight::eye& e) {
    return (e.channel & channel) != 0;
  });
}

sight::verdict best_verdict(
    const std::vector<sight::eye>& eyes,
    const std::vector<sight::light>& lights,
    vec2 p,
    uint32_t channel) {
  sight::verdict best = sight::verdict::out_of_range;
  for (const sight::eye& e : eyes) {
    if ((e.channel & channel) == 0)
      continue;
    best = std::max(best, sight::judge(e, p, lights));
    if (best == sight::verdict::visible)
      break;
  }
  return best;
}

/// A rectangle of cells, both ends included.
struct cell_rect {
  int32_t x0, y0, x1, y1;
  bool contains(int32_t x, int32_t y) const {
    return x >= x0 && x <= x1 && y >= y0 && y <= y1;
  }
};

/// The cells of @p grid covering the circle @p center, @p radius.
cell_rect cells_around(const vision_grid& grid, vec2 center, float radius) {
  const transform2d to_local = inverse_transform(grid.to_world);
  int32_t x0 = INT32_MAX, y0 = INT32_MAX, x1 = INT32_MIN, y1 = INT32_MIN;
  for (const vec2 d :
       {vec2{-radius, -radius},
        vec2{radius, -radius},
        vec2{radius, radius},
        vec2{-radius, radius}}) {
    const tile_coord c = grid.grid.local_to_cell(to_local.apply(center + d));
    x0 = std::min<int32_t>(x0, c.x);
    y0 = std::min<int32_t>(y0, c.y);
    x1 = std::max<int32_t>(x1, c.x);
    y1 = std::max<int32_t>(y1, c.y);
  }
  x0 = std::max(x0 - 1, -32767);
  y0 = std::max(y0 - 1, -32767);
  x1 = std::min(x1 + 1, 32767);
  y1 = std::min(y1 + 1, 32767);
  if (static_cast<int64_t>(x1 - x0 + 1) * static_cast<int64_t>(y1 - y0 + 1) >
      kMaxCellsPerSource) {
    const tile_coord c = grid.grid.local_to_cell(to_local.apply(center));
    constexpr int32_t half = 127;
    x0 = std::max<int32_t>(x0, c.x - half);
    x1 = std::min<int32_t>(x1, c.x + half);
    y0 = std::max<int32_t>(y0, c.y - half);
    y1 = std::min<int32_t>(y1, c.y + half);
  }
  return {x0, y0, x1, y1};
}

/// The centre (first) and inset corners of a cell, in world space.
using cell_samples = std::array<vec2, kTileVertices + 1>;

cell_samples cell_points(const vision_grid& grid, tile_coord c) {
  const tile_polygon poly = grid.grid.cell_polygon(c);
  const vec2 centre = grid.grid.cell_centre(c);
  cell_samples out;
  out[0] = grid.to_world.apply(centre);
  for (size_t i = 0; i < poly.size(); ++i)
    out[i + 1] = grid.to_world.apply(centre + (poly[i] - centre) * 0.6f);
  return out;
}

/// The eyes and lights that can reach a cell: most maps have many more.
struct near_sources {
  std::vector<const sight::eye*> eyes;
  std::vector<const sight::light*> lights;

  void find(const std::vector<sight::eye>& all_eyes, const std::vector<sight::light>& all_lights,
      const cell_samples& points, uint32_t channel) {
    eyes.clear();
    lights.clear();
    float radius2 = 0.0f;
    for (const vec2& p : points) {
      const vec2 d = p - points[0];
      radius2 = std::max(radius2, d.x * d.x + d.y * d.y);
    }
    const float slack = std::sqrt(radius2) + 0.01f;
    const auto reaches = [&](vec2 from, float range) {
      const vec2 d = points[0] - from;
      const float reach = std::max(range, 0.0f) + slack;
      return d.x * d.x + d.y * d.y <= reach * reach;
    };
    for (const sight::eye& e : all_eyes)
      if ((e.channel & channel) != 0 && reaches(e.position, e.range))
        eyes.push_back(&e);
    for (const sight::light& l : all_lights)
      if (l.type != sight::light::kind::point || reaches(l.position, l.range))
        lights.push_back(&l);
  }

  float light_level(vec2 p) const {
    float level = 0.0f;
    for (const sight::light* l : lights)
      level += sight::contribution(*l, p);
    return level;
  }

  bool sees(vec2 p, float level) const {
    return std::any_of(eyes.begin(), eyes.end(), [&](const sight::eye* e) {
      return sight::judge_with(*e, p, [&] { return level; }) == sight::verdict::visible;
    });
  }
};

vec2 point_of(const dynamic& p, key_t x, key_t y) {
  return {p.get_as<float>(x, 0.0f), p.get_as<float>(y, 0.0f)};
}

uint32_t bits_of(const dynamic& p, key_t field) {
  return static_cast<uint32_t>(p.get_as<int32_t>(field, 1));
}

template <typename T>
dynamic value_reply(T v) {
  dynamic r;
  r["value"_key] = std::move(v);
  return r;
}

} // namespace

vision_manager_ptr vision_manager::instantiate(
    std::shared_ptr<event_manager> events) {
  return std::make_shared<vision_manager>(
      dynamic::instantiate("genie"_key, "__GenieVisionManager"_key),
      std::move(events));
}

vision_manager::vision_manager(
    dynamic&& base,
    std::shared_ptr<event_manager> events)
    : dynamic(std::move(base)), events_(std::move(events)) {}

vision_manager::~vision_manager() = default;

scene* vision_manager::active_scene_for_methods() const {
  auto sm = scenes_.lock();
  return sm ? sm->active_scene().get() : nullptr;
}

key_t vision_manager::name_of(const scene& sc) const {
  key_t name{};
  if (auto scenes = scenes_.lock())
    scenes->for_each_scene([&](key_t n, scene& s) {
      if (&s == &sc)
        name = n;
    });
  return name;
}

void vision_manager::resolve_tilesets(layer& lyr) {
  if (!assets_)
    return;
  lyr.for_each_component<tilemap_component>(
      "TilemapComponent"_key, [&](object&, tilemap_component& map) {
        map.resolved_tileset(*assets_);
      });
}

bool vision_manager::occluders_of(
    frame_occluders& occluders,
    layer& lyr,
    const rect& bounds,
    int32_t level,
    std::vector<occlusion::edge>& out) {
  if (!layer_has_occluders(lyr))
    return false;
  occluders.gather(lyr, bounds, out, 1, level);
  return !out.empty();
}

const std::vector<occlusion::texel>& vision_manager::row_for(
    std::vector<occlusion::edge>& edges,
    vec2 origin,
    float range,
    uint32_t mask,
    float bias) {
  occlusion::cap_edges_nearest(edges, origin, config_max_edges());
  const int samples = config_samples();
  uint64_t key = hash_edges(edges);
  auto mix = [&key](const void* data, size_t n) {
    const auto* p = static_cast<const unsigned char*>(data);
    for (size_t i = 0; i < n; ++i) {
      key ^= p[i];
      key *= 1099511628211ull;
    }
  };
  const float values[4] = {origin.x, origin.y, range, bias};
  mix(values, sizeof values);
  mix(&mask, sizeof mask);
  mix(&samples, sizeof samples);
  auto it = rows_.find(key);
  if (it == rows_.end()) {
    if (rows_.size() >= kMaxCachedRows)
      rows_.clear();
    it = rows_
             .emplace(
                 key,
                 occlusion::build_point_row(edges, origin, mask, bias, samples))
             .first;
    ++rows_built_;
  }
  return it->second;
}

std::vector<sight::eye> vision_manager::gather_eyes(scene& sc, frame_occluders& occluders) {
  std::vector<sight::eye> eyes;
  const float bias = config_bias();
  const size_t max_viewers = static_cast<size_t>(
      std::max(genie::config::get_as<int32_t>("vision.max_viewers", 16), 1));
  sc.for_each_layer_ordered([&](key_t, layer& lyr) {
    bool resolved = false;
    lyr.for_each_component<vision_component>(
        "VisionComponent"_key, [&](object& obj, vision_component& v) {
          if (!v.enabled())
            return;
          if (eyes.size() >= max_viewers) {
            if (!warned_viewer_cap_) {
              warned_viewer_cap_ = true;
              log_warning(
                  kLogScene,
                  "vision: more enabled Vision Components than "
                  "vision.max_viewers; the rest see nothing");
            }
            return;
          }
          sight::eye e;
          e.position = floor_point(obj);
          const vec2 forward =
              obj.world_transform().apply_vector({0.0f, -1.0f});
          const float len =
              std::sqrt(forward.x * forward.x + forward.y * forward.y);
          e.facing = len > 1e-6f ? forward / len : vec2{0.0f, -1.0f};
          e.range = v.range();
          e.cos_half_fov = sight::cos_half_fov(v.fov());
          e.near_radius = v.near_radius();
          e.softness = v.softness();
          e.bias = bias;
          e.mask = v.occlusion_mask();
          e.channel = v.channel();
          e.requires_light = v.requires_light();
          e.light_threshold = v.light_threshold();
          if (!resolved) {
            resolve_tilesets(lyr);
            resolved = true;
          }
          std::vector<occlusion::edge> edges;
          const float r = std::max(e.range, 1.0f);
          const rect bounds{
              {e.position.x - r, e.position.y - r},
              {e.position.x + r, e.position.y + r}};
          if (occluders_of(occluders, lyr, bounds, level_under(sc, lyr, obj, e.position), edges))
            e.row = row_for(edges, e.position, r, e.mask, bias);
          eyes.push_back(std::move(e));
        });
  });
  return eyes;
}

std::vector<sight::light> vision_manager::gather_lights(scene& sc, frame_occluders& occluders) {
  std::vector<sight::light> lights;
  const float bias = config_bias();
  const bool occlusion_on =
      genie::config::get_as<std::string>("render.occlusion_quality", "soft") !=
      "off";
  sc.for_each_component<light_component>(
      "LightComponent"_key,
      [&](layer& lyr, object& obj, light_component& l) {
        if (!visible_in_tree(obj))
          return;
        const transform2d world = obj.world_transform();
        const auto color = l.color();
        sight::light out;
        out.weight = sight::luma(color.r, color.g, color.b) * l.intensity();
        out.bias = bias;
        out.mask = l.occlusion_mask();
        out.strength = std::clamp(l.occlusion_strength(), 0.0f, 1.0f);
        const vec2 forward = world.apply_vector({0.0f, -1.0f});
        const float len =
            std::sqrt(forward.x * forward.x + forward.y * forward.y);
        const vec2 facing = len > 1e-6f ? forward / len : vec2{0.0f, -1.0f};
        const auto type = l.light_type();
        if (type.id == "Ambient"_key.id) {
          out.type = sight::light::kind::ambient;
        } else if (type.id == "Directional"_key.id) {
          out.type = sight::light::kind::directional;
          out.direction = facing;
          out.max_distance = l.occlusion_max_distance();
        } else {
          const light_placement place = l.placement(world);
          out.type = sight::light::kind::point;
          out.position = place.floor;
          out.height = place.height;
          out.range = l.range();
          out.inner = l.inner_range();
          if (l.is_spot()) {
            constexpr float kHalfRadians = 0.5f * 0.017453292519943295f;
            out.spot = true;
            out.direction = facing;
            out.cone_outer = std::cos(l.outer_angle() * kHalfRadians);
            out.cone_inner = std::cos(l.inner_angle() * kHalfRadians);
          }
        }
        if (occlusion_on && l.occludes() &&
            out.type != sight::light::kind::ambient) {
          resolve_tilesets(lyr);
          std::vector<occlusion::edge> edges;
          if (out.type == sight::light::kind::point) {
            const float r = std::max(out.range, 1.0f);
            const rect bounds{
                {out.position.x - r, out.position.y - r},
                {out.position.x + r, out.position.y + r}};
            if (occluders_of(occluders, lyr, bounds, level_under(sc, lyr, obj, out.position), edges))
              out.row = row_for(edges, out.position, r, out.mask, bias);
          } else if (occluders_of(occluders, lyr, {{-1e9f, -1e9f}, {1e9f, 1e9f}}, 0, edges)) {
            out.edges = std::move(edges);
          }
        }
        lights.push_back(std::move(out));
      });
  return lights;
}

vision_manager::world vision_manager::gather(scene& sc, bool need_lights) {
  world w;
  frame_occluders occluders; // each layer's occluders read once for eyes and lights
  w.eyes = gather_eyes(sc, occluders);
  if (need_lights ||
      std::any_of(w.eyes.begin(), w.eyes.end(), [](const sight::eye& e) {
        return e.requires_light;
      }))
    w.lights = gather_lights(sc, occluders);
  return w;
}

bool vision_manager::can_see(scene& sc, vec2 p, uint32_t channel) {
  return why(sc, p, channel) == sight::verdict::visible;
}

sight::verdict vision_manager::why(scene& sc, vec2 p, uint32_t channel) {
  const world w = gather(sc, false);
  if (!any_eye_on(w.eyes, channel) && !warned_no_eye_) {
    warned_no_eye_ = true;
    log_warning(
        kLogScene,
        "vision: no enabled Vision Component on the queried channel; "
        "nothing is visible");
  }
  return best_verdict(w.eyes, w.lights, p, channel);
}

float vision_manager::visibility_in(
    const world& w,
    object& obj,
    uint32_t channel) const {
  const std::vector<vec2> points = sample_points(obj);
  int seen = 0;
  for (const vec2& p : points)
    seen += best_verdict(w.eyes, w.lights, p, channel) ==
            sight::verdict::visible
        ? 1
        : 0;
  return static_cast<float>(seen) / static_cast<float>(points.size());
}

float vision_manager::visibility_of(scene& sc, object& obj, uint32_t channel) {
  return visibility_in(gather(sc, false), obj, channel);
}

bool vision_manager::line_of_sight(scene& sc, vec2 a, vec2 b, uint32_t mask, int32_t level) {
  const rect bounds{
      {std::min(a.x, b.x), std::min(a.y, b.y)},
      {std::max(a.x, b.x), std::max(a.y, b.y)}};
  std::vector<occlusion::edge> edges;
  int next = 1;
  sc.for_each_layer_ordered([&](key_t, layer& lyr) {
    resolve_tilesets(lyr);
    if (layer_has_occluders(lyr))
      next = gather_occluder_edges(lyr, bounds, edges, next, level);
  });
  return sight::segment_clear(edges, a, b, mask, config_bias());
}

float vision_manager::light_level(scene& sc, vec2 p) {
  frame_occluders occluders;
  return sight::light_level(gather_lights(sc, occluders), p);
}

std::shared_ptr<vision_memory> vision_manager::memory_of(
    key_t scene_name,
    key_t object_id) {
  map_record& rec = maps_[{
      static_cast<uint32_t>(scene_name.id),
      static_cast<uint32_t>(object_id.id)}];
  if (!rec.memory) {
    rec.memory = std::make_shared<vision_memory>();
    rec.memory->clock = clock_;
  }
  return rec.memory;
}

void vision_manager::reset() {
  // Components keep their pointers: empty the cells in place.
  for (auto& [key, rec] : maps_)
    rec.memory->clear();
  rows_.clear();
  map_updated_ = false;
  warned_no_eye_ = false;
  warned_viewer_cap_ = false;
}

void vision_manager::reveal(
    scene& sc,
    key_t map_id,
    const std::vector<int32_t>& cells) {
  if (map_id.id == 0U)
    return;
  const std::shared_ptr<vision_memory> mem = memory_of(name_of(sc), map_id);
  for (size_t i = 0; i + 1 < cells.size(); i += 2) {
    const tile_coord c{cells[i], cells[i + 1]};
    vision_cell v = mem->get(c);
    v.explored = 255;
    mem->set(c, v);
  }
}

void vision_manager::clear(scene& sc, key_t map_id) {
  if (map_id.id == 0U) {
    reset();
    return;
  }
  memory_of(name_of(sc), map_id)->clear();
}

void vision_manager::reset_targets(scene& sc) {
  sc.for_each_layer_ordered([&](key_t, layer& lyr) {
    lyr.for_each_component<sight_target_component>(
        "SightTargetComponent"_key,
        [](object&, sight_target_component& t) { t.state() = sight_state{}; });
  });
}

void vision_manager::reset_clock(float preroll) {
  last_tick_.reset();
  preroll_ = preroll;
}

void vision_manager::tick(scene& sc) {
  const auto now = std::chrono::steady_clock::now();
  float dt = preroll_;
  if (last_tick_)
    dt = std::clamp(
        std::chrono::duration<float>(now - *last_tick_).count(), 0.0f, 0.25f);
  preroll_ = 0.0f;
  last_tick_ = now;
  tick(sc, scaled_dt(time_, dt));
}

void vision_manager::tick(scene& sc, float dt) {
  clock_ += dt;
  since_map_update_ += dt;
  bool has_maps = false;
  bool has_targets = false;
  sc.for_each_layer_ordered([&](key_t, layer& lyr) {
    lyr.for_each_component<vision_map_component>(
        "VisionMapComponent"_key,
        [&](object&, vision_map_component&) { has_maps = true; });
    lyr.for_each_component<sight_target_component>(
        "SightTargetComponent"_key,
        [&](object&, sight_target_component&) { has_targets = true; });
  });
  if (!has_maps && !has_targets)
    return; // nothing to keep up to date (DESIGN goal 3)

  const float hz = std::max(
      genie::config::get_as<float>("vision.map_update_hz", 30.0f), 1.0f);
  const bool update_map_now =
      has_maps && (!map_updated_ || since_map_update_ >= 1.0f / hz - 1e-4f);
  const world w = gather(sc, update_map_now);
  if (has_maps) {
    const key_t scene_name = name_of(sc);
    sc.for_each_layer_ordered([&](key_t, layer& lyr) {
      lyr.for_each_component<vision_map_component>(
          "VisionMapComponent"_key,
          [&](object& obj, vision_map_component& m) {
            std::shared_ptr<vision_memory> mem =
                memory_of(scene_name, obj.id());
            mem->clock = clock_;
            mem->memory_time = m.memory_time();
            maps_[{static_cast<uint32_t>(scene_name.id),
                   static_cast<uint32_t>(obj.id().id)}]
                .persist = m.persist();
            if (m.memory() != mem)
              m.attach_memory(std::move(mem));
          });
    });
    if (update_map_now) {
      update_maps(sc, w);
      since_map_update_ = 0.0f;
      map_updated_ = true;
    }
  }
  if (has_targets)
    update_targets(sc, w, dt);
}

void vision_manager::update_maps(scene& sc, const world& w) {
  sc.for_each_layer_ordered([&](key_t, layer& lyr) {
    lyr.for_each_component<vision_map_component>(
        "VisionMapComponent"_key,
        [&](object& obj, vision_map_component& comp) {
          if (!comp.memory())
            return;
          vision_memory& mem = *comp.memory();
          if (assets_) {
            if (auto* map = obj.component_as<tilemap_component>())
              map->resolved_tileset(*assets_);
          }
          const vision_grid grid = vision_map_grid(comp, obj);
          near_sources near;
          const auto update_cell = [&](tile_coord c) {
            const cell_samples points = cell_points(grid, c);
            near.find(w.eyes, w.lights, points, comp.channel());
            int seen = 0;
            float level = 0.0f;
            if (!near.eyes.empty() || !near.lights.empty())
              for (const vec2& p : points) {
                const float at = near.light_level(p);
                seen += near.sees(p, at) ? 1 : 0;
                level += std::clamp(at, 0.0f, 1.0f);
              }
            const float count = static_cast<float>(points.size());
            const float fraction = static_cast<float>(seen) / count;
            level /= count;
            vision_cell v = mem.get(c);
            v.visible = seen > 0
                ? static_cast<uint8_t>(
                      std::max(1.0f, std::round(fraction * 255.0f)))
                : 0;
            v.illuminated =
                static_cast<uint8_t>(std::round(level * 255.0f));
            if (seen > 0) {
              v.last_seen = clock_;
              if (fraction >= comp.explore_threshold())
                v.explored = 255;
            }
            mem.set(c, v);
          };

          std::vector<cell_rect> areas;
          for (const sight::eye& e : w.eyes)
            if ((e.channel & comp.channel()) != 0)
              areas.push_back(cells_around(grid, e.position, e.range));
          for (const sight::light& l : w.lights)
            if (l.type == sight::light::kind::point)
              areas.push_back(cells_around(grid, l.position, l.range));
          // The areas overlap: each cell is updated for the first that has it.
          const auto covered = [&](int32_t x, int32_t y, size_t count) {
            return std::any_of(areas.begin(), areas.begin() + static_cast<std::ptrdiff_t>(count),
                [&](const cell_rect& a) { return a.contains(x, y); });
          };
          // Cells seen or lit last time may no longer be.
          std::vector<tile_coord> left;
          mem.for_each([&](tile_coord c, const vision_cell& v) {
            if ((v.visible > 0 || v.illuminated > 0) && !covered(c.x, c.y, areas.size()))
              left.push_back(c);
          });
          for (const tile_coord c : left)
            update_cell(c);
          for (size_t i = 0; i < areas.size(); ++i)
            for (int32_t y = areas[i].y0; y <= areas[i].y1; ++y)
              for (int32_t x = areas[i].x0; x <= areas[i].x1; ++x)
                if (!covered(x, y, i))
                  update_cell({x, y});
        });
  });
}

void vision_manager::update_targets(scene& sc, const world& w, float dt) {
  std::vector<std::pair<key_t, bool>> changes;
  sc.for_each_layer_ordered([&](key_t, layer& lyr) {
    lyr.for_each_component<sight_target_component>(
        "SightTargetComponent"_key,
        [&](object& obj, sight_target_component& target) {
          sight_state& s = target.state();
          s.visibility = visibility_in(w, obj, target.channel());
          // Fractions are multiples of a fifth: the slack is for rounding.
          const bool seen = s.visibility > 0.0f &&
              s.visibility >= target.visible_threshold() - 1e-3f;
          if (seen) {
            s.since_seen = 0.0f;
            s.ever_seen = true;
            s.last_seen_time = clock_;
            s.last_seen_position = floor_point(obj);
          } else {
            s.since_seen += dt;
          }
          const bool visible =
              seen || (s.visible && s.since_seen < target.grace_time());
          if (visible != s.visible)
            changes.emplace_back(obj.id(), visible);
          s.visible = visible;
          const float goal =
              !target.hide_when_unseen() || visible ? 1.0f : 0.0f;
          const float fade = target.fade_time();
          if (!s.evaluated || fade <= 0.0f || !target.hide_when_unseen())
            s.alpha = goal;
          else
            s.alpha += std::clamp(goal - s.alpha, -dt / fade, dt / fade);
          s.evaluated = true;
        });
  });
  if (!events_ || changes.empty())
    return;
  for (const auto& [id, visible] : changes)
    events_->send(
        visible ? "sight_visible"_key : "sight_hidden"_key, id, nullptr);
  events_->dispatch({"sight_visible"_key, "sight_hidden"_key});
}

// ── Save data ───────────────────────────────────────────────────────────────

dynamic_ptr vision_manager::capture() {
  dynamic_ptr out{std::make_shared<dynamic>()};
  int32_t count = 0;
  for (const auto& [key, rec] : maps_) {
    if (!rec.persist)
      continue;
    std::vector<float> cells; // [x, y, explored, age (-1: never seen)]...
    rec.memory->for_each([&](tile_coord c, const vision_cell& v) {
      if (v.explored == 0 && v.last_seen < 0.0)
        return;
      cells.insert(
          cells.end(),
          {static_cast<float>(c.x),
           static_cast<float>(c.y),
           v.explored ? 1.0f : 0.0f,
           v.last_seen < 0.0 ? -1.0f
                             : static_cast<float>(clock_ - v.last_seen)});
    });
    if (cells.empty())
      continue;
    dynamic_ptr entry{std::make_shared<dynamic>()};
    (*entry)["scene"_key] = static_cast<int32_t>(key.first);
    (*entry)["object"_key] = static_cast<int32_t>(key.second);
    (*entry)["cells"_key] = std::move(cells);
    (*out)[key_t{"map" + std::to_string(count++)}] = entry;
  }
  (*out)["count"_key] = count;
  return out;
}

void vision_manager::restore(const dynamic_ptr& data) {
  reset();
  if (!data)
    return;
  const int32_t count = data->get_as<int32_t>("count"_key, 0);
  for (int32_t i = 0; i < count; ++i) {
    const auto* entry =
        data->findField<dynamic_ptr>(key_t{"map" + std::to_string(i)});
    if (!entry || !*entry)
      continue;
    const auto* cells =
        (*entry)->findField<std::vector<float>>("cells"_key);
    if (!cells)
      continue;
    auto mem = memory_of(
        key_t{static_cast<hash_t>(
            (*entry)->get_as<int32_t>("scene"_key, 0))},
        key_t{static_cast<hash_t>(
            (*entry)->get_as<int32_t>("object"_key, 0))});
    mem->clock = clock_;
    for (size_t k = 0; k + 3 < cells->size(); k += 4) {
      vision_cell v;
      v.explored = (*cells)[k + 2] > 0.0f ? 255 : 0;
      // The clock may be younger than the age: keep the age, not the time.
      if ((*cells)[k + 3] >= 0.0f)
        v.last_seen = clock_ - (*cells)[k + 3];
      mem->set(
          {static_cast<int32_t>((*cells)[k]),
           static_cast<int32_t>((*cells)[k + 1])},
          v);
    }
  }
}

// ── Registration ────────────────────────────────────────────────────────────

void register_vision_manager() {
  auto proto = dynamic_ptr{"__GenieVisionManager"_rkey, {}};
  using method_fn = dynamic (*)(vision_manager&, scene&, const dynamic&);
  auto add = [&](const char* name,
                 std::vector<std::string> args,
                 method_fn fn,
                 const char* description) {
    register_key_name(hash(name), name);
    proto->addMethod(
        key_t{name},
        method{
            [fn](dynamic& self, const dynamic& p) -> dynamic {
              auto& vm = static_cast<vision_manager&>(self);
              scene* sc = vm.active_scene_for_methods();
              return sc ? fn(vm, *sc, p) : dynamic{};
            },
            attr<DisplayName>(name),
            attr<Scriptable>(),
            attr<ScriptArgs>(std::move(args)),
            attr<Description>(description)});
  };

  add(
      "can_see",
      {"x:float", "y:float", "channel:int"},
      [](vision_manager& vm, scene& sc, const dynamic& p) {
        return value_reply(vm.can_see(
            sc, point_of(p, "x"_key, "y"_key), bits_of(p, "channel"_key)));
      },
      "Whether a viewer of {channel} sees the point {x, y}.");
  add(
      "why",
      {"x:float", "y:float", "channel:int"},
      [](vision_manager& vm, scene& sc, const dynamic& p) {
        return value_reply(std::string{sight::verdict_name(vm.why(
            sc, point_of(p, "x"_key, "y"_key), bits_of(p, "channel"_key)))});
      },
      "\"visible\", \"out_of_range\", \"out_of_view\", \"blocked\" or "
      "\"dark\".");
  add(
      "visibility_of",
      {"object:int", "channel:int"},
      [](vision_manager& vm, scene& sc, const dynamic& p) {
        object* obj = sc.find_object(
            key_t{static_cast<hash_t>(p.get_as<int32_t>("object"_key, 0))});
        return value_reply(
            obj ? vm.visibility_of(sc, *obj, bits_of(p, "channel"_key))
                : 0.0f);
      },
      "Fraction of the sample points of object {object} (an id) seen.");
  add(
      "line_of_sight",
      {"x0:float", "y0:float", "x1:float", "y1:float", "mask:int", "level:int"},
      [](vision_manager& vm, scene& sc, const dynamic& p) {
        return value_reply(vm.line_of_sight(
            sc,
            point_of(p, "x0"_key, "y0"_key),
            point_of(p, "x1"_key, "y1"_key),
            bits_of(p, "mask"_key),
            p.get_as<int32_t>("level"_key, 0)));
      },
      "Whether no occluder of {mask} standing on {level} (default 0) crosses the segment.");
  add(
      "light_level",
      {"x:float", "y:float"},
      [](vision_manager& vm, scene& sc, const dynamic& p) {
        return value_reply(vm.light_level(sc, point_of(p, "x"_key, "y"_key)));
      },
      "The illumination level at {x, y}.");
  add(
      "reveal",
      {"map:int", "cells"},
      [](vision_manager& vm, scene& sc, const dynamic& p) {
        std::vector<int32_t> cells;
        if (const field* f = p.findField("cells"_key)) {
          if (f->is<std::vector<int32_t>>())
            cells = f->as<std::vector<int32_t>>();
          else if (f->is<std::vector<float>>())
            for (float v : f->as<std::vector<float>>())
              cells.push_back(static_cast<int32_t>(std::floor(v)));
        }
        vm.reveal(
            sc,
            key_t{static_cast<hash_t>(p.get_as<int32_t>("map"_key, 0))},
            cells);
        return dynamic{};
      },
      "Marks cells [x0, y0, ...] of map object {map} (an id) as explored.");
  add(
      "clear",
      {"map:int"},
      [](vision_manager& vm, scene& sc, const dynamic& p) {
        vm.clear(
            sc, key_t{static_cast<hash_t>(p.get_as<int32_t>("map"_key, 0))});
        return dynamic{};
      },
      "Forgets the cells of map object {map} (an id), or of every map (0).");
  (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("Vision Manager"));
  dynamic::addClass("genie"_key, std::move(proto));
}

} // namespace bdg::genie
