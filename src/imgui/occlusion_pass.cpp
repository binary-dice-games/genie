// MIT License © 2026 Binary Dice Games
/// @file occlusion_pass.cpp
#include "src/imgui/occlusion_pass.hpp"
#include "src/core/hash.hpp"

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
  bool uploaded = false;                     ///< The texture holds @p pixels.
  std::vector<uint8_t> pixels;               ///< `samples * kMaxOcclusionRows * 4`.
  uint64_t keys[kMaxOcclusionRows] = {};     ///< Row cache keys; 0 = empty row.
  uint64_t ids[kMaxOcclusionRows] = {};      ///< Whose row each is.
  uint64_t sources[kMaxOcclusionRows] = {};  ///< `source_key()` of each; 0 = unknown.
  occlusion_row rows[kMaxOcclusionRows] = {};///< The row info that goes with each key.
};

/// The occlusion maps of one renderer, by viewport state key.
struct occlusion_states {
  std::map<uint64_t, occlusion_state> by_view;
};

/// @brief The reach, frame and filtered edges of @p light, and the key of
///        everything its row depends on.
struct prepared {
  occlusion_row info;
  uint64_t key = 0;
};

int clamp_samples(int samples) {
  return std::clamp(samples, 64, 4096);
}

/// Everything the row of @p light depends on, its edges by their source; 0
/// when that is unknown.
uint64_t source_key(const occlusion_light& light, const occlusion_params& params) {
  if (light.edge_source == 0)
    return 0;
  const float values[12] = {light.position.x, light.position.y, light.range, light.travel.x, light.travel.y,
      light.view.min.x, light.view.min.y, light.view.max.x, light.view.max.y, light.max_distance, params.bias,
      light.directional ? 1.0f : 0.0f};
  uint64_t key = hash_bytes(values, sizeof values, hash_combine(kHashSeed, light.edge_source));
  key = hash_combine(hash_combine(key, light.mask), params.max_edges);
  return key | 1u;
}

prepared prepare(occlusion_light& light, const occlusion_params& params) {
  const size_t max_edges = params.max_edges;
  prepared out;
  uint64_t key = hash_bytes(&params.bias, sizeof params.bias);
  const int32_t flags = (light.directional ? 1 : 0) | 2;
  key = hash_bytes(&flags, sizeof flags, key);
  key = hash_bytes(&light.mask, sizeof light.mask, key);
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
    key = hash_bytes(fk, sizeof fk, key);
    key = hash_bytes(&out.info.reach, sizeof out.info.reach, key);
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
    key = hash_bytes(pk, sizeof pk, key);
    out.info.dropped_edges = occlusion::cap_edges_nearest(e, light.position, max_edges);
  }
  out.info.edge_count = light.edges.size();
  const size_t edge_count = light.edges.size();
  key = hash_bytes(&edge_count, sizeof edge_count, key);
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

bool occlusion_row_kept(deferred_capable_renderer& gpu, uint64_t state_key, const occlusion_light& light,
    const occlusion_params& params) {
  const uint64_t source = source_key(light, params);
  if (source == 0 || light.id == 0)
    return false;
  const auto& views = gpu.state<occlusion_states>().by_view;
  const auto it = views.find(state_key);
  if (it == views.end() || it->second.samples != clamp_samples(params.samples))
    return false;
  for (int r = 0; r < kMaxOcclusionRows; ++r)
    if (it->second.keys[r] != 0 && it->second.ids[r] == light.id)
      return it->second.sources[r] == source;
  return false;
}

