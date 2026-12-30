// MIT License © 2026 Binary Dice Games
/// @file shadow_pass.cpp
/// @brief The shadow pass (spec/33_2d_shadows/DESIGN.md sections 3.2-3.5).
#include "src/imgui/pipeline_library.hpp"
#include "src/imgui/shadow_pass.hpp"
#include "src/render/builtin_shaders.hpp"
#include "src/render/fullscreen_quad.hpp"
#include "src/render/geometry_batch.hpp"
#include "src/render/viewport_pipelines.hpp"

#include "src/scene/sprite_component.hpp"
#include "src/scene/tilemap_component.hpp"


#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <optional>
#include <span>
#include <string>
#include <utility>

namespace bdg::genie {

shadow_quality parse_shadow_quality(const std::string& text) {
  if (text == "off")
    return shadow_quality::Off;
  if (text == "hard")
    return shadow_quality::Hard;
  return shadow_quality::Soft;
}

// ── Records ──────────────────────────────────────────────────────────────────

namespace {

/// Fills @p out from a card whose rect @p l is relative to its base (the
/// origin of @p world, y down) and whose natural height above the base is
/// @p natural_top; an @p override_height > 0 stretches it to that height.
bool make_card_caster(const rect& l, float natural_top, float override_height, const transform2d& world,
    const void* owner, uint64_t part, vec2 uv_min, vec2 uv_max, ImTextureID albedo, shadow_caster& out) {
  const float sx = world.apply_vector({1.0f, 0.0f}).length();
  const float sy = world.apply_vector({0.0f, 1.0f}).length();
  float z_top = -l.min.y * sy;
  float z_bottom = -l.max.y * sy;
  if (z_top <= 0.0f)
    return false; // the whole cell lies below the pivot

  float v_bottom = uv_max.y;
  if (z_bottom < 0.0f) {
    const float t = (0.0f - z_bottom) / (z_top - z_bottom);
    v_bottom = uv_max.y + (uv_min.y - uv_max.y) * t;
    z_bottom = 0.0f;
  }
  // An explicit "shadow_height" stretches the card to that height.
  if (override_height > 0.0f && natural_top > 0.0f) {
    const float scale = override_height / natural_top;
    z_top *= scale;
    z_bottom *= scale;
  }

  out.owner = owner;
  out.part = part;
  out.base = world.apply({0.0f, 0.0f});
  out.u0 = l.min.x * sx;
  out.u1 = l.max.x * sx;
  out.z_bottom = z_bottom;
  out.z_top = z_top;
  out.uv_u0 = uv_min.x;
  out.uv_u1 = uv_max.x;
  out.uv_v_bottom = v_bottom;
  out.uv_v_top = uv_min.y;
  out.albedo = albedo;
  return true;
}

/// @p tile_local relative to the tile's base (see `tile_card_world()`).
rect tile_card_local(const rect& tile_local) {
  const vec2 base{(tile_local.min.x + tile_local.max.x) * 0.5f, tile_local.max.y};
  return rect{tile_local.min - base, tile_local.max - base};
}

} // namespace

namespace {

/// @p world moved to the floor point @p floor_offset (object-local) away.
transform2d rebased_on_floor(const transform2d& world, vec2 floor_offset) {
  transform2d t = world;
  const vec2 floor = world.apply(floor_offset);
  t.tx = floor.x;
  t.ty = floor.y;
  return t;
}

} // namespace

bool make_shadow_caster(const sprite_component& mesh, int cell_index, const transform2d& world, const void* owner,
    vec2 uv_min, vec2 uv_max, ImTextureID albedo, shadow_caster& out, vec2 floor_offset,
    const shown_sprite_image& shown) {
  if (!mesh.casts_shadows() || mesh.flat_on_ground())
    return false;
  // The card stands on the floor point: its rect and height are measured
  // from there (spec/49_fake_perspective DESIGN 3.9).
  const rect cell = shown.place(mesh.local_cell_rect(cell_index));
  const float above_pivot = shown.set ? shown.size.y * shown.pivot.y : mesh.height() * mesh.pivot().y;
  if (shown.mirrored)
    std::swap(uv_min.x, uv_max.x);
  return make_card_caster(rect{cell.min - floor_offset, cell.max - floor_offset},
      above_pivot + floor_offset.y, mesh.shadow_height_override(),
      rebased_on_floor(world, floor_offset), owner, 0, uv_min, uv_max, albedo, out);
}

uint64_t tile_shadow_part(tile_coord cell) {
  // Tile cells fit in int16 (tilemap_component::set_tiles); bit 32 keeps it
  // apart from a mesh's 0.
  return uint64_t{1} << 32 | uint64_t{static_cast<uint16_t>(cell.x)} << 16 | static_cast<uint16_t>(cell.y);
}

uint64_t block_shadow_part(tile_coord cell, int32_t level) {
  return tile_shadow_part(cell) ^ (static_cast<uint64_t>(tile_face::block) << 34) ^
      (static_cast<uint64_t>(static_cast<uint8_t>(level)) << 40);
}

shadow_caster make_block_shadow_caster(const std::array<vec2, 4>& ground, const std::array<float, 4>& heights,
    vec3 normal, vec2 centre, const void* owner, uint64_t part, ImTextureID white) {
  shadow_caster out;
  out.solid = true;
  out.owner = owner;
  out.part = part;
  out.base = centre;
  out.normal = normal;
  out.albedo = white;
  out.uv_u0 = out.uv_u1 = out.uv_v_bottom = out.uv_v_top = 0.5f;
  out.z_bottom = heights[0];
  float reach = 0.0f;
  for (size_t i = 0; i < 4; ++i) {
    out.at[i] = ground[i] - centre;
    out.z[i] = heights[i];
    out.z_bottom = std::min(out.z_bottom, heights[i]);
    out.z_top = std::max(out.z_top, heights[i]);
    reach = std::max(reach, out.at[i].length());
  }
  out.u0 = -reach;
  out.u1 = reach;
  return out;
}

/// Block faces kept per light and layer for each of `max_casters`.
constexpr size_t kFacesPerCaster = 16;

/// Whether the light shines on the outside of solid face @p c.
bool lights_face(const shadow::light_desc& light, const shadow_caster& c) {
  if (!light.directional) {
    const vec2 to = light.position - (c.base + (c.at[2] + c.at[3]) * 0.5f);
    return to.x * c.normal.x + to.y * c.normal.y + (shadow::point_height(light) - c.z_top) * c.normal.z > 0.0f;
  }
  const float e = std::clamp(light.elevation, shadow::kMinElevation, 1.5707964f);
  return -std::cos(e) * light.travel.dot({c.normal.x, c.normal.y}) + std::sin(e) * c.normal.z > 1e-3f;
}

bool make_wall_shadow_caster(vec2 left, vec2 right, float bottom, float top, const void* owner, uint64_t part,
    float u_left, float u_right, float v_bottom, float v_top, ImTextureID albedo, shadow_caster& out) {
  const float length = (right - left).length();
  if (length < 1e-4f || top <= bottom)
    return false;
  out.owner = owner;
  out.part = part;
  out.base = (left + right) * 0.5f;
  out.axis = (right - left) / length;
  out.u0 = -length * 0.5f;
  out.u1 = length * 0.5f;
  out.z_bottom = bottom;
  out.z_top = top;
  out.uv_u0 = u_left;
  out.uv_u1 = u_right;
  out.uv_v_bottom = v_bottom;
  out.uv_v_top = v_top;
  out.albedo = albedo;
  return true;
}

transform2d tile_card_world(const transform2d& map_world, const rect& tile_local, bool flip_y) {
  transform2d t = map_world;
  // Mirrored upside down, the card stands on the image's local top edge and
  // keeps its own y axis pointing the way it did; callers swap the v range.
  const vec2 base =
      map_world.apply({(tile_local.min.x + tile_local.max.x) * 0.5f, flip_y ? tile_local.min.y : tile_local.max.y});
  if (flip_y) {
    t.m01 = -t.m01;
    t.m11 = -t.m11;
  }
  t.tx = base.x;
  t.ty = base.y;
  return t;
}

bool make_tile_shadow_caster(const tilemap_component& map, tile_coord cell, const rect& tile_local,
    const transform2d& map_world, const void* owner, vec2 uv_min, vec2 uv_max, ImTextureID albedo,
    shadow_caster& out) {
  if (!map.casts_shadows() || map.flat_on_ground())
    return false;
  if (map.flip_y())
    std::swap(uv_min.y, uv_max.y);
  return make_card_caster(tile_card_local(tile_local), tile_local.max.y - tile_local.min.y,
      map.shadow_height_override(), tile_card_world(map_world, tile_local, map.flip_y()), owner,
      tile_shadow_part(cell), uv_min, uv_max, albedo, out);
}

shadow_receiver make_tile_shadow_receiver(const tilemap_component& map, tile_coord cell, const rect& tile_local,
    const transform2d& map_world, const void* owner, vec2 uv_min, vec2 uv_max, ImTextureID albedo) {
  shadow_receiver r;
  r.owner = owner;
  r.part = tile_shadow_part(cell);
  r.world = tile_card_world(map_world, tile_local, map.flip_y());
  if (map.flip_y())
    std::swap(uv_min.y, uv_max.y);
  r.local = tile_card_local(tile_local);
  r.uv_min = uv_min;
  r.uv_max = uv_max;
  r.albedo = albedo;
  r.receives = map.receives_shadows();
  r.flat = map.flat_on_ground();
  return r;
}

shadow_receiver make_shadow_receiver(const sprite_component& mesh, int cell_index, const transform2d& world,
    const void* owner, vec2 uv_min, vec2 uv_max, ImTextureID albedo, vec2 floor_offset,
    const shown_sprite_image& shown) {
  shadow_receiver r;
  r.owner = owner;
  r.world = rebased_on_floor(world, floor_offset);
  const rect cell = shown.place(mesh.local_cell_rect(cell_index));
  if (shown.mirrored)
    std::swap(uv_min.x, uv_max.x);
  r.local = rect{cell.min - floor_offset, cell.max - floor_offset};
  r.uv_min = uv_min;
  r.uv_max = uv_max;
  r.albedo = albedo;
  r.receives = mesh.receives_shadows();
  r.flat = mesh.flat_on_ground();
  return r;
}

#if defined(GENIE_SDL3_GPU_ENABLED) || defined(GENIE_SDL3_GL_ENABLED)

namespace {

/// Mirrors the shadow_stamp vertex shader's inputs, field for field.
struct shadow_vertex {
  float x, y;           // clip space
  float w = 1.0f;       // clip w: depth factor of a ground vertex under perspective, else 1
  float cu, cv;         // caster (or erased sprite) uv
  float lx, ly;         // receiver-local coordinates, 0..1 inside its quad
  float ru0, rv0, ru1, rv1; // receiver uv rect
  float r, g, b, a;     // one-hot channel * fade; an erase: a = the cell's opacity
  uint32_t slots;       // texture slots: caster or erased sprite (4 bits) | receiver (4)
};
static_assert(sizeof(shadow_vertex) == 16 * sizeof(float), "mirrors shadow_stamp.vert.glsl");

/// Mirrors shadow_blur.frag.glsl's uniform block.
struct gpu_blur_uniforms {
  float step_u, step_v, _pad0, _pad1;
  float radius_px[4];
};
static_assert(sizeof(gpu_blur_uniforms) == 32, "keep a whole number of std140 groups");

enum class stamp_kind { Ground, Receive, Erase };

gpu_pipeline_desc stamp_pipeline_desc(stamp_kind kind) {
  const builtin_shader fragment = kind == stamp_kind::Ground ? builtin_shader::shadow_ground_frag
      : kind == stamp_kind::Receive                          ? builtin_shader::shadow_receive_frag
                                                             : builtin_shader::shadow_erase_frag;
  gpu_pipeline_desc desc = builtin_pipeline_desc(builtin_shader::shadow_stamp_vert, fragment,
      {
          {gpu_vertex_attr::format::float3, static_cast<uint32_t>(offsetof(shadow_vertex, x))},
          {gpu_vertex_attr::format::float2, static_cast<uint32_t>(offsetof(shadow_vertex, cu))},
          {gpu_vertex_attr::format::float2, static_cast<uint32_t>(offsetof(shadow_vertex, lx))},
          {gpu_vertex_attr::format::float4, static_cast<uint32_t>(offsetof(shadow_vertex, ru0))},
          {gpu_vertex_attr::format::float4, static_cast<uint32_t>(offsetof(shadow_vertex, r))},
          {gpu_vertex_attr::format::uint1, static_cast<uint32_t>(offsetof(shadow_vertex, slots))},
      },
      sizeof(shadow_vertex));
  viewport::texture_table(desc.fragment_shader);
  desc.blend_mode = kind == stamp_kind::Erase ? gpu_blend_mode::Erase : gpu_blend_mode::Max;
  return desc;
}

gpu_pipeline_id stamp_pipeline(deferred_capable_renderer& gpu, stamp_kind kind) {
  return pipeline_library::builtin(gpu, pipeline_key(pipeline_kind::shadow_stamp, {static_cast<uint64_t>(kind)}),
      [kind] { return stamp_pipeline_desc(kind); });
}

gpu_pipeline_desc blur_pipeline_desc() {
  gpu_pipeline_desc desc = fullscreen_pipeline_desc(builtin_shader::shadow_blur_frag);
  desc.fragment_shader.sampler_count = 1;
  desc.fragment_shader.glsl_sampler_names = {"mask_tex"};
  desc.fragment_shader.uniform_buffer_size = sizeof(gpu_blur_uniforms);
  desc.fragment_shader.glsl_uniform_block = "ShaderUniforms";
  return desc;
}

/// A single-target pass that does not share its target with the other slots.
gpu_pass_desc pass_in_slot(int width, int height, int slot) {
  gpu_pass_desc desc{width, height, /*color_count=*/1};
  desc.slot = slot;
  return desc;
}

/// Accumulates quads, then uploads them once and draws one batch per run of
/// one pipeline whose textures fit the texture table.
class stamp_writer {
 public:
  stamp_writer(deferred_capable_renderer& gpu, int texture_slots)
      : gpu_(gpu), texture_slots_(std::clamp(texture_slots, 2, viewport::kTextureSlots)) {}

