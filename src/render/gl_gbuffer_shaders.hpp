// MIT License © 2026 Binary Dice Games
/**
 * @file gl_gbuffer_shaders.hpp
 * @brief Desktop OpenGL 3.3 core GLSL source for the deferred rendering
 *        geometry/lighting/particle pass shaders (spec/07_rendering/DESIGN.md's
 *        "`sdl3_gl_renderer`" section) -- the `sdl3_gl_renderer` counterpart to
 *        `sdl3_gpu_renderer`'s SPIR-V shaders (`src/imgui/shaders/*.glsl`) and
 *        `web_deferred_renderer`'s GLSL ES 300 shaders
 *        (`web_gbuffer_shaders.hpp`).
 *
 * Hand-ported, not compiled from either of those -- `sdl3_gl_renderer`
 * compiles this text directly at runtime via `glCompileShader()`/
 * `glLinkProgram()` (no `glslc`/SPIR-V step, same "plain GLSL text, no
 * build-time compile" model `web_gbuffer_shaders.hpp` already established
 * for its own ES 300 variant). Populated into `gpu_shader_desc::
 * glsl_desktop_source` by `geometry_pipeline_desc()`/`lighting_pipeline_desc()`/
 * `particle_pipeline_desc()` in genie_ui_renderer.cpp, read only by
 * `sdl3_gl_renderer::create_gpu_pipeline()`.
 *
 * Math and vertex/varying layout mirror `src/imgui/shaders/*.glsl` field-for-
 * field; kept in sync by hand with that file and `web_gbuffer_shaders.hpp` --
 * no automated cross-check exists between any of the three, per the
 * note in spec/07_rendering/DESIGN.md's "Shaders" section on
 * `gpu_light_uniform`/`gpu_lighting_uniforms`.
 *
 * One deliberate deviation from `src/imgui/shaders/lighting.frag.glsl`: this
 * shader declares its `LightingUniforms` block's `range`/`light_type` pair as
 * separate `float`/`int` scalars (not a single `vec4` with `.y` reinterpreted
 * as a float, as that file's comment describes) -- `gpu_light_uniform::
 * light_type` (genie_ui_renderer.cpp) is written as a raw `int32_t`, so
 * reading it back as a `vec4` component would reinterpret its bit pattern as
 * a (near-zero, subnormal) float instead of the intended 0/1 value. Declaring
 * it as `int` reads the same raw bytes correctly, with identical std140
 * offsets/size (still one 16-byte group: float + int + vec2 padding).
 */
#pragma once

#include <string>
#include <string_view>

namespace bdg::genie::gl_gbuffer_shaders {

// ── geometry pass (geometry.vert.glsl+geometry.frag.glsl) ────────────────────
// See spec/07_rendering/DESIGN.md's "Geometry pass" section.

// Vertex layout matches genie_ui_renderer.cpp's geometry_vertex: location 0 =
// clip-space xy, location 1 = uv + this quad's pose_component base depth +
// emissive, location 2 = depth-test bias/scale (spec/27_sprite_sorting 6.3).
inline constexpr std::string_view kGeometryVertSrc = R"GLSL(#version 330 core
layout(location = 0) in vec2 in_position;
layout(location = 1) in vec4 in_uv_depth;
layout(location = 2) in vec2 in_depth_map;
out vec2 v_uv;
out float v_base_depth;
out float v_emissive;
out float v_depth_bias;
out float v_depth_scale;
void main() {
  v_uv = in_uv_depth.xy;
  v_base_depth = in_uv_depth.z;
  v_emissive = in_uv_depth.w;
  v_depth_bias = in_depth_map.x;
  v_depth_scale = in_depth_map.y;
  gl_Position = vec4(in_position, 0.0, 1.0);
}
)GLSL";

