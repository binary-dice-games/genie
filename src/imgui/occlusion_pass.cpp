// MIT License © 2026 Binary Dice Games
/// @file occlusion_pass.cpp
#include "src/imgui/occlusion_pass.hpp"

#include "src/imgui/post_processing.hpp"
#include "src/scene/occluder_index.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>
#include <utility>

namespace bdg::genie {

namespace {

/// One viewport's map on one renderer.
struct occlusion_state {
  gpu_dynamic_texture texture = nullptr;
  int samples = 0;
  std::vector<uint8_t> pixels;               ///< `samples * kMaxOcclusionRows * 4`.
  uint64_t keys[kMaxOcclusionRows] = {};     ///< Row cache keys; 0 = empty row.
  occlusion_row rows[kMaxOcclusionRows] = {};///< The row info that goes with each key.
};

using state_key = std::pair<const deferred_capable_renderer*, uint64_t>;

std::map<state_key, occlusion_state>& states() {
  static std::map<state_key, occlusion_state> all;
  return all;
}

void forget_occlusion_states(const deferred_capable_renderer* gpu) {
  auto& all = states();
  for (auto it = all.begin(); it != all.end();)
    it = it->first.first == gpu ? all.erase(it) : std::next(it);
}

uint64_t mix(uint64_t h, const void* data, size_t n) {
  const auto* p = static_cast<const unsigned char*>(data);
  for (size_t i = 0; i < n; ++i) {
    h ^= p[i];
    h *= 1099511628211ull;
  }
  return h;
}

/// @brief The reach, frame and filtered edges of @p light, and the key of
///        everything its row depends on.
struct prepared {
  occlusion_row info;
  uint64_t key = 0;
};

prepared prepare(occlusion_light& light, size_t max_edges) {
  prepared out;
  uint64_t key = 1469598103934665603ull;
  const int32_t flags = (light.directional ? 1 : 0) | 2;
  key = mix(key, &flags, sizeof flags);
  key = mix(key, &light.mask, sizeof light.mask);
  if (light.directional) {
    occlusion::directional_frame fr;
    const float len = std::sqrt(light.travel.x * light.travel.x + light.travel.y * light.travel.y);
    fr.travel = len > 1e-6f ? light.travel / len : vec2{0.0f, 1.0f};
    const vec2 perp = fr.perp();
    const vec2 corners[4] = {light.view.min, {light.view.max.x, light.view.min.y}, light.view.max,
        {light.view.min.x, light.view.max.y}};
    float s_min = 1e30f, s_max = -1e30f, u_min = 1e30f, u_max = -1e30f;
    for (const vec2& c : corners) {
      const float s = c.x * perp.x + c.y * perp.y;
      const float u = c.x * fr.travel.x + c.y * fr.travel.y;
      s_min = std::min(s_min, s);
      s_max = std::max(s_max, s);
      u_min = std::min(u_min, u);
      u_max = std::max(u_max, u);
    }
    const float upstream = std::max(light.max_distance, 0.0f);
    fr.origin = fr.travel * (u_min - upstream);
    fr.s_min = s_min;
    fr.s_max = s_max;
    out.info.frame = fr;
    out.info.reach = std::max(u_max - u_min + upstream, 1.0f);
    // Edges wholly beyond the downstream end or outside the lateral extent cannot matter.
    auto& e = light.edges;
    e.erase(std::remove_if(e.begin(), e.end(),
                [&](const occlusion::edge& edge) {
                  const float sa = fr.lateral(edge.a), sb = fr.lateral(edge.b);
                  const float ua = fr.along(edge.a), ub = fr.along(edge.b);
                  return std::max(sa, sb) < fr.s_min || std::min(sa, sb) > fr.s_max || std::max(ua, ub) < 0.0f ||
                      std::min(ua, ub) > out.info.reach;
                }),
        e.end());
    const float fk[6] = {fr.origin.x, fr.origin.y, fr.travel.x, fr.travel.y, fr.s_min, fr.s_max};
    key = mix(key, fk, sizeof fk);
    key = mix(key, &out.info.reach, sizeof out.info.reach);
    out.info.dropped_edges = occlusion::cap_edges_nearest(e, fr.origin, max_edges);
  } else {
    out.info.reach = std::max(light.range, 1.0f);
    auto& e = light.edges;
    const float r = out.info.reach;
    e.erase(std::remove_if(e.begin(), e.end(),
                [&](const occlusion::edge& edge) {
                  const float lx0 = std::min(edge.a.x, edge.b.x) - light.position.x;
                  const float lx1 = std::max(edge.a.x, edge.b.x) - light.position.x;
                  const float ly0 = std::min(edge.a.y, edge.b.y) - light.position.y;
                  const float ly1 = std::max(edge.a.y, edge.b.y) - light.position.y;
                  return lx1 < -r || lx0 > r || ly1 < -r || ly0 > r;
                }),
        e.end());
    const float pk[3] = {light.position.x, light.position.y, out.info.reach};
    key = mix(key, pk, sizeof pk);
    out.info.dropped_edges = occlusion::cap_edges_nearest(e, light.position, max_edges);
  }
  out.info.edge_count = light.edges.size();
  const size_t edge_count = light.edges.size();
  key = mix(key, &edge_count, sizeof edge_count);
  key ^= hash_edges(light.edges) * 0x9E3779B97F4A7C15ull;
  out.key = key | 1ull; // never 0
  return out;
}

} // namespace

occlusion_quality parse_occlusion_quality(const std::string& text) {
  if (text == "off")
    return occlusion_quality::Off;
  if (text == "hard")
    return occlusion_quality::Hard;
  if (text == "high")
    return occlusion_quality::High;
  return occlusion_quality::Soft;
}

int occlusion_taps(occlusion_quality q) {
  switch (q) {
  case occlusion_quality::Hard:
    return 1;
  case occlusion_quality::High:
    return 13;
  default:
    return 5;
  }
}

occlusion_result build_occlusion_rows(deferred_capable_renderer& gpu, uint64_t state_key_value,
    std::vector<occlusion_light>& lights, int samples, float bias, size_t max_edges) {
  static const bool hooked = (add_renderer_forget_hook(&forget_occlusion_states), true);
  (void)hooked;
  (void)bias;
  occlusion_result result;
  result.rows.resize(lights.size());
  if (lights.empty())
    return result;
  samples = std::clamp(samples, 64, 4096);

  occlusion_state& state = states()[state_key{&gpu, state_key_value}];
  if (state.samples != samples) {
    if (state.texture)
      gpu.destroy_dynamic_texture(state.texture);
    state = occlusion_state{};
    state.samples = samples;
    state.pixels.assign(static_cast<size_t>(samples) * kMaxOcclusionRows * 4, 255);
  }
  if (!state.texture)
    state.texture = gpu.create_dynamic_texture(samples, kMaxOcclusionRows);

  bool changed = false;
  int row = 0;
  uint64_t seen_keys[kMaxOcclusionRows] = {};
  for (size_t i = 0; i < lights.size() && row < kMaxOcclusionRows; ++i) {
    prepared prep = prepare(lights[i], max_edges);
    occlusion_row info = prep.info;
    info.row = row;
    // Rows are reused when the same key already sits in the same row.
    if (state.keys[row] != prep.key) {
      std::vector<occlusion::texel> texels =
          lights[i].directional ? occlusion::build_directional_row(lights[i].edges, info.frame, lights[i].mask, samples)
                                : occlusion::build_point_row(lights[i].edges, lights[i].position, lights[i].mask, bias, samples);
      uint8_t* dst = state.pixels.data() + static_cast<size_t>(row) * samples * 4;
      for (int k = 0; k < samples; ++k)
        occlusion::encode_texel(texels[static_cast<size_t>(k)], info.reach, dst + static_cast<size_t>(k) * 4);
      state.keys[row] = prep.key;
      state.rows[row] = info;
      ++result.rows_built;
      changed = true;
    } else {
      // The cached row's info is unchanged by construction (it is part of the key).
      info = state.rows[row];
      info.row = row;
    }
    seen_keys[row] = prep.key;
    result.rows[i] = info;
    ++row;
  }
  // Rows that went unused keep their pixels but must not match a later key.
  for (int r = row; r < kMaxOcclusionRows; ++r)
    if (state.keys[r] != 0) {
      state.keys[r] = 0;
      std::fill_n(state.pixels.begin() + static_cast<ptrdiff_t>(r) * samples * 4, samples * 4, uint8_t{255});
      changed = true;
    }
  (void)seen_keys;
  if (changed || !state.texture) {
    gpu.update_dynamic_texture(state.texture, state.pixels.data());
    result.uploaded = true;
  }
  result.texture = gpu.dynamic_texture_handle(state.texture);
  return result;
}

size_t occlusion_state_count() {
  return states().size();
}

} // namespace bdg::genie
