// MIT License © 2026 Binary Dice Games
/// @file frame_lights.cpp
#include "src/imgui/frame_lights.hpp"

#include "src/imgui/light_selection.hpp"
#include "src/imgui/occlusion_pass.hpp"
#include "src/imgui/sight_pass.hpp"
#include "src/imgui/viewport_common.hpp"
#include "src/logging/genie_log.hpp"
#include "src/perf/perf_monitor.hpp"
#include "src/render/deferred_renderer.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/light_component.hpp"
#include "src/scene/object.hpp"
#include "src/scene/occluder_index.hpp"
#include "src/scene/scene.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <utility>

#if defined(GENIE_SDL3_GPU_ENABLED) || defined(GENIE_SDL3_GL_ENABLED)

namespace bdg::genie::viewport {

using namespace bdg::bison;

namespace {

/// A visible light of the scene.
struct found_light {
  layer* light_layer;
  object* obj;
  light_component* light;
  light_rank rank;
  bool in_view;
  bool ambient;
};

/// A light that wants one of the shadow mask's channels.
struct shadow_candidate {
  int uniform_index = 0;
  float score = 0.0f;
  uint64_t id = 0;
  float strength = 1.0f;
  shadow_light light;
};

/// A light blocked by occluders (spec/50_light_occlusion/DESIGN.md): it gets
/// a row of the occlusion map once all of them are known.
struct occlusion_candidate {
  int uniform_index = 0;
  float strength = 1.0f, softness = 0.0f;
};

float luminance(const color3& c) {
  return c.r * 0.2126f + c.g * 0.7152f + c.b * 0.0722f;
}

/// Everything collect_frame_lights() gathers on the way.
class light_collector {
 public:
  light_collector(deferred_capable_renderer& gpu, scene& sc, const light_request& request, frame_lights& out)
      : gpu_(gpu),
        scene_(sc),
        request_(request),
        view_(request.view),
        side_(request.view.pitch == view_pitch::side),
        uniforms_(out.uniforms),
        out_(out) {}

  void run();

 private:
  void count(perf::counter_id id, size_t value) const {
    if (request_.measured)
      perf::monitor::instance().add(id, static_cast<double>(value));
  }

  void find_lights();
  void keep_the_most_relevant();
  void add_light(const found_light& entry);
  void add_occlusion(
      const found_light& entry, const light_placement& place, int32_t level, gpu_light_uniform& u, vec2 travel);
  void add_shadow(const found_light& entry, const light_placement& place, const gpu_light_uniform& u, vec2 travel);
  void pick_shadow_lights();
  void build_occlusion();

  deferred_capable_renderer& gpu_;
  scene& scene_;
  const light_request& request_;
  const view_2d& view_;
  const bool side_;
  gpu_lighting_uniforms& uniforms_;
  frame_lights& out_;