  /// @p second is empty for the stamps that sample one texture.
  void add_quad(gpu_pipeline_id pipeline, ImTextureID first, std::optional<ImTextureID> second,
      const std::array<shadow_vertex, 4>& v) {
    if (runs_.empty() || pipeline != runs_.back().pipeline || !fits(runs_.back(), first, second))
      runs_.push_back({pipeline, {}, 0, static_cast<uint32_t>(vertices_.size() / 4), 0});
    run& into = runs_.back();
    ++into.quad_count;
    const uint32_t slots = slot_of(into, first) | (second ? slot_of(into, *second) << 4 : 0u);
    for (const shadow_vertex& corner : v)
      vertices_.emplace_back(corner).slots = slots;
  }

  /// Submits what is pending.
  void flush() {
    const geometry_buffer buffer = gpu_.upload_geometry(std::as_bytes(std::span(vertices_)));
    if (buffer) {
      for (run& r : runs_) {
        // Every slot needs a texture; the unused ones are never sampled.
        std::fill(r.textures.begin() + r.texture_count, r.textures.end(), r.textures[0]);
        gpu_.draw_quads({r.pipeline, buffer, {}, r.first_quad, r.quad_count, r.textures, {}});
      }
      draws_ += static_cast<int>(runs_.size());
    }
    vertices_.clear();
    runs_.clear();
  }

