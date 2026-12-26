// MIT License © 2026 Binary Dice Games
/// @file shadow_pass.cpp
/// @brief The shadow pass (spec/33_2d_shadows/DESIGN.md sections 3.2-3.5).
#include "src/imgui/shadow_pass.hpp"

#include "src/render/gl_gbuffer_shaders.hpp"
#include "src/scene/sprite_component.hpp"
#include "src/scene/tilemap_component.hpp"

#if defined(GENIE_SDL3_GPU_ENABLED)
#include "src/imgui/genie_shaders.hpp"
#endif

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <string>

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
  float cu, cv;         // caster (or erased sprite) uv
  float lx, ly;         // receiver-local coordinates, 0..1 inside its quad
  float ru0, rv0, ru1, rv1; // receiver uv rect
  float r, g, b, a;     // one-hot channel * fade
  float w = 1.0f;       // clip w: depth factor of a ground vertex under perspective, else 1
  float pad_w = 0.0f;
};
static_assert(sizeof(shadow_vertex) == 16 * sizeof(float), "mirrors shadow_stamp.vert.glsl");

struct fullscreen_vertex {
  float x, y, u, v;
};

/// Mirrors shadow_blur.frag.glsl's uniform block.
struct gpu_blur_uniforms {
  float step_u, step_v, _pad0, _pad1;
  float radius_px[4];
};
static_assert(sizeof(gpu_blur_uniforms) == 32, "keep a whole number of std140 groups");

gpu_pipeline_desc stamp_pipeline_desc(
    const std::vector<uint8_t>* /*spv_frag*/, std::string_view gl_frag, uint32_t samplers, gpu_blend_mode blend) {
  gpu_pipeline_desc desc;
  desc.vertex_shader.stage = gpu_shader_desc::shader_stage::vertex;
  desc.fragment_shader.stage = gpu_shader_desc::shader_stage::fragment;
#ifdef GENIE_SDL3_GL_ENABLED
  desc.vertex_shader.glsl_desktop_source = std::string(gl_gbuffer_shaders::kShadowStampVertSrc);
  desc.fragment_shader.glsl_desktop_source = std::string(gl_frag);
#else
  (void)gl_frag;
#endif
  desc.fragment_shader.sampler_count = samplers;
  desc.vertex_layout = {
      {gpu_vertex_attr::format::float2, static_cast<uint32_t>(offsetof(shadow_vertex, x))},
      {gpu_vertex_attr::format::float2, static_cast<uint32_t>(offsetof(shadow_vertex, cu))},
      {gpu_vertex_attr::format::float2, static_cast<uint32_t>(offsetof(shadow_vertex, lx))},
      {gpu_vertex_attr::format::float4, static_cast<uint32_t>(offsetof(shadow_vertex, ru0))},
      {gpu_vertex_attr::format::float4, static_cast<uint32_t>(offsetof(shadow_vertex, r))},
      {gpu_vertex_attr::format::float2, static_cast<uint32_t>(offsetof(shadow_vertex, w))},
  };
  desc.vertex_stride = sizeof(shadow_vertex);
  desc.color_target_count = 1;
  desc.blend_mode = blend;
  return desc;
}

enum class stamp_kind { Ground, Receive, Erase };

gpu_pipeline_desc stamp_pipeline_desc(stamp_kind kind) {
  gpu_pipeline_desc desc;
  switch (kind) {
    case stamp_kind::Ground:
      desc = stamp_pipeline_desc(nullptr, gl_gbuffer_shaders::kShadowStampGroundFragSrc, 1, gpu_blend_mode::Max);
#ifdef GENIE_SDL3_GPU_ENABLED
      desc.fragment_shader.bytecode = shadow_stamp_ground_frag_spv();
#endif
      break;
    case stamp_kind::Receive:
      desc = stamp_pipeline_desc(nullptr, gl_gbuffer_shaders::kShadowStampReceiveFragSrc, 2, gpu_blend_mode::Max);
#ifdef GENIE_SDL3_GPU_ENABLED
      desc.fragment_shader.bytecode = shadow_stamp_receive_frag_spv();
#endif
      break;
    case stamp_kind::Erase:
      desc = stamp_pipeline_desc(nullptr, gl_gbuffer_shaders::kShadowEraseFragSrc, 1, gpu_blend_mode::Erase);
#ifdef GENIE_SDL3_GPU_ENABLED
      desc.fragment_shader.bytecode = shadow_erase_frag_spv();
#endif
      break;
  }
#ifdef GENIE_SDL3_GPU_ENABLED
  desc.vertex_shader.bytecode = shadow_stamp_vert_spv();
#endif
  return desc;
}

