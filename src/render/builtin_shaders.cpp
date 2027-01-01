// MIT License © 2026 Binary Dice Games
/**
 * @file builtin_shaders.cpp
 * @brief Implementation of builtin_shaders.hpp.
 */
#include "src/render/builtin_shaders.hpp"
#include "src/render/fullscreen_quad.hpp"

#ifdef GENIE_SDL3_GPU_ENABLED
#include "src/imgui/genie_shaders.hpp"
#endif
#include "src/render/gl_gbuffer_shaders.hpp"
#include "src/render/post_builtin_shaders.hpp"

#include <cstddef>
#include <string>
#include <string_view>
#include <utility>

#if defined(GENIE_SDL3_GPU_ENABLED) || defined(GENIE_SDL3_GL_ENABLED)

namespace bdg::genie {

namespace {

struct shader_code {
  const std::vector<uint8_t>& (*spv)() = nullptr;
  std::string_view glsl;
};

#ifdef GENIE_SDL3_GPU_ENABLED
#define GENIE_SPV(function) &function
#else
#define GENIE_SPV(function) nullptr
#endif

shader_code code_of(builtin_shader shader) {
  namespace gl = gl_gbuffer_shaders;
  namespace post = post_builtin_shaders;
  switch (shader) {
    case builtin_shader::geometry_vert:
      return {GENIE_SPV(geometry_vert_spv), gl::kGeometryVertSrc};
    case builtin_shader::geometry_frag:
      return {GENIE_SPV(geometry_frag_spv), gl::kGeometryFragSrc};
    case builtin_shader::geometry_filter_frag:
      return {GENIE_SPV(geometry_filter_frag_spv), gl::kGeometryFilterFragSrc};
    case builtin_shader::lighting_vert:
      return {GENIE_SPV(lighting_vert_spv), gl::kLightingVertSrc};
    case builtin_shader::lighting_frag:
      return {GENIE_SPV(lighting_frag_spv), gl::kLightingFragSrc};
    case builtin_shader::lighting_targets_frag:
      return {GENIE_SPV(lighting_targets_frag_spv), gl::kLightingTargetsFragSrc};
    case builtin_shader::lighting_lit_frag:
      return {GENIE_SPV(lighting_lit_frag_spv), gl::kLightingLitFragSrc};
    case builtin_shader::lighting_ambient_frag:
      return {GENIE_SPV(lighting_ambient_frag_spv), gl::kLightingAmbientFragSrc};
    case builtin_shader::aux_vert:
      return {GENIE_SPV(aux_vert_spv), post::kAuxVertSrc};
    case builtin_shader::aux_frag:
      return {GENIE_SPV(aux_frag_spv), post::kAuxFragSrc};
    case builtin_shader::compose_frag:
      return {GENIE_SPV(post_compose_frag_spv), post::kComposeFragSrc};
    case builtin_shader::region_frag:
      return {GENIE_SPV(post_region_frag_spv), post::kRegionFragSrc};
    case builtin_shader::resolve_frag:
      return {GENIE_SPV(post_resolve_frag_spv), post::kResolveFragSrc};
    case builtin_shader::present_frag:
      return {GENIE_SPV(post_present_frag_spv), post::kPresentFragSrc};
    case builtin_shader::shadow_stamp_vert:
      return {GENIE_SPV(shadow_stamp_vert_spv), gl::kShadowStampVertSrc};
    case builtin_shader::shadow_ground_frag:
      return {GENIE_SPV(shadow_stamp_ground_frag_spv), gl::kShadowStampGroundFragSrc};
    case builtin_shader::shadow_receive_frag:
      return {GENIE_SPV(shadow_stamp_receive_frag_spv), gl::kShadowStampReceiveFragSrc};
    case builtin_shader::shadow_erase_frag:
      return {GENIE_SPV(shadow_erase_frag_spv), gl::kShadowEraseFragSrc};
    case builtin_shader::shadow_blur_frag:
      return {GENIE_SPV(shadow_blur_frag_spv), gl::kShadowBlurFragSrc};
  }
  return {};
}

#undef GENIE_SPV

bool is_vertex(builtin_shader shader) {
  return shader == builtin_shader::geometry_vert || shader == builtin_shader::lighting_vert ||
      shader == builtin_shader::aux_vert || shader == builtin_shader::shadow_stamp_vert;
}

} // namespace

gpu_shader_desc builtin_shader_desc(builtin_shader shader) {
  gpu_shader_desc desc;
  desc.stage = is_vertex(shader) ? gpu_shader_desc::shader_stage::vertex : gpu_shader_desc::shader_stage::fragment;
  const shader_code code = code_of(shader);
  if (code.spv)
    desc.bytecode = code.spv();
  desc.glsl_desktop_source = std::string(code.glsl);
  return desc;
}

gpu_pipeline_desc builtin_pipeline_desc(
    builtin_shader vertex, builtin_shader fragment, std::vector<gpu_vertex_attr> layout, uint32_t stride) {
  gpu_pipeline_desc desc;
  desc.vertex_shader = builtin_shader_desc(vertex);
  desc.fragment_shader = builtin_shader_desc(fragment);
  desc.vertex_layout = std::move(layout);
  desc.vertex_stride = stride;
  return desc;
}

gpu_pipeline_desc fullscreen_pipeline_desc(builtin_shader fragment) {
  return builtin_pipeline_desc(builtin_shader::lighting_vert, fragment,
      {
          {gpu_vertex_attr::format::float2, static_cast<uint32_t>(offsetof(fullscreen_vertex, x))},
          {gpu_vertex_attr::format::float2, static_cast<uint32_t>(offsetof(fullscreen_vertex, u))},
      },
      sizeof(fullscreen_vertex));
}

} // namespace bdg::genie

#endif // GENIE_SDL3_GPU_ENABLED || GENIE_SDL3_GL_ENABLED