// Writes the same three G-buffer color targets (albedo, normal, depth-as-
// color) plus gl_FragDepth as geometry.frag.glsl -- a real depth test is what
// makes overlapping quads interleave by depth instead of draw order.
inline constexpr std::string_view kGeometryFragSrc = R"GLSL(#version 330 core
in vec2 v_uv;
in float v_base_depth;
in float v_emissive;
in float v_depth_bias;
in float v_depth_scale;
uniform sampler2D uAlbedo;
uniform sampler2D uNormal;
uniform sampler2D uDepth;
layout(location = 0) out vec4 out_albedo;
layout(location = 1) out vec4 out_normal;
layout(location = 2) out vec4 out_depth;
void main() {
  vec4 albedo = texture(uAlbedo, v_uv);
  if (albedo.a < 0.001)
    discard;
  // uNormal/uDepth are always bound -- render_viewport_deferred() substitutes
  // a shared flat-normal/zero-depth placeholder when a material doesn't set
  // normal_texture/depth_texture, so this shader never branches on presence.
  vec3 normal = texture(uNormal, v_uv).xyz;
  float depth_offset = texture(uDepth, v_uv).r;
  float final_depth = v_base_depth + depth_offset;
  out_albedo = albedo;
  out_normal = vec4(normal, 1.0 - v_emissive); // alpha = 1 - emissive
  out_depth = vec4(final_depth, final_depth, final_depth, 1.0);
  gl_FragDepth = v_depth_bias + v_depth_scale * clamp(final_depth, 0.0, 1.0);
}
)GLSL";

// ── lighting pass (lighting.vert.glsl+lighting.frag.glsl) ────────────────────
// See spec/07_rendering/DESIGN.md's "Lighting pass" section.

// Vertex layout matches genie_ui_renderer.cpp's fullscreen_vertex: location 0
// = clip-space xy, location 1 = uv. A hardcoded full-screen quad.
inline constexpr std::string_view kLightingVertSrc = R"GLSL(#version 330 core
layout(location = 0) in vec2 in_position;
layout(location = 1) in vec2 in_uv;
out vec2 v_uv;
void main() {
  v_uv = in_uv;
  gl_Position = vec4(in_position, 0.0, 1.0);
}
)GLSL";

// Samples the geometry pass's three G-buffers and combines them with the
// scene's lights, mirroring lighting.frag.glsl's math field-for-field. The
// LightingUniforms block's layout matches gpu_lighting_uniforms/
// gpu_light_uniform (genie_ui_renderer.cpp) byte-for-byte -- see this file's
// header comment on the range/light_type deviation from the SPIR-V version.
inline constexpr std::string_view kLightingFragSrc = R"GLSL(#version 330 core
#define MAX_LIGHTS 16
#define LIGHT_TYPE_POINT 0
#define LIGHT_TYPE_DIRECTIONAL 1
#define LIGHT_TYPE_AMBIENT 2

in vec2 v_uv;
out vec4 out_color;

uniform sampler2D uAlbedo;
uniform sampler2D uNormal;
uniform sampler2D uDepth;

struct GpuLight {
  vec4 pos;             // xyz = world pos (z = pose depth), w unused
  vec4 dir;              // xy = direction * cos(elevation), z = sin(elevation)
  vec4 color_intensity; // rgb = color, a = intensity
  float range;
  int light_type;       // 0 = Point, 1 = Directional, 2 = Ambient
  vec2 _pad;
};

layout(std140) uniform LightingUniforms {
  vec4 camera;         // x, y, zoom, unused
  vec4 viewport_size;  // width, height, unused, unused
  ivec4 light_count;   // x = count, yzw unused
  GpuLight lights[MAX_LIGHTS];
};

