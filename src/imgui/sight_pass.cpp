// MIT License © 2026 Binary Dice Games
/// @file sight_pass.cpp
#include "src/imgui/sight_pass.hpp"
#include "src/core/hash.hpp"

#include "src/assets/asset_manager.hpp"
#include "src/config/config.hpp"
#include "src/imgui/post_processing.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/object.hpp"
#include "src/scene/occluder_index.hpp"
#include "src/scene/pose_component.hpp"
#include "src/scene/scene.hpp"
#include "src/scene/tilemap_component.hpp"
#include "src/scene/vision_component.hpp"
#include "src/scene/vision_map_component.hpp"
#include "src/vision/sight.hpp"

#include <algorithm>
#include <cmath>
#include <map>
#include <string>
#include <utility>

namespace bdg::genie {

using namespace bdg::bison;

namespace {

/// Largest side of the ground window texture.
constexpr int kMaxWindow = 512;

/// One viewport's ground window on one renderer.
struct window_state {
  gpu_dynamic_texture texture = nullptr;
  int width = 0;
  int height = 0;
  std::vector<uint8_t> pixels;
  uint64_t key = 0;
};

/// The ground windows of one renderer, by viewport state key.
struct sight_windows {
  std::map<uint64_t, window_state> by_view;
};

struct found_viewer {
  layer* lyr;
  object* obj;
  vision_component* comp;
  vec2 floor; ///< Layer coordinates.
  float distance2;
};

} // namespace

sight_rows gather_sight_viewers(
    scene& sc,
    asset_manager* assets,
    const view_2d& base,
    uint32_t mask,
    std::vector<occlusion_light>& lights,
    gpu_sight_uniforms& out,
    frame_occluders& occluders,
    const std::function<bool(const occlusion_light&)>& row_kept) {
  std::vector<found_viewer> found;
  sc.for_each_component<vision_component>(
      "VisionComponent"_key,
      [&](layer& lyr, object& obj, vision_component& v) {
        if (!v.enabled() || (v.channel() & mask) == 0 || !visible_in_tree(obj))
          return;
        vec2 offset{0.0f, 0.0f};
        if (const auto* pose = obj.component_as<pose_component>())
          offset = pose->sort_offset();
        const vec2 floor = obj.draw_transform().apply(offset);
        const vec2 d = lyr.layer_to_view(floor, base.camera) - base.camera;
        found.push_back({&lyr, &obj, &v, floor, d.x * d.x + d.y * d.y});
      });
  std::stable_sort(
      found.begin(),
      found.end(),
      [](const found_viewer& a, const found_viewer& b) {
        return a.distance2 < b.distance2;
      });

  sight_rows rows;
  const int count =
      std::min(static_cast<int>(found.size()), kMaxSightViewers);
  out.viewer_count = count;
  for (int i = 0; i < count; ++i) {
    const found_viewer& f = found[static_cast<size_t>(i)];
    const vision_component& v = *f.comp;
    const float scale = f.lyr->parallax_scale();
    const float range = std::max(v.range(), 1.0f);
    const vec2 forward = f.obj->draw_transform().apply_vector({0.0f, -1.0f});
    const float len =
        std::sqrt(forward.x * forward.x + forward.y * forward.y);

    gpu_sight_viewer& u = out.viewers[i];
    u = gpu_sight_viewer{};
    // The shader works in view space (spec/53_view_directions 3.1).
    const vec2 at = base.turn(f.lyr->layer_to_view(f.floor, base.camera));
    const vec2 facing = base.turn_vector(len > 1e-6f ? vec2{forward.x / len, forward.y / len} : vec2{0.0f, -1.0f});
    u.pos_x = at.x;
    u.pos_y = at.y;
    u.range = range * scale;
    u.near_radius = v.near_radius() * scale;
    u.facing_x = facing.x;
    u.facing_y = facing.y;
    u.cos_half_fov = sight::cos_half_fov(v.fov());
    u.requires_light = v.requires_light() ? 1.0f : 0.0f;
    u.light_threshold = v.light_threshold();
    u.occ_softness = v.softness() * scale;

    if (assets) {
      f.lyr->for_each_component<tilemap_component>(
          "TilemapComponent"_key, [&](object&, tilemap_component& map) {
            map.resolved_tileset(*assets);
          });
    }
    if (!layer_has_occluders(*f.lyr))
      continue; // no row: range and field of view only (DESIGN 3.9)
    occlusion_light ol;
    // A viewer's own row; the high bit keeps it apart from a light on the same object.
    ol.id = static_cast<uint64_t>(f.obj->id().id) | (uint64_t{1} << 40);
    ol.position = at;
    ol.range = u.range;
    ol.mask = v.occlusion_mask();
    const rect bounds{{f.floor.x - range, f.floor.y - range}, {f.floor.x + range, f.floor.y + range}};
    const auto to_view = [&](vec2 p) { return base.turn(f.lyr->layer_to_view(p, base.camera)); };
    // Blocks of the eye's own level stop it; it looks over lower ones.
    const int32_t level =
        base.pitch == view_pitch::side ? 0 : storey_under(*f.lyr, f.floor, height_of(*f.obj)).level;
    ol.edge_source = occlusion_edge_source(occluders.revision(*f.lyr), bounds, to_view, level);
    if (!row_kept || !row_kept(ol)) {
      occluders.gather(*f.lyr, bounds, ol.edges, 1, level);
      if (ol.edges.empty())
        continue;
      for (occlusion::edge& e : ol.edges) {
        e.a = to_view(e.a);
        e.b = to_view(e.b);
      }
    }
    rows.light_index[i] = static_cast<int>(lights.size());
    lights.push_back(std::move(ol));
  }
  return rows;
}

void apply_sight_rows(
    const sight_rows& rows,
    const std::vector<occlusion_light>& lights,
    const occlusion_result& built,
    gpu_sight_uniforms& out) {
  for (int i = 0; i < out.viewer_count; ++i) {
    const int index = rows.light_index[i];
    if (index < 0 || index >= static_cast<int>(built.rows.size()) ||
        index >= static_cast<int>(lights.size()) || !built.texture)
      continue;
    const occlusion_row& row = built.rows[static_cast<size_t>(index)];
    if (row.row < 0)
      continue;
    out.viewers[i].occ_row = static_cast<float>(row.row + 1);
    out.viewers[i].occ_reach = row.reach;
  }
}

ImTextureID update_sight_window(
    deferred_capable_renderer& gpu,
    uint64_t state_key,
    scene& sc,
    asset_manager* assets,
    const view_2d& base,
    uint32_t mask,
    gpu_sight_uniforms& out) {
  layer* map_layer = nullptr;
  object* map_object = nullptr;
  vision_map_component* comp = nullptr;
  sc.for_each_component<vision_map_component>(
      "VisionMapComponent"_key,
      [&](layer& lyr, object& obj, vision_map_component& m) {
        if (comp || (m.channel() & mask) == 0 || !m.memory())
          return;
        map_layer = &lyr;
        map_object = &obj;
        comp = &m;
      });
  if (!comp)
    return {};

  if (assets) {
    if (auto* map = map_object->component_as<tilemap_component>())
      map->resolved_tileset(*assets);
  }
  const vision_grid grid = vision_map_grid(*comp, *map_object);
  const tile_polygon poly = grid.grid.cell_polygon({0, 0});
  vec2 lo{1e30f, 1e30f}, hi{-1e30f, -1e30f};
  for (const vec2& corner : poly) {
    const vec2 p = grid.to_world.apply_vector(corner);
    lo = {std::min(lo.x, p.x), std::min(lo.y, p.y)};
    hi = {std::max(hi.x, p.x), std::max(hi.y, p.y)};
  }
  float spacing = std::max(
      std::min(hi.x - lo.x, hi.y - lo.y) * map_layer->parallax_scale() * 0.5f,
      1.0f);

  // The view's ground, with room for upright pixels standing below it and for
  // raised floors, drawn above their own ground.
  float raised = 0.0f;
  map_layer->for_each_component<tilemap_component>("TilemapComponent"_key, [&](object&, tilemap_component& map) {
    for (const face_ref& at : map.filled())
      raised = std::max(raised, (map.grid_elevation() + static_cast<float>(at.level)) * map.level_unit());
  });
  rect view = base.turn_rect(base.visible_rect());
  view.max.y += (128.0f + raised) / base.ground_squash();
  const float extent_x = view.max.x - view.min.x;
  const float extent_y = view.max.y - view.min.y;
  spacing = std::max(
      spacing, std::max(extent_x, extent_y) / static_cast<float>(kMaxWindow - 2));
  const int width = static_cast<int>(std::ceil(extent_x / spacing)) + 2;
  const int height = static_cast<int>(std::ceil(extent_y / spacing)) + 2;
  const vec2 origin{
      std::floor(view.min.x / spacing) * spacing,
      std::floor(view.min.y / spacing) * spacing};
  out.window_x = origin.x;
  out.window_y = origin.y;
  out.window_w = spacing * static_cast<float>(width);
  out.window_h = spacing * static_cast<float>(height);

  window_state& state = gpu.state<sight_windows>().by_view[state_key];
  if (state.width != width || state.height != height) {
    if (state.texture)
      gpu.destroy_dynamic_texture(state.texture);
    state = window_state{};
    state.width = width;
    state.height = height;
  }
  if (!state.texture)
    state.texture = gpu.create_dynamic_texture(width, height);
  if (!state.texture)
    return {};

  const vision_memory& mem = *comp->memory();
  // Recency moves with the clock: sample it in 1/64 steps of the memory time.
  const double step =
      std::max(static_cast<double>(mem.memory_time) / 64.0, 1.0 / 30.0);
  uint64_t key = kHashSeed;
  auto mix = [&key](uint64_t v) { key = hash_combine(key, v); };
  mix(reinterpret_cast<uintptr_t>(&mem));
  mix(mem.revision());
  mix(static_cast<uint64_t>(mem.clock / step));
  for (const float v :
       {origin.x,
        origin.y,
        spacing,
        base.camera.x * (1.0f - map_layer->parallax_scale()),
        base.camera.y * (1.0f - map_layer->parallax_scale()),
        static_cast<float>(base.heading),
        base.heading == view_heading::north ? 0.0f : base.camera.x,
        base.heading == view_heading::north ? 0.0f : base.camera.y,
        grid.to_world.tx,
        grid.to_world.ty})
    mix(static_cast<uint64_t>(std::llround(v * 16.0f)));

  if (key != state.key) {
    state.key = key;
    std::vector<uint8_t> pixels(
        static_cast<size_t>(width) * static_cast<size_t>(height) * 4, 0);
    const transform2d to_local = inverse_transform(grid.to_world);
    for (int y = 0; y < height; ++y) {
      for (int x = 0; x < width; ++x) {
        const vec2 at{
            origin.x + (static_cast<float>(x) + 0.5f) * spacing,
            origin.y + (static_cast<float>(y) + 0.5f) * spacing};
        const vec2 in_layer = map_layer->view_to_layer(base.unturn(at), base.camera);
        const vision_cell c =
            mem.get(grid.grid.local_to_cell(to_local.apply(in_layer)));
        uint8_t* px = pixels.data() +
            (static_cast<size_t>(y) * static_cast<size_t>(width) +
             static_cast<size_t>(x)) *
                4;
        px[0] = c.explored;
        px[1] = static_cast<uint8_t>(std::lround(mem.recency(c) * 255.0f));
        px[2] = c.visible;
        px[3] = 255;
      }
    }
    if (pixels != state.pixels) {
      state.pixels = std::move(pixels);
      gpu.update_dynamic_texture(state.texture, state.pixels.data());
    }
  }
  const ImTextureID handle = gpu.dynamic_texture_handle(state.texture);
  if (handle)
    out.has_map = 1;
  return handle;
}

} // namespace bdg::genie