gpu_pipeline_desc blur_pipeline_desc() {
  gpu_pipeline_desc desc;
  desc.vertex_shader.stage = gpu_shader_desc::shader_stage::vertex;
  desc.fragment_shader.stage = gpu_shader_desc::shader_stage::fragment;
#ifdef GENIE_SDL3_GPU_ENABLED
  desc.vertex_shader.bytecode = lighting_vert_spv();
  desc.fragment_shader.bytecode = shadow_blur_frag_spv();
#endif
#ifdef GENIE_SDL3_GL_ENABLED
  desc.vertex_shader.glsl_desktop_source = std::string(gl_gbuffer_shaders::kLightingVertSrc);
  desc.fragment_shader.glsl_desktop_source = std::string(gl_gbuffer_shaders::kShadowBlurFragSrc);
#endif
  desc.fragment_shader.sampler_count = 1;
  desc.fragment_shader.uniform_buffer_size = sizeof(gpu_blur_uniforms);
  desc.fragment_shader.glsl_uniform_block = "ShaderUniforms";
  desc.vertex_layout = {
      {gpu_vertex_attr::format::float2, static_cast<uint32_t>(offsetof(fullscreen_vertex, x))},
      {gpu_vertex_attr::format::float2, static_cast<uint32_t>(offsetof(fullscreen_vertex, u))},
  };
  desc.vertex_stride = sizeof(fullscreen_vertex);
  desc.color_target_count = 1;
  return desc;
}

/// A single-target pass that does not share its target with the other slots.
gpu_pass_desc pass_in_slot(int width, int height, int slot) {
  gpu_pass_desc desc{width, height, /*color_count=*/1};
  desc.slot = slot;
  return desc;
}

/// Accumulates quads and submits one draw per run of identical state.
class stamp_writer {
 public:
  explicit stamp_writer(deferred_capable_renderer& gpu) : gpu_(gpu) {}

  void add_quad(gpu_pipeline_id pipeline, const std::vector<ImTextureID>& textures, const shadow_vertex (&v)[4]) {
    if (pipeline != pipeline_ || textures != textures_ || vertices_.size() + 4 > 60000) {
      flush();
      pipeline_ = pipeline;
      textures_ = textures;
    }
    const auto base = static_cast<uint16_t>(vertices_.size());
    vertices_.insert(vertices_.end(), std::begin(v), std::end(v));
    for (uint16_t o : {0, 1, 2, 0, 2, 3})
      indices_.push_back(static_cast<uint16_t>(base + o));
  }

  /// Submits what is pending; returns the number of draws issued so far.
  void flush() {
    if (vertices_.empty())
      return;
    gpu_.draw_gpu(pipeline_, vertices_.data(), static_cast<int>(vertices_.size()), indices_.data(),
        static_cast<int>(indices_.size()), textures_);
    ++draws_;
    vertices_.clear();
    indices_.clear();
  }

  int draws() const { return draws_; }