void main() {
  vec4 albedo = texture(uAlbedo, v_uv);
  vec4 normal_sample = texture(uNormal, v_uv);
  vec3 normal = normalize(normal_sample.xyz * 2.0 - 1.0);
  float emissive = clamp(1.0 - normal_sample.a, 0.0, 1.0);
  float depth = texture(uDepth, v_uv).r;

  // Inverse of render_viewport_deferred()'s world -> screen mapping:
  // screen = (world - camera) * zoom + viewport_size * 0.5.
  vec2 screen_px = v_uv * viewport_size.xy;
  vec2 world_xy = camera.xy + (screen_px - viewport_size.xy * 0.5) / camera.z;
  vec3 frag_pos = vec3(world_xy, depth);

  vec3 lit = vec3(0.0);
  int count = light_count.x;
  for (int i = 0; i < count && i < MAX_LIGHTS; ++i) {
    GpuLight light = lights[i];

    if (light.light_type == LIGHT_TYPE_AMBIENT) {
      lit += light.color_intensity.rgb * light.color_intensity.a;
      continue;
    }

    vec3 light_dir;
    float attenuation = 1.0;
    if (light.light_type == LIGHT_TYPE_DIRECTIONAL) {
      light_dir = normalize(vec3(-light.dir.xy, light.dir.z));
    } else {
      vec3 to_light = light.pos.xyz - frag_pos;
      float dist = length(to_light);
      light_dir = dist > 0.0001 ? to_light / dist : vec3(0.0, 0.0, 1.0);
      float range = max(light.range, 0.0001);
      attenuation = clamp(1.0 - dist / range, 0.0, 1.0);
    }

    float ndotl = max(dot(normal, light_dir), 0.0);
    lit += light.color_intensity.rgb * light.color_intensity.a * ndotl * attenuation;
  }

  out_color = vec4(mix(albedo.rgb * lit, albedo.rgb, emissive), albedo.a);
}
)GLSL";

// ── particle pass (particle.vert.glsl+particle.frag.glsl) ────────────────────
// See spec/07_rendering/DESIGN.md's "Particle pass" section.

// Vertex layout matches genie_ui_renderer.cpp's particle_vertex: location 0 =
// clip-space xy, location 1 = uv + slice-mapped depth (written as
// gl_FragDepth), location 2 = per-particle RGBA tint.
inline constexpr std::string_view kParticleVertSrc = R"GLSL(#version 330 core
layout(location = 0) in vec2 in_position;
layout(location = 1) in vec3 in_uv_depth;
layout(location = 2) in vec4 in_color;
out vec2 v_uv;
out vec4 v_color;
out float v_depth;
void main() {
  v_uv = in_uv_depth.xy;
  v_color = in_color;
  v_depth = in_uv_depth.z;
  gl_Position = vec4(in_position, 0.0, 1.0);
}
)GLSL";

// Unlit: tint * sampled texture, no per-pixel scene lighting -- the accepted
// trade-off for real alpha blending after the deferred lighting composite
// (see spec/19_particles/DESIGN.md's rendering integration section).
inline constexpr std::string_view kParticleFragSrc = R"GLSL(#version 330 core
in vec2 v_uv;
in vec4 v_color;
in float v_depth;
uniform sampler2D uAlbedo;
out vec4 out_color;
void main() {
  out_color = v_color * texture(uAlbedo, v_uv);
  gl_FragDepth = v_depth;
}
)GLSL";

// ── GLES 3.0 / WebGL2 profile ────────────────────────────────────────────────

/// @brief Desktop header every shader above starts with.
inline constexpr std::string_view kDesktopVersionLine = "#version 330 core";

/// @brief What `to_gles300()` puts in its place: GLSL ES 3.00 plus the
///        default precisions ES requires (fragment shaders have none for
///        float otherwise).
inline constexpr std::string_view kGles300Header =
    "#version 300 es\n"
    "precision highp float;\n"
    "precision highp int;\n"
    "precision highp sampler2D;";

/**
 * @brief Rewrite one of the `#version 330 core` shaders above (or any
 *        source starting with that line) into GLSL ES 3.00 for
 *        `sdl3_gl_renderer`'s GLES profile (`GENIE_GL_ES`; the browser
 *        build, spec/20_webassembly/DESIGN.md section 3).
 *
 * Only the version line changes: the shared sources are written in the
 * common subset of GLSL 3.30 core and GLSL ES 3.00 (explicit float
 * literals, no implicit int-to-float conversions), so one hand-maintained
 * copy serves both profiles.
 *
 * @param desktop_src Shader text starting with `kDesktopVersionLine`.
 * @return The ES source; `desktop_src` unchanged if it doesn't start with
 *         that line (e.g. already ES).
 */
inline std::string to_gles300(std::string_view desktop_src) {
  if (desktop_src.substr(0, kDesktopVersionLine.size()) != kDesktopVersionLine)
    return std::string(desktop_src);
  std::string out(kGles300Header);
  out.append(desktop_src.substr(kDesktopVersionLine.size()));
  return out;
}

} // namespace bdg::genie::gl_gbuffer_shaders