  /// The number of draws issued so far.
  int draws() const { return draws_; }

 private:
  struct run {
    gpu_pipeline_id pipeline;
    std::array<ImTextureID, viewport::kTextureSlots> textures;
    int texture_count;
    uint32_t first_quad;
    uint32_t quad_count;
  };

  static bool holds(const run& r, ImTextureID texture) {
    const auto end = r.textures.begin() + r.texture_count;
    return std::find(r.textures.begin(), end, texture) != end;
  }
  bool fits(const run& r, ImTextureID first, const std::optional<ImTextureID>& second) const {
    const int added = (holds(r, first) ? 0 : 1) + (second && *second != first && !holds(r, *second) ? 1 : 0);
    return r.texture_count + added <= texture_slots_;
  }
  /// The slot of @p texture, added when it is new.
  static uint32_t slot_of(run& r, ImTextureID texture) {
    const auto end = r.textures.begin() + r.texture_count;
    const auto at = std::find(r.textures.begin(), end, texture);
    if (at == end)
      r.textures[static_cast<size_t>(r.texture_count++)] = texture;
    return static_cast<uint32_t>(at - r.textures.begin());
  }

  deferred_capable_renderer& gpu_;
  int texture_slots_;
  std::vector<run> runs_;
  std::vector<shadow_vertex> vertices_;
  int draws_ = 0;
};

rect transformed_bounds(const transform2d& world, const rect& local) {
  const vec2 c[4] = {world.apply({local.min.x, local.min.y}), world.apply({local.max.x, local.min.y}),
      world.apply({local.max.x, local.max.y}), world.apply({local.min.x, local.max.y})};
  rect r{c[0], c[0]};
  for (const vec2& p : c) {
    r.min = {std::min(r.min.x, p.x), std::min(r.min.y, p.y)};
    r.max = {std::max(r.max.x, p.x), std::max(r.max.y, p.y)};
  }
  return r;
}

void grow(rect& r, vec2 p, bool& empty) {
  if (empty) {
    r = rect{p, p};
    empty = false;
    return;
  }
  r.min = {std::min(r.min.x, p.x), std::min(r.min.y, p.y)};
  r.max = {std::max(r.max.x, p.x), std::max(r.max.y, p.y)};
}

/// One projected row of a caster card: both ends and their fade.
struct stamp_row {
  vec2 p0, p1;
  float a0 = 0, a1 = 0;
  float v = 0;
  bool valid = false;
};

/// `cot` of the light's elevation as seen by a caster at @p base: horizontal
/// travel per unit of height (shadow::project_to_card_plane()).
float travel_per_height(const shadow::light_desc& light, vec2 base) {
  if (light.directional) {
    const float e = std::clamp(light.elevation, shadow::kMinElevation, 1.5707964f);
    return std::cos(e) / std::sin(e);
  }
  return (base - light.position).length() / shadow::point_height(light);
}

/// The casters of one light by where their shadows can reach a receiver's
/// card, so a receiver looks at those near its feet line instead of at all of
/// them (spec/66 LGT-2). A caster whose base line is not along x is returned
/// for every receiver.
class caster_grid {
 public:
  /// @p below is how far any receiver of the layer reaches under its feet line.
  void build(const std::vector<const shadow_caster*>& casters, const shadow::light_desc& light, float below) {
    casters_ = &casters;
    seen_.assign(casters.size(), 0);
    query_ = 0;
    always_.clear();
    boxes_.clear();
    const float max_len = std::max(light.max_length, 1e-3f);
    rect all{};
    bool empty = true;
    for (uint32_t i = 0; i < casters.size(); ++i) {
      const shadow_caster& c = *casters[i];
      if (c.axis.y != 0.0f) {
        always_.push_back(i);
        continue;
      }
      // Beyond max_len the shadow has faded out; below the card there is
      // nothing to receive it.
      const vec2 a = shadow::light_facing_axis(light, c.base);
      const float reach =
          std::min(max_len, std::max(c.z_top + below, 0.0f) * travel_per_height(light, c.base));
      const float x0 = c.base.x + c.axis.x * c.u0, x1 = c.base.x + c.axis.x * c.u1;
      const float deep = c.solid ? c.u1 : 0.0f;
      const rect box{{std::min(x0, x1) + std::min(0.0f, a.x * reach), c.base.y - deep + std::min(0.0f, a.y * reach)},
          {std::max(x0, x1) + std::max(0.0f, a.x * reach), c.base.y + deep + std::max(0.0f, a.y * reach)}};
      boxes_.push_back({i, box});
      grow(all, box.min, empty);
      grow(all, box.max, empty);
    }
    origin_ = all.min;
    cell_ = std::max({64.0f, max_len * 0.5f, (all.max.x - all.min.x) / kSide, (all.max.y - all.min.y) / kSide});
    cols_ = empty ? 0 : static_cast<int>((all.max.x - all.min.x) / cell_) + 1;
    rows_ = empty ? 0 : static_cast<int>((all.max.y - all.min.y) / cell_) + 1;
    cells_.assign(static_cast<size_t>(cols_) * static_cast<size_t>(rows_), {});
    for (const auto& [index, box] : boxes_) {
      for (int y = row_of(box.min.y); y <= row_of(box.max.y); ++y)
        for (int x = col_of(box.min.x); x <= col_of(box.max.x); ++x)
          cells_[static_cast<size_t>(y * cols_ + x)].push_back(index);
    }
  }

