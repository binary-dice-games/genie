// MIT License © 2026 Binary Dice Games
/**
 * @file viewport_pipelines.cpp
 * @brief Implementation of viewport_pipelines.hpp.
 */
#include "src/imgui/viewport_common.hpp"
#include "src/render/viewport_pipelines.hpp"
#include "src/render/builtin_shaders.hpp"
#include "src/assets/asset_manager.hpp"
#include "src/assets/shader_asset.hpp"
#include "src/assets/texture_asset.hpp"
#include "src/math/facing.hpp"
#include "src/math/view_2d.hpp"
#include "src/render/deferred_renderer.hpp"
#include "src/scene/tilemap_component.hpp"
#include "src/server/genie_context.hpp"
#ifndef GENIE_PLAYER_ONLY
#include "src/imgui/asset_preview.hpp"
#endif
#include "src/render/sprite_shader_prelude.hpp"

#include <imgui.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

#ifdef WISH_IMGUI_ENABLED

#if defined(GENIE_SDL3_GPU_ENABLED) || defined(GENIE_SDL3_GL_ENABLED)

namespace bdg::genie::viewport {

using namespace bdg::bison;
namespace wish = bdg::wish;

static_assert(sizeof(gpu_light_uniform) == 112, "keep gpu_light_uniform a whole number of 16-byte std140 groups");

namespace {

/// @brief `packed_vertex`'s attributes (stream 0).
std::vector<gpu_vertex_attr> packed_layout() {
  return {
      {gpu_vertex_attr::format::float3, static_cast<uint32_t>(offsetof(packed_vertex, x))}, // x, y, w
      {gpu_vertex_attr::format::ushort2_norm, static_cast<uint32_t>(offsetof(packed_vertex, u))},
      {gpu_vertex_attr::format::ubyte4_norm, static_cast<uint32_t>(offsetof(packed_vertex, r))},
      {gpu_vertex_attr::format::uint1, static_cast<uint32_t>(offsetof(packed_vertex, data0))},
      {gpu_vertex_attr::format::uint1, static_cast<uint32_t>(offsetof(packed_vertex, data1))},
      {gpu_vertex_attr::format::ubyte4_norm, static_cast<uint32_t>(offsetof(packed_vertex, haze))},
  };
}

} // namespace

void texture_table(gpu_shader_desc& shader) {
  shader.sampler_count = kTextureSlots;
  shader.glsl_sampler_names.clear();
  for (int i = 0; i < kTextureSlots; ++i)
    shader.glsl_sampler_names.push_back("tex" + std::to_string(i));
}

gpu_pipeline_desc geometry_pipeline_desc() {
  gpu_pipeline_desc desc = builtin_pipeline_desc(
      builtin_shader::geometry_vert, builtin_shader::geometry_frag, packed_layout(), sizeof(packed_vertex));
  texture_table(desc.fragment_shader);
  desc.fragment_shader.uniform_buffer_size = sizeof(geometry_uniforms);
  desc.fragment_shader.glsl_uniform_block = "GeometryUniforms";
  desc.color_target_count = 3; // albedo, normal, facing (spec/28 3.2, spec/33 3.6)
  // Coverage blend on every target (spec/28 section 3.3): translucent texels
  // and particles blend over what is already drawn, since there is no
  // depth test.
  desc.blend_mode = gpu_blend_mode::Over;
  return desc;
}

// ── Sprite shader binding (spec/07_rendering/DESIGN.md's "Sprite shaders"
// section) ───────────────────────────────────────────────────────────────────
//
// Customizes only geometry_pipeline_desc()'s fragment stage/sampler count/
// uniform size, per the mesh's resolved shader_asset (if any) -- the vertex
// shader, vertex layout, and 3-color-target contract above stay fixed and
// shared by every sprite.

float current_time_seconds() {
  using clock = std::chrono::steady_clock;
  static const clock::time_point start = clock::now();
  return std::chrono::duration<float>(clock::now() - start).count();
}

/// @brief std140 base alignment (bytes) for a 1-4 component scalar/vector:
///        float=4, vec2=8, vec3/vec4=16 (vec3 aligns like vec4 in std140,
///        with 4 bytes of trailing padding).
size_t std140_align(int32_t component_count) {
  switch (std::clamp(component_count, 1, 4)) {
    case 1:
      return 4;
    case 2:
      return 8;
    default:
      return 16;
  }
}

/// @brief std140 storage size (bytes, unpadded) for a 1-4 component
///        scalar/vector.
size_t std140_size(int32_t component_count) {
  return static_cast<size_t>(std::clamp(component_count, 1, 4)) * 4;
}

size_t align_up(size_t offset, size_t alignment) {
  return (offset + alignment - 1) / alignment * alignment;
}

/// @brief Total std140-packed byte size of @p shader's declared `"params"`
///        list -- shared by `surface_geometry_pipeline_desc()` (pipeline
///        creation, needs the size up front) and `pack_geometry_uniforms()`
///        (needs the identical layout when actually writing values), so the
///        two can never drift apart.
size_t geometry_uniform_buffer_size(shader_asset& shader) {
  size_t offset = 0;
  for (size_t i = 0; i < shader.param_count(); ++i) {
    shader_param_desc* desc = shader.param_at(i);
    if (!desc)
      continue;
    int32_t comp = desc->get_as<int32_t>("component_count"_key, 1);
    offset = align_up(offset, std140_align(comp));
    offset += std140_size(comp);
  }
  return align_up(offset, 16); // Whole-block size rounded to a 16-byte group, matching gpu_lighting_uniforms.
}

gpu_pipeline_desc surface_geometry_pipeline_desc(shader_asset* shader) {
  gpu_pipeline_desc desc = geometry_pipeline_desc();
  if (!shader)
    return desc;
  desc.fragment_shader.glsl_sampler_names.clear();
  desc.fragment_shader.glsl_uniform_block.clear();
#ifdef GENIE_SDL3_GPU_ENABLED
  if (!shader->fragment_spv().empty()) {
    desc.fragment_shader.bytecode = shader->fragment_spv();
    // Older, complete shaders write albedo and normal only.
    if (shader->fragment_glsl().empty())
      desc.written_color_targets = 2;
  }
#endif
#ifdef GENIE_SDL3_GL_ENABLED
  if (std::string glsl = shader->fragment_glsl(); !glsl.empty()) {
    desc.fragment_shader.glsl_desktop_source = std::move(glsl);
    desc.fragment_shader.glsl_uniform_block = std::string(sprite_shader::kUniformBlock);
    std::vector<std::string> textures;
    for (size_t i = 0; i < shader->texture_count(); ++i) {
      shader_texture_desc* texture = shader->texture_at(i);
      textures.push_back(texture ? texture->get_as<std::string>("name"_key, "") : std::string{});
    }
    desc.fragment_shader.glsl_sampler_names = sprite_shader::sampler_names(textures);
  }
#endif
  // 2 fixed (albedo/normal, bindings 0-1) + this shader's own declared
  // additional textures (bindings 2+) -- see build_geometry_textures()/
  // shader_texture_desc's doc comment on why the fixed two are never
  // reordered or omitted.
  desc.fragment_shader.sampler_count = 2 + static_cast<uint32_t>(shader->texture_count());
  desc.fragment_shader.uniform_buffer_size = static_cast<uint32_t>(geometry_uniform_buffer_size(*shader));
  return desc;
}

bool runs_on(const shader_asset& shader, const deferred_capable_renderer& gpu) {
  return gpu.uses_glsl() ? !shader.fragment_glsl().empty() : !shader.fragment_spv().empty();
}

std::vector<uint8_t> pack_geometry_uniforms(shader_asset& shader, const dynamic& surface, float time,
    float camera_x, float camera_y, float viewport_w, float viewport_h, const gpu_light_uniform* primary_light,
    const rect& image_uv) {
  std::vector<uint8_t> buf(geometry_uniform_buffer_size(shader), 0);
  size_t offset = 0;
  for (size_t i = 0; i < shader.param_count(); ++i) {
    shader_param_desc* desc = shader.param_at(i);
    if (!desc)
      continue;
    int32_t comp = std::clamp(desc->get_as<int32_t>("component_count"_key, 1), 1, 4);
    size_t size = std140_size(comp);
    offset = align_up(offset, std140_align(comp));

    std::array<float, 4> value{0.0f, 0.0f, 0.0f, 0.0f};
    auto usage = static_cast<ShaderParamUsage>(desc->get_as<int32_t>("usage"_key, 0));
    switch (usage) {
      case ShaderParamUsage::Time:
        value[0] = time;
        break;
      case ShaderParamUsage::CameraPosition:
        value[0] = camera_x;
        value[1] = camera_y;
        break;
      case ShaderParamUsage::ViewportSize:
        value[0] = viewport_w;
        value[1] = viewport_h;
        break;
      case ShaderParamUsage::PrimaryLightPosition:
        if (primary_light) {
          value[0] = primary_light->pos_x;
          value[1] = primary_light->pos_y;
          value[2] = primary_light->pos_z;
        }
        break;
      case ShaderParamUsage::PrimaryLightColor:
        if (primary_light) {
          value[0] = primary_light->color_r;
          value[1] = primary_light->color_g;
          value[2] = primary_light->color_b;
        }
        break;
      case ShaderParamUsage::PrimaryLightIntensity:
        if (primary_light)
          value[0] = primary_light->intensity;
        break;
      case ShaderParamUsage::ImageRect:
        value = {image_uv.min.x, image_uv.min.y, image_uv.max.x, image_uv.max.y};
        break;
      case ShaderParamUsage::Custom:
      default: {
        std::string slot_name = desc->get_as<std::string>("name"_key, "");
        if (auto* params_obj = surface.findField<dynamic_ptr>("shader_params"_key); params_obj && *params_obj) {
          if (auto* pf = (*params_obj)->findField<std::vector<float>>(key_t{slot_name})) {
            for (int32_t c = 0; c < comp && static_cast<size_t>(c) < pf->size(); ++c)
              value[static_cast<size_t>(c)] = (*pf)[static_cast<size_t>(c)];
          }
        }
        break;
      }
    }
    std::memcpy(buf.data() + offset, value.data(), size);
    offset += size;
  }
  return buf;
}

std::vector<ImTextureID> build_geometry_textures(wish::imgui_renderer& r, shader_asset& shader,
    const dynamic& surface, asset_manager& am, const wish::context& s, ImTextureID albedo_tex,
    ImTextureID normal_tex, ImTextureID white_tex) {
  std::vector<ImTextureID> textures{albedo_tex, normal_tex};
  textures.reserve(2 + shader.texture_count());
  for (size_t i = 0; i < shader.texture_count(); ++i) {
    shader_texture_desc* desc = shader.texture_at(i);
    std::string slot_name = desc ? desc->get_as<std::string>("name"_key, "") : "";

    ImTextureID tex{};
    if (auto* textures_obj = surface.findField<dynamic_ptr>("shader_textures"_key); textures_obj && *textures_obj) {
      if (auto* path = (*textures_obj)->findField<std::string>(key_t{slot_name}); path && !path->empty()) {
        try {
          if (auto loaded = std::dynamic_pointer_cast<texture_asset>(am.load(*path, "TextureAsset"_key)))
            tex = resolve_texture(r, *loaded, s);
        } catch (const std::runtime_error&) {
          // A path outside the sandbox binds white, like an unset slot.
        }
      }
    }
    if (!tex)
      tex = white_tex;
    textures.push_back(tex);
  }
  return textures;
}

lighting_variant lighting_variant_for(const gpu_lighting_uniforms& uniforms, int targets) {
  if (uniforms.debug_view != 0.0f)
    return lighting_variant::Full;
  if (targets > 1)
    return lighting_variant::Targets;
  const bool ambient_only = std::all_of(uniforms.lights, uniforms.lights + uniforms.light_count,
      [](const gpu_light_uniform& l) { return l.light_type == 2; });
  return ambient_only ? lighting_variant::Ambient : lighting_variant::Lit;
}

gpu_pipeline_desc lighting_pipeline_desc(gpu_target_format format, int targets, lighting_variant variant) {
  constexpr builtin_shader kShaders[] = {builtin_shader::lighting_frag, builtin_shader::lighting_targets_frag,
      builtin_shader::lighting_lit_frag, builtin_shader::lighting_ambient_frag};
  gpu_pipeline_desc desc = fullscreen_pipeline_desc(kShaders[static_cast<size_t>(variant)]);
  desc.target_format = format;
  desc.fragment_shader.sampler_count = 6; // albedo, normal, shadow mask, facing, occlusion map, ground window
  desc.fragment_shader.uniform_buffer_size = sizeof(gpu_lighting_uniforms);
  desc.color_target_count = targets; // 2: + the illumination-only `light` output
  return desc;
}

gpu_pipeline_desc aux_pipeline_desc() {
  std::vector<gpu_vertex_attr> layout = packed_layout();
  layout.push_back({gpu_vertex_attr::format::float3, static_cast<uint32_t>(offsetof(aux_vertex, vx)), 1});
  layout.push_back({gpu_vertex_attr::format::ubyte4_norm, static_cast<uint32_t>(offsetof(aux_vertex, mr)), 1});
  gpu_pipeline_desc desc = builtin_pipeline_desc(
      builtin_shader::aux_vert, builtin_shader::aux_frag, std::move(layout), sizeof(packed_vertex));
  desc.second_stride = sizeof(aux_vertex);
  texture_table(desc.fragment_shader);
  desc.color_target_count = 2;
  desc.blend_mode = gpu_blend_mode::Over;
  return desc;
}

} // namespace bdg::genie::viewport

#endif // GENIE_SDL3_GPU_ENABLED || GENIE_SDL3_GL_ENABLED

#endif // WISH_IMGUI_ENABLED