  std::vector<found_light> found_;
  std::vector<shadow_candidate> shadow_candidates_;
  std::vector<occlusion_candidate> occlusion_candidates_;
  std::vector<occlusion_light> occlusion_lights_;
  frame_occluders occluders_; // occluder components read once for all lights
};

void light_collector::find_lights() {
  scene_.for_each_component<light_component>(
      "LightComponent"_key, [&](layer& light_layer, object& obj, light_component& light) {
        if (!visible_in_tree(obj))
          return;
        const auto type = light.light_type().id;
        found_light entry{&light_layer, &obj, &light, {}, true, type == "Ambient"_key.id};
        entry.rank.directional = type == "Directional"_key.id;
        entry.rank.id = obj.id().id;
        entry.rank.chosen_before = light.chosen();
        float area = 0.0f;
        if (!entry.rank.directional && !entry.ambient) {
          // A Point light is in view when its range circle reaches the view.
          const vec2 at = light_layer.layer_to_view(light.placement(obj.draw_transform()).floor, view_.camera);
          const float reach = light.range() * light_layer.parallax_scale();
          const rect seen = view_.visible_rect();
          const float w = std::min(at.x + reach, seen.max.x) - std::max(at.x - reach, seen.min.x);
          float h = std::min(at.y + reach, seen.max.y) - std::max(at.y - reach, seen.min.y);
          // From the side a light's height, not its floor point, is screen up.
          if (side_)
            h = std::max(h, 1.0f);
          else // what it lights on a raised floor is drawn that much higher
            h = std::max(h, std::min(at.y + reach, seen.max.y + std::max(height_of(obj), 0.0f)) -
                    std::max(at.y - reach, seen.min.y));
          entry.in_view = w >= 0.0f && h >= 0.0f;
          area = std::max(w, 0.0f) * std::max(h, 0.0f);
        }
        entry.rank.score = light.intensity() * luminance(light.color()) * area;
        found_.push_back(entry);
      });
  count(perf::counter_id::lights_total, found_.size());
  count(perf::counter_id::lights_in_view,
      static_cast<size_t>(std::count_if(found_.begin(), found_.end(), [](const found_light& l) { return l.in_view; })));
}

void light_collector::keep_the_most_relevant() {
  if (found_.size() <= static_cast<size_t>(kMaxLights))
    return;
  std::erase_if(found_, [](const found_light& l) { return !l.in_view; });
  if (found_.size() <= static_cast<size_t>(kMaxLights))
    return;
  // Ambient lights only add up: one slot holds them all.
  color3 ambient_sum{0.0f, 0.0f, 0.0f};
  bool merged_ambient = false;
  for (const found_light& l : found_) {
    if (!l.ambient)
      continue;
    const color3 c = l.light->color();
    ambient_sum.r += c.r * l.light->intensity();
    ambient_sum.g += c.g * l.light->intensity();
    ambient_sum.b += c.b * l.light->intensity();
    merged_ambient = true;
  }
  if (merged_ambient) {
    std::erase_if(found_, [](const found_light& l) { return l.ambient; });
    gpu_light_uniform& u = uniforms_.lights[uniforms_.light_count++];
    u = {};
    u.color_r = ambient_sum.r;
    u.color_g = ambient_sum.g;
    u.color_b = ambient_sum.b;
    u.intensity = 1.0f;
    u.light_type = 2;
    u._pad0 = -1.0f; // shadow channel: none
  }
  std::vector<light_rank> ranks;
  ranks.reserve(found_.size());
  for (const found_light& l : found_)
    ranks.push_back(l.rank);
  const std::vector<size_t> chosen = select_lights(ranks, kMaxLights - (merged_ambient ? 1 : 0));
  std::vector<found_light> kept;
  kept.reserve(chosen.size());
  for (const found_light& l : found_)
    l.light->set_chosen(false);
  for (const size_t i : chosen)
    kept.push_back(found_[i]);
  count(perf::counter_id::lights_dropped, found_.size() - kept.size());
  found_ = std::move(kept);
}

// Lights are projected into the reference plane with their own layer's view
// (position and range), so the lighting shader's UV -> world reconstruction
// from the base camera stays unchanged (spec/25_camera_parallax section 6.6).
void light_collector::add_light(const found_light& entry) {
  layer& light_layer = *entry.light_layer;
  light_component& light = *entry.light;
  light.set_chosen(true);

  const transform2d world = entry.obj->draw_transform();
  // A Point light is placed by the floor point it stands on and its height
  // above it (spec/33 section 3.7).
  const light_placement place = light.placement(world);
  // The lighting pass works in view space (spec/53_view_directions 3.1):
  // positions, directions and occluders are turned here.
  vec2 light_pos = view_.turn(light_layer.layer_to_view(place.floor, view_.camera));
  // The height is measured on screen, so it scales like its layer.
  float light_height = place.height * light_layer.parallax_scale();
  // A side view lights the view plane: screen up is height, so the light
  // stands where its height puts it (spec/55_side_view 3.6).
  if (side_) {
    light_pos.y = view_.camera.y - (height_of(*entry.obj) + light_height + view_.lift);
    light_height = view_.level_height;
  }

  const bool directional = entry.rank.directional;
  vec2 dir{0.0f, -1.0f};
  vec2 travel{0.0f, -1.0f};
  float dir_z = 0.0f;
  if (directional) {
    // "elevation" tilts the light toward the viewer side (+depth), so it
    // also lights flat, normal-less surfaces: xy scaled by cos, z = sin.
    dir = view_.turn_vector(world.apply_vector({0.0f, -1.0f}));
    const float len = std::sqrt(dir.x * dir.x + dir.y * dir.y);
    if (len > 1e-6f)
      dir = {dir.x / len, dir.y / len};
    travel = dir;
    const float elevation = light.elevation_radians();
    dir = {dir.x * std::cos(elevation), dir.y * std::cos(elevation)};
    dir_z = std::sin(elevation);
  }

  gpu_light_uniform& u = uniforms_.lights[uniforms_.light_count];
  u.pos_x = light_pos.x;
  u.pos_y = light_pos.y;
  u.pos_z = light_height;
  u.dir_x = dir.x;
  u.dir_y = dir.y;
  u._pad1 = dir_z;
  const color3 light_color = light.color();
  u.color_r = light_color.r;
  u.color_g = light_color.g;
  u.color_b = light_color.b;
  u.intensity = light.intensity();
  u.range = light.range() * light_layer.parallax_scale();
  u.light_type = entry.ambient ? 2 : (directional ? 1 : 0);
  u.cone_outer = u.cone_inner = 0.0f;
  if (!directional && !entry.ambient) {
    // Point light: inner radius (full brightness) and the spot cone, whose
    // forward direction is the object's local up (spec/33 section 3.7).
    u._pad1 = light.inner_range() * light_layer.parallax_scale();
    if (light.is_spot()) {
      const vec2 forward = view_.turn_vector(world.apply_vector({0.0f, -1.0f}));
      const float len = std::sqrt(forward.x * forward.x + forward.y * forward.y);
      u.dir_x = len > 1e-6f ? forward.x / len : 0.0f;
      u.dir_y = len > 1e-6f ? forward.y / len : -1.0f;
      constexpr float kHalfRadians = 0.5f * 0.017453292519943295f;
      u.cone_outer = 1.0f + std::cos(light.outer_angle() * kHalfRadians);
      u.cone_inner = 1.0f + std::cos(light.inner_angle() * kHalfRadians);
    }
  }
  u._pad0 = -1.0f; // shadow channel: none (spec/33_2d_shadows/DESIGN.md 3.4)
  u._pad2 = 0.0f;  // shadow strength
  u.occ_row = 0.0f; // not occluded
  // A Point light stands on a storey: it lights from there, past the blocks of
  // lower ones (spec/54_tilemap_levels 3.6).
  storey floor;
  if (!side_ && !directional && !entry.ambient && view_.level_height > 0.0f)
    floor = storey_under(light_layer, place.floor, height_of(*entry.obj));
  u.occ_origin_x = floor.height * light_layer.parallax_scale();
  if (request_.settings.occlusion != occlusion_quality::Off && !entry.ambient && light.occludes())
    add_occlusion(entry, place, floor.level, u, travel);
  // From the side, shadows are cast within the focused depth row only.
  if (request_.settings.shadows != shadow_quality::Off && !entry.ambient && light.casts_shadows() &&
      (!side_ || in_focus_row(view_, place.floor, view_.level_height)))
    add_shadow(entry, place, u, travel);
  ++uniforms_.light_count;
}

void light_collector::add_occlusion(
    const found_light& entry, const light_placement& place, int32_t level, gpu_light_uniform& u, vec2 travel) {
  layer& light_layer = *entry.light_layer;
  const light_component& light = *entry.light;
  const bool directional = entry.rank.directional;
  const vec2 camera = view_.camera;
  occlusion_light ol;
  ol.id = static_cast<uint64_t>(entry.obj->id().id);
  ol.directional = directional;
  ol.mask = light.occlusion_mask();
  rect bounds;
  if (directional) {
    ol.travel = travel;
    ol.max_distance = light.occlusion_max_distance();
    const rect seen = view_.visible_rect();
    ol.view = view_.turn_rect(seen);
    const vec2 a = light_layer.view_to_layer(seen.min, camera);
    const vec2 b = light_layer.view_to_layer(seen.max, camera);
    const float pad = ol.max_distance + 1.0f;
    bounds = rect{{std::min(a.x, b.x) - pad, std::min(a.y, b.y) - pad},
        {std::max(a.x, b.x) + pad, std::max(a.y, b.y) + pad}};
  } else {
    ol.position = {u.pos_x, u.pos_y};
    ol.range = u.range;
    const float r = std::max(light.range(), 1.0f);
    bounds = rect{{place.floor.x - r, place.floor.y - r}, {place.floor.x + r, place.floor.y + r}};
  }
  if (side_) {
    // The view plane: the faces of the light's own depth row, so light
    // never leaks between rows (spec/55_side_view 3.6).
    if (view_.heading == view_heading::north) {
      const float r =
          directional ? ol.max_distance + view_.visible_rect().max.x - camera.x : std::max(light.range(), 1.0f);
      const vec2 at = directional ? camera : ol.position;
      occluders_.gather_slice(light_layer, grid_index(entry.obj->world_transform().ty, view_.level_height),
          view_.level_height, {0.0f, camera.y - view_.lift}, rect{{at.x - r, at.y - r}, {at.x + r, at.y + r}},
          ol.edges);
    }
  } else {
    const auto to_view = [&](vec2 p) { return view_.turn(light_layer.layer_to_view(p, camera)); };
    ol.edge_source = occlusion_edge_source(occluders_.revision(light_layer), bounds, to_view, level);
    if (!occlusion_row_kept(gpu_, request_.state_key, ol, request_.settings.occlusion_map())) {
      occluders_.gather(light_layer, bounds, ol.edges, 1, level);
      for (occlusion::edge& e : ol.edges) {
        e.a = to_view(e.a);
        e.b = to_view(e.b);
      }
    }
  }
  occlusion_candidates_.push_back({uniforms_.light_count, std::clamp(light.occlusion_strength(), 0.0f, 1.0f),
      std::max(light.occlusion_softness(), 0.0f) * light_layer.parallax_scale()});
  occlusion_lights_.push_back(std::move(ol));
}

void light_collector::add_shadow(
    const found_light& entry, const light_placement& place, const gpu_light_uniform& u, vec2 travel) {
  const light_component& light = *entry.light;
  shadow_candidate cand;
  cand.uniform_index = uniforms_.light_count;
  cand.score = light.intensity() * luminance(light.color());
  cand.id = entry.obj->id().id;
  cand.strength = std::clamp(light.shadow_strength(), 0.0f, 1.0f);
  cand.light.softness_world = std::max(light.shadow_softness(), 0.0f);
  shadow::light_desc& desc = cand.light.desc;
  desc.directional = entry.rank.directional;
  desc.position =
      side_ ? vec2{u.pos_x, view_.camera.y - (height_of(*entry.obj) + view_.lift)} : view_.turn(place.floor);
  desc.height = place.height;
  desc.travel = travel;
  desc.elevation = light.elevation_radians();
  desc.max_length = light.shadow_max_length();
  desc.range = desc.directional ? 0.0f : (light.shadow_range() > 0.0f ? light.shadow_range() : light.range());
  shadow_candidates_.push_back(cand);
}

// The (at most kMaxShadowLights) lights that cast shadows this frame:
// Directional first, then by brightness, ties by object id
// (spec/33_2d_shadows/DESIGN.md section 3.4).
void light_collector::pick_shadow_lights() {
  std::stable_sort(shadow_candidates_.begin(), shadow_candidates_.end(),
      [](const shadow_candidate& l, const shadow_candidate& r) {
        if (l.light.desc.directional != r.light.desc.directional)
          return l.light.desc.directional;
        if (l.score != r.score)
          return l.score > r.score;
        return l.id < r.id;
      });
  for (size_t i = 0; i < shadow_candidates_.size() && i < static_cast<size_t>(kMaxShadowLights); ++i) {
    shadow_candidate& c = shadow_candidates_[i];
    c.light.channel = static_cast<int>(i);
    out_.shadows.push_back(c.light);
    uniforms_.lights[c.uniform_index]._pad0 = static_cast<float>(i);
    uniforms_.lights[c.uniform_index]._pad2 = c.strength;
  }
  if (shadow_candidates_.size() > static_cast<size_t>(kMaxShadowLights)) {
    static bool warned = false;
    if (!warned) {
      warned = true;
      log_warning(kLogRendering,
          "more than 4 lights have \"Cast Shadows\" on; only the 4 brightest cast shadows");
    }
  }
  count(perf::counter_id::shadow_lights, out_.shadows.size());
  count(perf::counter_id::shadow_lights_dropped, shadow_candidates_.size() - out_.shadows.size());
}

// Builds or reuses the occlusion rows and tells each light, and each viewer
// of the sight buffer (spec/52_visibility 3.6; their rows follow the lights'
// in the map), where its row is.
void light_collector::build_occlusion() {
  const render_settings& settings = request_.settings;
  const occlusion_params params = settings.occlusion_map();
  sight_rows viewer_rows;
  if (request_.sight) {
    uniforms_.sight.enabled = 1;
    uniforms_.sight.taps = settings.occlusion == occlusion_quality::Off ? 1 : occlusion_taps(settings.occlusion);
    viewer_rows = gather_sight_viewers(scene_, request_.assets, view_, request_.sight_mask, occlusion_lights_,
        uniforms_.sight, occluders_,
        [&](const occlusion_light& l) { return occlusion_row_kept(gpu_, request_.state_key, l, params); });
  }
  if (!occlusion_lights_.empty()) {
    const occlusion_result occ = build_occlusion_rows(gpu_, request_.state_key, occlusion_lights_, params);
    out_.occlusion = occ.texture;
    uniforms_.occlusion_samples = params.samples;
    uniforms_.occlusion_bias = params.bias;
    uniforms_.occlusion_taps = occlusion_taps(settings.occlusion);
    for (size_t i = 0; i < occlusion_candidates_.size(); ++i) {
      const occlusion_row& row = occ.rows[i];
      if (row.row < 0 || !occ.texture)
        continue; // no row, or the map texture is not ready yet: the light is unblocked
      gpu_light_uniform& u = uniforms_.lights[occlusion_candidates_[i].uniform_index];
      u.occ_row = static_cast<float>(row.row + 1);
      u.occ_strength = occlusion_candidates_[i].strength;
      u.occ_softness = occlusion_candidates_[i].softness;
      u.occ_reach = row.reach;
      if (occlusion_lights_[i].directional) {
        u.occ_origin_x = row.frame.origin.x;
        u.occ_origin_y = row.frame.origin.y;
        u.occ_travel_x = row.frame.travel.x;
        u.occ_travel_y = row.frame.travel.y;
        u.occ_s_min = row.frame.s_min;
        u.occ_s_max = row.frame.s_max;
      }
    }
    apply_sight_rows(viewer_rows, occlusion_lights_, occ, uniforms_.sight);
  }
  if (request_.sight)
    out_.sight_window = update_sight_window(
        gpu_, request_.state_key, scene_, request_.assets, view_, request_.sight_mask, uniforms_.sight);
}

void light_collector::run() {
  uniforms_.camera_x = view_.camera.x;
  uniforms_.camera_y = view_.camera.y;
  uniforms_.camera_zoom = view_.zoom;
  uniforms_.camera_perspective = side_ ? 0.0f : view_.perspective;
  uniforms_.ground_squash = view_.ground_squash();
  uniforms_.ground_lift = side_ ? 0.0f : view_.lift;
  uniforms_.ground_lean = view_.lean;
  uniforms_.backlight = request_.settings.backlight_strength;
  uniforms_.viewport_width = view_.size.x;
  uniforms_.viewport_height = view_.size.y;
  uniforms_.debug_view = request_.debug_view;

  find_lights();
  keep_the_most_relevant();
  for (const found_light& entry : found_)
    add_light(entry);
  pick_shadow_lights();
  build_occlusion();

  if (request_.white_if_unlit && uniforms_.light_count == 0) {
    gpu_light_uniform& u = uniforms_.lights[0];
    u = gpu_light_uniform{};
    u.color_r = u.color_g = u.color_b = 1.0f;
    u.intensity = 1.0f;
    u.light_type = 2; // ambient
    u._pad0 = -1.0f;  // no shadow channel
    uniforms_.light_count = 1;
  }
}

} // namespace

frame_lights collect_frame_lights(deferred_capable_renderer& gpu, scene& sc, const light_request& request) {
  frame_lights out;
  light_collector(gpu, sc, request, out).run();
  return out;
}

} // namespace bdg::genie::viewport

#endif // GENIE_SDL3_GPU_ENABLED || GENIE_SDL3_GL_ENABLED