 private:
  deferred_capable_renderer& gpu_;
  gpu_pipeline_id pipeline_ = nullptr;
  std::vector<ImTextureID> textures_;
  std::vector<shadow_vertex> vertices_;
  std::vector<uint16_t> indices_;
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

transform2d inverse_of(const transform2d& t) {
  const float det = t.m00 * t.m11 - t.m01 * t.m10;
  transform2d inv;
  if (std::fabs(det) < 1e-12f)
    return inv;
  const float id = 1.0f / det;
  inv.m00 = t.m11 * id;
  inv.m01 = -t.m01 * id;
  inv.m10 = -t.m10 * id;
  inv.m11 = t.m00 * id;
  inv.tx = -(inv.m00 * t.tx + inv.m01 * t.ty);
  inv.ty = -(inv.m10 * t.tx + inv.m11 * t.ty);
  return inv;
}

/// One projected row of a caster card: both ends and their fade.
struct stamp_row {
  vec2 p0, p1;
  float a0 = 0, a1 = 0;
  float v = 0;
  bool valid = false;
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
        if (shadow::in_reach(desc, c.base, radius + c.z_top))
          list.push_back(&c);
      }
      if (list.size() > static_cast<size_t>(std::max(params.max_casters, 1))) {
        std::stable_sort(list.begin(), list.end(), [&](const shadow_caster* a, const shadow_caster* b) {
          return (a->base - desc.position).length() < (b->base - desc.position).length();
        });
        list.resize(static_cast<size_t>(params.max_casters));
      }
    }
  }

  gpu_target_group mask_group = gpu.begin_gpu_pass(pass_in_slot(mask_w, mask_h, 1));
  result.passes = 1;
  const gpu_pipeline_id ground_pipe = gpu.create_gpu_pipeline(stamp_pipeline_desc(stamp_kind::Ground));
  const gpu_pipeline_id recv_pipe = gpu.create_gpu_pipeline(stamp_pipeline_desc(stamp_kind::Receive));
  const gpu_pipeline_id erase_pipe = gpu.create_gpu_pipeline(stamp_pipeline_desc(stamp_kind::Erase));

  stamp_writer writer(gpu);
  int stamps = 0;
  int erases = 0;
  rect stamp_bounds{};
  bool stamp_bounds_empty = true;

  // Projects a caster card from a light onto the floor (receiver == nullptr)
  // or onto a receiver's card plane, and appends its strips to the writer.
  auto emit_caster = [&](const shadow_layer& layer, const shadow_light& light, const shadow_caster& c,
                         const shadow_receiver* receiver, const rect* receiver_bounds) {
    int n = shadow::strip_count(light.desc, c.z_top, receiver == nullptr);
    std::vector<stamp_row> rows(static_cast<size_t>(n) + 1);
    const float plane_y = receiver ? receiver->world.ty : 0.0f;
    // A wall standing along another direction: the light and the caster are
    // turned about its base so that it lies along x like a sprite's card.
    const vec2 feet = receiver ? vec2{receiver->world.tx, receiver->world.ty} : vec2{};
    const vec2 along = receiver ? receiver->axis : vec2{1.0f, 0.0f};
    const bool angled = along.y != 0.0f;
    shadow::light_desc desc = light.desc;
    vec2 caster_base = c.base, caster_axis = c.axis;
    if (angled) {
      auto turn = [&](vec2 d) { return vec2{along.dot(d), along.x * d.y - along.y * d.x}; };
      desc.position = feet + turn(desc.position - feet);
      desc.travel = turn(desc.travel);
      caster_base = feet + turn(c.base - feet);
      caster_axis = turn(c.axis);
    }
    rect bounds{};
    bool bounds_empty = true;
    for (int k = 0; k <= n; ++k) {
      const float t = static_cast<float>(k) / static_cast<float>(n);
      const float z = c.z_bottom + (c.z_top - c.z_bottom) * t;
      stamp_row& row = rows[static_cast<size_t>(k)];
      row.v = c.uv_v_bottom + (c.uv_v_top - c.uv_v_bottom) * t;
      shadow::card_point a;
      shadow::card_point b;
      if (!receiver) {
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
      inv_recv = inverse_of(receiver->world);
      rsize = receiver->local.max - receiver->local.min;
      if (std::fabs(rsize.x) < 1e-6f || std::fabs(rsize.y) < 1e-6f)
        return;
    }
    const std::vector<ImTextureID> textures =
        receiver ? std::vector<ImTextureID>{c.albedo, receiver->albedo} : std::vector<ImTextureID>{c.albedo};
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
      v.r = onehot[0] * fade;
      v.g = onehot[1] * fade;
      v.b = onehot[2] * fade;
      v.a = onehot[3] * fade;
      return v;
    };

    for (int k = 0; k < n; ++k) {
      const stamp_row& r0 = rows[static_cast<size_t>(k)];
      const stamp_row& r1 = rows[static_cast<size_t>(k) + 1];
      if (!r0.valid || !r1.valid)
        continue;
      const shadow_vertex quad[4] = {
          make_vertex(r0.p0, r0.a0, c.uv_u0, r0.v),
          make_vertex(r0.p1, r0.a1, c.uv_u1, r0.v),
          make_vertex(r1.p1, r1.a1, c.uv_u1, r1.v),
          make_vertex(r1.p0, r1.a0, c.uv_u0, r1.v),
      };
      writer.add_quad(receiver ? recv_pipe : ground_pipe, textures, quad);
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
  for (size_t li = 0; li < layers.size(); ++li) {
    const shadow_layer& layer = layers[li];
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
      if (hides_floor && !stamp_bounds_empty && hidden.intersects(stamp_bounds)) {
        const vec2 corners[4] = {cell.world.apply({cell.local.min.x, cell.local.min.y}),
            cell.world.apply({cell.local.max.x, cell.local.min.y}),
            cell.world.apply({cell.local.max.x, cell.local.max.y}),
            cell.world.apply({cell.local.min.x, cell.local.max.y})};
        const vec2 uvs[4] = {{cell.uv_min.x, cell.uv_min.y}, {cell.uv_max.x, cell.uv_min.y},
            {cell.uv_max.x, cell.uv_max.y}, {cell.uv_min.x, cell.uv_max.y}};
        shadow_vertex quad[4]{};
        const vec2 feet{cell.world.tx, cell.world.ty};
        for (int i = 0; i < 4; ++i) {
          const vec2 clip = cell.flat ? layer.view.to_clip(corners[i]) : layer.view.to_clip_upright(feet, corners[i]);
          quad[i].x = cell.quad ? cell.quad_clip[i].x : clip.x;
          quad[i].y = cell.quad ? cell.quad_clip[i].y : clip.y;
          quad[i].w = cell.quad ? cell.quad_w[i] : cell.flat ? layer.view.depth(corners[i].y) : 1.0f;
          quad[i].cu = uvs[i].x;
          quad[i].cv = uvs[i].y;
        }
        writer.add_quad(erase_pipe, {cell.albedo}, quad);
        ++erases;
      }
      if (cell.flat || !cell.receives)
        continue;
      for (size_t k = 0; k < lights.size(); ++k) {
        for (const shadow_caster* c : active[li][k]) {
          if (c->owner == cell.owner && c->part == cell.part)
            continue;
          emit_caster(layer, lights[k], *c, &cell, &cell_bounds);
        }
      }
    }
  }
  writer.flush();
  gpu.end_gpu_pass();

  result.stamps = stamps;
  result.erases = erases;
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
    const gpu_pipeline_id blur_pipe = gpu.create_gpu_pipeline(blur_pipeline_desc());
    static constexpr fullscreen_vertex kQuad[4] = {
        {-1.0f, -1.0f, 0.0f, 0.0f}, {1.0f, -1.0f, 1.0f, 0.0f}, {1.0f, 1.0f, 1.0f, 1.0f}, {-1.0f, 1.0f, 0.0f, 1.0f}};
    static constexpr uint16_t kIndices[6] = {0, 1, 2, 0, 2, 3};
    ImTextureID source = result.mask;
    for (int axis = 0; axis < 2; ++axis) {
      gpu_target_group target = gpu.begin_gpu_pass(pass_in_slot(mask_w, mask_h, 2 + axis));
      gpu_blur_uniforms u{};
      u.step_u = axis == 0 ? 1.0f / static_cast<float>(mask_w) : 0.0f;
      u.step_v = axis == 1 ? 1.0f / static_cast<float>(mask_h) : 0.0f;
      std::copy(std::begin(radius_px), std::end(radius_px), u.radius_px);
      gpu.draw_gpu(blur_pipe, kQuad, 4, kIndices, 6, {source}, &u, sizeof(u));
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