occlusion_result build_occlusion_rows(deferred_capable_renderer& gpu, uint64_t state_key_value,
    std::vector<occlusion_light>& lights, const occlusion_params& params) {
  occlusion_result result;
  result.rows.resize(lights.size());
  if (lights.empty())
    return result;
  const int samples = clamp_samples(params.samples);

  occlusion_state& state = gpu.state<occlusion_states>().by_view[state_key_value];
  if (state.samples != samples) {
    if (state.texture)
      gpu.destroy_dynamic_texture(state.texture);
    state = occlusion_state{};
    state.samples = samples;
    state.pixels.assign(static_cast<size_t>(samples) * kMaxOcclusionRows * 4, 255);
  }
  if (!state.texture)
    state.texture = gpu.create_dynamic_texture(samples, kMaxOcclusionRows);

  // Rows go with their lights: one that had a row last time keeps it, the
  // others take a free one.
  const size_t count = std::min<size_t>(lights.size(), kMaxOcclusionRows);
  uint64_t ids[kMaxOcclusionRows] = {};
  int assigned[kMaxOcclusionRows];
  bool taken[kMaxOcclusionRows] = {};
  for (size_t i = 0; i < count; ++i) {
    ids[i] = lights[i].id != 0 ? lights[i].id : ~static_cast<uint64_t>(i);
    assigned[i] = -1;
    for (int r = 0; r < kMaxOcclusionRows; ++r) {
      if (!taken[r] && state.keys[r] != 0 && state.ids[r] == ids[i]) {
        assigned[i] = r;
        taken[r] = true;
        break;
      }
    }
  }
  for (size_t i = 0, free_row = 0; i < count; ++i) {
    if (assigned[i] >= 0)
      continue;
    while (taken[free_row])
      ++free_row;
    assigned[i] = static_cast<int>(free_row);
    taken[free_row] = true;
  }

  bool changed[kMaxOcclusionRows] = {};
  for (size_t i = 0; i < count; ++i) {
    const int row = assigned[i];
    const uint64_t source = source_key(lights[i], params);
    if (source != 0 && state.keys[row] != 0 && state.ids[row] == ids[i] && state.sources[row] == source) {
      result.rows[i] = state.rows[row];
      continue;
    }
    prepared prep = prepare(lights[i], params);
    occlusion_row info = prep.info;
    info.row = row;
    // A row is rebuilt only when what it depends on changed.
    if (state.keys[row] != prep.key) {
      std::vector<occlusion::texel> texels =
          lights[i].directional ? occlusion::build_directional_row(lights[i].edges, info.frame, lights[i].mask, samples)
                                : occlusion::build_point_row(lights[i].edges, lights[i].position, lights[i].mask,
                                      params.bias, samples);
      uint8_t* dst = state.pixels.data() + static_cast<size_t>(row) * samples * 4;
      for (int k = 0; k < samples; ++k)
        occlusion::encode_texel(texels[static_cast<size_t>(k)], info.reach, dst + static_cast<size_t>(k) * 4);
      state.keys[row] = prep.key;
      state.rows[row] = info;
      ++result.rows_built;
      changed[row] = true;
    } else {
      // The cached row's info is unchanged by construction (it is part of the key).
      info = state.rows[row];
      info.row = row;
    }
    state.ids[row] = ids[i];
    state.sources[row] = source;
    result.rows[i] = info;
  }
  // Rows that went unused keep their pixels but must not match a later key.
  for (int r = 0; r < kMaxOcclusionRows; ++r)
    if (!taken[r] && state.keys[r] != 0) {
      state.keys[r] = 0;
      state.ids[r] = 0;
      state.sources[r] = 0;
      std::fill_n(state.pixels.begin() + static_cast<ptrdiff_t>(r) * samples * 4, samples * 4, uint8_t{255});
      changed[r] = true;
    }
  // Neighbouring rows go up together; a new texture as a whole.
  for (int r = 0; r < kMaxOcclusionRows; ++r) {
    if (!changed[r] && state.uploaded)
      continue;
    int end = r + 1;
    while (end < kMaxOcclusionRows && (changed[end] || !state.uploaded))
      ++end;
    gpu.update_dynamic_texture_rows(state.texture, state.pixels.data(), r, end - r);
    result.uploaded = true;
    r = end;
  }
  state.uploaded = true;
  result.texture = gpu.dynamic_texture_handle(state.texture);
  return result;
}

} // namespace bdg::genie