  /// Calls @p fn once for every caster that may shadow a card with its feet
  /// on the line `y = plane_y` between @p x0 and @p x1.
  template <class Fn>
  void for_each(float x0, float x1, float plane_y, Fn&& fn) {
    for (const uint32_t i : always_)
      fn(*(*casters_)[i]);
    if (cols_ == 0 || x1 < origin_.x || plane_y < origin_.y || x0 > origin_.x + cell_ * static_cast<float>(cols_) ||
        plane_y > origin_.y + cell_ * static_cast<float>(rows_))
      return;
    ++query_;
    const int row = row_of(plane_y);
    for (int x = col_of(x0); x <= col_of(x1); ++x) {
      for (const uint32_t i : cells_[static_cast<size_t>(row * cols_ + x)]) {
        if (seen_[i] == query_)
          continue;
        seen_[i] = query_;
        fn(*(*casters_)[i]);
      }
    }
  }

 private:
  static constexpr float kSide = 64.0f;
  int col_of(float x) const { return std::clamp(static_cast<int>((x - origin_.x) / cell_), 0, cols_ - 1); }
  int row_of(float y) const { return std::clamp(static_cast<int>((y - origin_.y) / cell_), 0, rows_ - 1); }

  const std::vector<const shadow_caster*>* casters_ = nullptr;
  std::vector<std::pair<uint32_t, rect>> boxes_;
  std::vector<std::vector<uint32_t>> cells_;
  std::vector<uint32_t> always_;
  std::vector<uint32_t> seen_;
  uint32_t query_ = 0;
  vec2 origin_{};
  float cell_ = 64.0f;
  int cols_ = 0, rows_ = 0;
};

} // namespace

shadow_pass_result render_shadow_pass(deferred_capable_renderer& gpu, const std::vector<shadow_layer>& layers,
    const std::vector<shadow_light>& lights, const shadow_pass_params& params) {
  shadow_pass_result result;
  if (params.quality == shadow_quality::Off || lights.empty() || params.width <= 0 || params.height <= 0)
    return result;
  bool any_caster = false;
  for (const shadow_layer& layer : layers)
    any_caster = any_caster || !layer.casters.empty();
  if (!any_caster)
    return result;

  const int mask_w = std::max(1, static_cast<int>(static_cast<float>(params.width) * params.scale));
  const int mask_h = std::max(1, static_cast<int>(static_cast<float>(params.height) * params.scale));

  // Casters in reach of each light, nearest first, capped.
  std::vector<std::vector<std::vector<const shadow_caster*>>> active(layers.size());
  for (size_t li = 0; li < layers.size(); ++li) {
    active[li].resize(lights.size());
    for (size_t k = 0; k < lights.size(); ++k) {
      const shadow::light_desc& desc = lights[k].desc;
      auto& list = active[li][k];
      for (const shadow_caster& c : layers[li].casters) {
        const float radius = std::max(std::fabs(c.u0), std::fabs(c.u1));
        if (shadow::in_reach(desc, c.base, radius + c.z_top) && (!c.solid || lights_face(desc, c)))
          list.push_back(&c);
      }
      // The faces of blocks have a limit of their own: a block has many, and
      // without a texture to sample each costs little.
      const auto cards = static_cast<size_t>(std::max(params.max_casters, 1)), faces = cards * kFacesPerCaster;
      const auto solid = static_cast<size_t>(
          std::count_if(list.begin(), list.end(), [](const shadow_caster* c) { return c->solid; }));
      if (solid > faces || list.size() - solid > cards) {
        std::stable_sort(list.begin(), list.end(), [&](const shadow_caster* a, const shadow_caster* b) {
          return (a->base - desc.position).length() < (b->base - desc.position).length();
        });
        std::array<size_t, 2> kept{};
        std::erase_if(list, [&](const shadow_caster* c) { return ++kept[c->solid ? 1 : 0] > (c->solid ? faces : cards); });
      }
    }
  }

  gpu_target_group mask_group = gpu.begin_gpu_pass(pass_in_slot(mask_w, mask_h, 1));
  result.passes = 1;
  const gpu_pipeline_id ground_pipe = stamp_pipeline(gpu, stamp_kind::Ground);
  const gpu_pipeline_id recv_pipe = stamp_pipeline(gpu, stamp_kind::Receive);
  const gpu_pipeline_id erase_pipe = stamp_pipeline(gpu, stamp_kind::Erase);

  stamp_writer writer(gpu, params.texture_slots);
  int stamps = 0;
  int erases = 0;
  rect stamp_bounds{};
  bool stamp_bounds_empty = true;
  std::vector<stamp_row> rows; // one caster's, reused

  // Receiver stamps and erases alternate from one cell to the next, and each
  // only touches its own cell. So those of cells that do not overlap are
  // drawn together, all erases before all stamps: a few draws, not two per
  // cell (spec/66 LGT-2).
  struct pending_stamp {
    ImTextureID caster;
    ImTextureID receiver;
    std::array<shadow_vertex, 4> quad;
  };
  struct pending_erase {
    ImTextureID sprite;
    std::array<shadow_vertex, 4> quad;
  };
  std::vector<pending_stamp> pending_stamps;
  std::vector<pending_erase> pending_erases;
  std::vector<rect> group; // the clip-space area of each pending cell
  constexpr size_t kGroupCells = 64;
  auto draw_group = [&] {
    for (const pending_erase& e : pending_erases)
      writer.add_quad(erase_pipe, e.sprite, std::nullopt, e.quad);
    for (const pending_stamp& p : pending_stamps)
      writer.add_quad(recv_pipe, p.caster, p.receiver, p.quad);
    pending_erases.clear();
    pending_stamps.clear();
    group.clear();
  };

  // Projects a caster card from a light onto the floor (receiver == nullptr)
  // or onto a receiver's card plane, and appends its strips to the writer.
  auto emit_caster = [&](const shadow_layer& layer, const shadow_light& light, const shadow_caster& c,
                         const shadow_receiver* receiver, const rect* receiver_bounds) {
    const float plane_y = receiver ? receiver->world.ty : 0.0f;
    // A wall standing along another direction: the light and the caster are
    // turned about its base so that it lies along x like a sprite's card.
    const vec2 feet = receiver ? vec2{receiver->world.tx, receiver->world.ty} : vec2{};
    const vec2 along = receiver ? receiver->axis : vec2{1.0f, 0.0f};
    const bool angled = along.y != 0.0f;
    shadow::light_desc desc = light.desc;
    vec2 caster_base = c.base, caster_axis = c.axis;
    std::array<vec2, 4> solid_at{c.at[0], c.at[1], c.at[2], c.at[3]};
    if (angled) {
      auto turn = [&](vec2 d) { return vec2{along.dot(d), along.x * d.y - along.y * d.x}; };
      desc.position = feet + turn(desc.position - feet);
      desc.travel = turn(desc.travel);
      caster_base = feet + turn(c.base - feet);
      caster_axis = turn(c.axis);
      for (vec2& p : solid_at)
        p = turn(p);
    }
    if (receiver && !c.solid) {
      // Rejected before anything is projected (spec/66 LGT-2). The rows of a
      // card shadow need both ends ahead of the caster, and their bounds
      // follow from the four corners alone.
      const vec2 a = shadow::light_facing_axis(desc, caster_base);
      const float cot = travel_per_height(desc, caster_base);
      if (std::fabs(a.y) < 1e-3f || cot < 1e-4f || shadow::parallel_fade(a, caster_axis) <= 0.0f)
        return;
      const vec2 f0 = caster_base + caster_axis * c.u0;
      const vec2 f1 = caster_base + caster_axis * c.u1;
      const float t0 = (plane_y - f0.y) / a.y;
      const float t1 = (plane_y - f1.y) / a.y;
      // Behind the plane, or faded out at both ends.
      if (t0 <= 0.0f || t1 <= 0.0f || std::min(t0, t1) >= std::max(desc.max_length, 1e-3f))
        return;
      const float x0 = f0.x + a.x * t0, x1 = f1.x + a.x * t1;
      const rect reach{{std::min(x0, x1), plane_y - c.z_top + std::min(t0, t1) / cot},
          {std::max(x0, x1), plane_y - c.z_bottom + std::max(t0, t1) / cot}};
      if (!reach.intersects(*receiver_bounds))
        return;
    }

    const int n = shadow::strip_count(light.desc, c.z_top, receiver == nullptr);
    rows.assign(static_cast<size_t>(n) + 1, stamp_row{});
    rect bounds{};
    bool bounds_empty = true;
    for (int k = 0; k <= n; ++k) {
      const float t = static_cast<float>(k) / static_cast<float>(n);
      const float z = c.z_bottom + (c.z_top - c.z_bottom) * t;
      stamp_row& row = rows[static_cast<size_t>(k)];
      row.v = c.uv_v_bottom + (c.uv_v_top - c.uv_v_bottom) * t;
      shadow::card_point a;
      shadow::card_point b;
      if (c.solid) {
        // The points of its left and right edges, at the same share of each.
        const auto project = [&](size_t bottom, size_t top) {
          const vec2 at = solid_at[bottom] + (solid_at[top] - solid_at[bottom]) * t;
          const float u = at.length(), height = c.z[bottom] + (c.z[top] - c.z[bottom]) * t;
          const vec2 way = u > 1e-6f ? at / u : vec2{1.0f, 0.0f};
          if (!receiver)
            return shadow::project_to_ground(light.desc, c.base, u, height, way, false);
          shadow::card_point p = shadow::project_to_card_plane(desc, caster_base, u, height, plane_y, way, false);
          p.pos.y = plane_y - p.pos.y;
          return p;
        };
        a = project(3, 0);
        b = project(2, 1);
      } else if (!receiver) {
        a = shadow::project_to_ground(light.desc, c.base, c.u0, z, c.axis);
        b = shadow::project_to_ground(light.desc, c.base, c.u1, z, c.axis);
      } else {
        a = shadow::project_to_card_plane(desc, caster_base, c.u0, z, plane_y, caster_axis);
        b = shadow::project_to_card_plane(desc, caster_base, c.u1, z, plane_y, caster_axis);
        a.pos.y = plane_y - a.pos.y; // (x', z') -> screen/world y
        b.pos.y = plane_y - b.pos.y;
      }
      row.valid = a.valid && b.valid;
      if (!row.valid)
        continue;
      row.p0 = a.pos;
      row.p1 = b.pos;
      row.a0 = a.alpha;
      row.a1 = b.alpha;
      grow(bounds, a.pos, bounds_empty);
      grow(bounds, b.pos, bounds_empty);
    }
    if (bounds_empty)
      return;
    if (receiver_bounds && !bounds.intersects(*receiver_bounds))
      return;

    transform2d inv_recv;
    vec2 rsize{1.0f, 1.0f};
    if (receiver) {
      inv_recv = receiver->world.inverse();
      rsize = receiver->local.max - receiver->local.min;
      if (std::fabs(rsize.x) < 1e-6f || std::fabs(rsize.y) < 1e-6f)
        return;
    }
    const std::optional<ImTextureID> second =
        receiver ? std::optional<ImTextureID>{receiver->albedo} : std::nullopt;
    float onehot[4] = {0, 0, 0, 0};
    onehot[std::clamp(light.channel, 0, 3)] = 1.0f;

    auto make_vertex = [&](vec2 world_pos, float fade, float uu, float vv) {
      shadow_vertex v{};
      // A shadow on an upright receiver lies on its billboard: map it about
      // the receiver's feet under perspective (spec/49 section 3.6).
      // On an angled wall x runs along its base, each point at its own depth.
      const vec2 ground = angled ? feet + along * (world_pos.x - feet.x) : world_pos;
      const vec2 clip = angled ? layer.view.to_clip_upright(ground, {ground.x, ground.y - (plane_y - world_pos.y)})
          : receiver && receiver->quad ? layer.view.to_clip_raised(feet, world_pos)
          : receiver                   ? layer.view.to_clip_upright(feet, world_pos)
                               : layer.view.to_clip(world_pos);
      v.x = clip.x;
      v.y = clip.y;
      // Ground vertices carry their depth as clip w: perspective-correct uv.
      v.w = receiver && !angled ? 1.0f : layer.view.depth(ground.y);
      v.cu = uu;
      v.cv = vv;
      if (receiver) {
        const vec2 loc = inv_recv.apply(world_pos);
        v.lx = (loc.x - receiver->local.min.x) / rsize.x;
        v.ly = (loc.y - receiver->local.min.y) / rsize.y;
        v.ru0 = receiver->uv_min.x;
        v.rv0 = receiver->uv_min.y;
        v.ru1 = receiver->uv_max.x;
        v.rv1 = receiver->uv_max.y;
      }
      const float strength = fade * c.alpha * (receiver ? receiver->alpha : 1.0f);
      v.r = onehot[0] * strength;
      v.g = onehot[1] * strength;
      v.b = onehot[2] * strength;
      v.a = onehot[3] * strength;
      return v;
    };

    for (int k = 0; k < n; ++k) {
      const stamp_row& r0 = rows[static_cast<size_t>(k)];
      const stamp_row& r1 = rows[static_cast<size_t>(k) + 1];
      if (!r0.valid || !r1.valid)
        continue;
      const std::array<shadow_vertex, 4> quad{
          make_vertex(r0.p0, r0.a0, c.uv_u0, r0.v),
          make_vertex(r0.p1, r0.a1, c.uv_u1, r0.v),
          make_vertex(r1.p1, r1.a1, c.uv_u1, r1.v),
          make_vertex(r1.p0, r1.a0, c.uv_u0, r1.v),
      };
      if (receiver)
        pending_stamps.push_back({c.albedo, *second, quad});
      else
        writer.add_quad(ground_pipe, c.albedo, std::nullopt, quad);
    }
    ++stamps;
    if (!receiver) {
      if (stamp_bounds_empty) {
        stamp_bounds = bounds;
        stamp_bounds_empty = false;
      } else {
        stamp_bounds.min = {std::min(stamp_bounds.min.x, bounds.min.x), std::min(stamp_bounds.min.y, bounds.min.y)};
        stamp_bounds.max = {std::max(stamp_bounds.max.x, bounds.max.x), std::max(stamp_bounds.max.y, bounds.max.y)};
      }
    }
  };

  // 1. Ground stamps: every light, every caster in reach.
  for (size_t li = 0; li < layers.size(); ++li) {
    for (size_t k = 0; k < lights.size(); ++k) {
      for (const shadow_caster* c : active[li][k])
        emit_caster(layers[li], lights[k], *c, nullptr, nullptr);
    }
  }

  // 2. Upright cells in draw order: erase, then the shadows falling on them.
  std::vector<caster_grid> grids(lights.size());
  for (size_t li = 0; li < layers.size(); ++li) {
    const shadow_layer& layer = layers[li];
    float below = 0.0f;
    bool any_receiver = false;
    for (const shadow_receiver& cell : layer.cells) {
      if (cell.flat || !cell.receives)
        continue;
      any_receiver = true;
      below = std::max(below, transformed_bounds(cell.world, cell.local).max.y - cell.world.ty);
    }
    if (any_receiver) {
      for (size_t k = 0; k < lights.size(); ++k)
        grids[k].build(active[li][k], lights[k].desc, below);
    }
    for (const shadow_receiver& cell : layer.cells) {
      const rect cell_bounds = transformed_bounds(cell.world, cell.local);
      const bool hides_floor = !cell.flat || !cell.receives;
      // Foreshortened ground: a height covers more of it than its own length.
      rect hidden = cell_bounds;
      if (cell.axis.y != 0.0f) {
        const float half = std::max(std::fabs(cell.local.min.x), std::fabs(cell.local.max.x));
        hidden.min = {cell.world.tx - half, cell.world.ty - half + cell.local.min.y};
        hidden.max = {cell.world.tx + half, cell.world.ty + half};
      }
      hidden.min.y = hidden.max.y - (hidden.max.y - hidden.min.y) / layer.view.ground_squash();
      const bool erases_floor = hides_floor && !stamp_bounds_empty && hidden.intersects(stamp_bounds);
      const bool gets_shadows = !cell.flat && cell.receives;
      if (!erases_floor && !gets_shadows)
        continue;

      // The cell's card on screen: what its erase and its stamps may touch.
      const vec2 corners[4] = {cell.world.apply({cell.local.min.x, cell.local.min.y}),
          cell.world.apply({cell.local.max.x, cell.local.min.y}),
          cell.world.apply({cell.local.max.x, cell.local.max.y}),
          cell.world.apply({cell.local.min.x, cell.local.max.y})};
      const vec2 feet{cell.world.tx, cell.world.ty};
      vec2 card[4];
      for (int i = 0; i < 4; ++i) {
        const vec2 clip = cell.flat ? layer.view.to_clip(corners[i]) : layer.view.to_clip_upright(feet, corners[i]);
        card[i] = cell.quad ? vec2{cell.quad_clip[i].x, cell.quad_clip[i].y} : clip;
      }
      rect area{card[0], card[0]};
      for (const vec2& p : card) {
        area.min = {std::min(area.min.x, p.x), std::min(area.min.y, p.y)};
        area.max = {std::max(area.max.x, p.x), std::max(area.max.y, p.y)};
      }
      if (group.size() >= kGroupCells ||
          std::any_of(group.begin(), group.end(), [&](const rect& other) { return other.intersects(area); }))
        draw_group();
      group.push_back(area);

      if (erases_floor) {
        const vec2 uvs[4] = {{cell.uv_min.x, cell.uv_min.y}, {cell.uv_max.x, cell.uv_min.y},
            {cell.uv_max.x, cell.uv_max.y}, {cell.uv_min.x, cell.uv_max.y}};
        pending_erase e{cell.albedo, {}};
        for (int i = 0; i < 4; ++i) {
          shadow_vertex& v = e.quad[static_cast<size_t>(i)];
          v.x = card[i].x;
          v.y = card[i].y;
          v.w = cell.quad ? cell.quad_w[i] : cell.flat ? layer.view.depth(corners[i].y) : 1.0f;
          v.cu = uvs[i].x;
          v.cv = uvs[i].y;
          v.a = cell.alpha;
        }
        pending_erases.push_back(e);
        ++erases;
      }
      if (!gets_shadows)
        continue;
      for (size_t k = 0; k < lights.size(); ++k) {
        const auto emit = [&](const shadow_caster& c) {
          if (c.owner != cell.owner || c.part != cell.part)
            emit_caster(layer, lights[k], c, &cell, &cell_bounds);
        };
        // A wall along another direction is projected in turned coordinates:
        // try every caster.
        if (cell.axis.y != 0.0f) {
          for (const shadow_caster* c : active[li][k])
            emit(*c);
        } else {
          grids[k].for_each(cell_bounds.min.x, cell_bounds.max.x, cell.world.ty, emit);
        }
      }
    }
    draw_group();
  }
  writer.flush();
  gpu.end_gpu_pass();

  result.stamps = stamps;
  result.erases = erases;
  result.draws = writer.draws();
  result.mask = gpu.gpu_target_texture(mask_group, 0);
  result.mask_group = mask_group;
  result.rendered = true;

  // 3. Penumbra: a separable blur with one radius per light channel.
  float radius_px[4] = {0, 0, 0, 0};
  bool soft = false;
  if (params.quality == shadow_quality::Soft) {
    for (const shadow_light& l : lights) {
      const float px = l.softness_world * params.zoom * params.scale;
      radius_px[std::clamp(l.channel, 0, 3)] = px;
      soft = soft || px > 0.01f;
    }
  }
  if (soft) {
    const gpu_pipeline_id blur_pipe =
        pipeline_library::builtin(gpu, pipeline_key(pipeline_kind::shadow_blur), blur_pipeline_desc);
    ImTextureID source = result.mask;
    for (int axis = 0; axis < 2; ++axis) {
      gpu_target_group target = gpu.begin_gpu_pass(pass_in_slot(mask_w, mask_h, 2 + axis));
      gpu_blur_uniforms u{};
      u.step_u = axis == 0 ? 1.0f / static_cast<float>(mask_w) : 0.0f;
      u.step_v = axis == 1 ? 1.0f / static_cast<float>(mask_h) : 0.0f;
      std::copy(std::begin(radius_px), std::end(radius_px), u.radius_px);
      gpu.draw_gpu(blur_pipe, kFullscreenQuad, 4, kFullscreenIndices, 6, {source}, &u, sizeof(u));
      ++result.draws;
      gpu.end_gpu_pass();
      source = gpu.gpu_target_texture(target, 0);
      result.mask_group = target;
      ++result.passes;
    }
    result.mask = source;
  }
  return result;
}

#else // no GPU backend compiled in: the pass is a no-op

shadow_pass_result render_shadow_pass(deferred_capable_renderer&, const std::vector<shadow_layer>&,
    const std::vector<shadow_light>&, const shadow_pass_params&) {
  return {};
}

#endif

} // namespace bdg::genie
