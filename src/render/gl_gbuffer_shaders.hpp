// MIT License © 2026 Binary Dice Games
/**
 * @file gl_gbuffer_shaders.hpp
 * @brief Desktop OpenGL 3.3 core GLSL source for the deferred rendering
 *        geometry/lighting/particle pass shaders (spec/07_rendering/DESIGN.md's
 *        "`sdl3_gl_renderer`" section) -- the `sdl3_gl_renderer` counterpart to
 *        `sdl3_gpu_renderer`'s SPIR-V shaders (`src/imgui/shaders/*.glsl`).
 *
 * Hand-ported, not compiled from those -- `sdl3_gl_renderer`
 * compiles this text directly at runtime via `glCompileShader()`/
 * `glLinkProgram()` (no `glslc`/SPIR-V step); `to_gles300()` below derives
 * the GLES 3.0 profile from the same text. Populated into `gpu_shader_desc::
 * glsl_desktop_source` by `geometry_pipeline_desc()`/`lighting_pipeline_desc()`/
 * `particle_pipeline_desc()` in genie_ui_renderer.cpp, read only by
 * `sdl3_gl_renderer::create_gpu_pipeline()`.
 *
 * Math and vertex/varying layout mirror `src/imgui/shaders/*.glsl` field-for-
 * field; kept in sync by hand with those files -- no automated cross-check
 * exists between the two, per the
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
// clip-space xy, location 1 = uv + emissive, location 2 = RGBA tint.
inline constexpr std::string_view kGeometryVertSrc = R"GLSL(#version 330 core
layout(location = 0) in vec2 in_position;
layout(location = 1) in vec3 in_uv_emissive;
layout(location = 2) in vec4 in_color;
out vec2 v_uv;
out float v_emissive;
out vec4 v_color;
void main() {
  v_uv = in_uv_emissive.xy;
  v_emissive = in_uv_emissive.z;
  v_color = in_color;
  gl_Position = vec4(in_position, 0.0, 1.0);
}
)GLSL";

// Writes the same two blended G-buffer color targets as geometry.frag.glsl:
// albedo = (rgb, coverage), normal = (x, y, emissive, coverage). No depth
// output: draw order decides overlap
// (spec/28_unified_deferred_rendering/DESIGN.md sections 3.2-3.3).
inline constexpr std::string_view kGeometryFragSrc = R"GLSL(#version 330 core
in vec2 v_uv;
in float v_emissive;
in vec4 v_color;
uniform sampler2D uAlbedo;
uniform sampler2D uNormal;
layout(location = 0) out vec4 out_albedo;
layout(location = 1) out vec4 out_normal;
void main() {
  vec4 albedo = v_color * texture(uAlbedo, v_uv);
  if (albedo.a < 0.001)
    discard;
  // uNormal is always bound -- render_viewport_deferred() substitutes a
  // shared flat-normal placeholder when an image has no normal page.
  vec2 normal_xy = texture(uNormal, v_uv).xy;
  out_albedo = albedo;
  out_normal = vec4(normal_xy, v_emissive, albedo.a);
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

// Samples the geometry pass's two G-buffers and combines them with the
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

struct GpuLight {
  vec4 pos;             // xyz = world pos (z = height above the z = 0 plane), w unused
  vec4 dir;              // xy = direction * cos(elevation), z = sin(elevation)
  vec4 color_intensity; // rgb = color, a = intensity
  float range;
  int light_type;       // 0 = Point, 1 = Directional, 2 = Ambient
  vec2 _pad;
};

layout(std140) uniform LightingUniforms {
  vec4 camera;         // x, y, zoom, unused
  vec4 viewport_size;  // width, height, debug view (1 = normals), unused
  ivec4 light_count;   // x = count, yzw unused
  GpuLight lights[MAX_LIGHTS];
};

void main() {
  // Both targets were blended "over" a cleared (0,0,0,0) target, so their
  // colour channels hold coverage-weighted values: divide by coverage
  // (spec/28_unified_deferred_rendering/DESIGN.md sections 3.2-3.4).
  vec4 albedo_sample = texture(uAlbedo, v_uv);
  vec4 normal_sample = texture(uNormal, v_uv);
  float coverage = albedo_sample.a;
  float inv_coverage = coverage > 0.0001 ? 1.0 / coverage : 0.0;
  vec3 albedo = albedo_sample.rgb * inv_coverage;
  vec2 normal_xy = normal_sample.rg * inv_coverage * 2.0 - 1.0;
  vec3 normal = vec3(normal_xy, sqrt(max(0.0, 1.0 - dot(normal_xy, normal_xy))));
  float emissive = clamp(normal_sample.b * inv_coverage, 0.0, 1.0);
  // viewport_size.z = 1: the editor's "Normal Buffer" debug view.
  if (viewport_size.z > 0.5) {
    out_color = vec4(normal * 0.5 + 0.5, coverage);
    return;
  }

  // Inverse of render_viewport_deferred()'s world -> screen mapping:
  // screen = (world - camera) * zoom + viewport_size * 0.5.
  vec2 screen_px = v_uv * viewport_size.xy;
  vec2 world_xy = camera.xy + (screen_px - viewport_size.xy * 0.5) / camera.z;
  vec3 frag_pos = vec3(world_xy, 0.0);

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

  out_color = vec4(mix(albedo * lit, albedo, emissive), coverage);
}
)GLSL";

// ── particle pass (particle.vert.glsl+particle.frag.glsl) ────────────────────
// See spec/07_rendering/DESIGN.md's "Particle pass" section.

// Vertex layout matches genie_ui_renderer.cpp's particle_vertex: location 0 =
// clip-space xy, location 1 = uv, location 2 = per-particle RGBA tint.
inline constexpr std::string_view kParticleVertSrc = R"GLSL(#version 330 core
layout(location = 0) in vec2 in_position;
layout(location = 1) in vec2 in_uv;
layout(location = 2) in vec4 in_color;
out vec2 v_uv;
out vec4 v_color;
void main() {
  v_uv = in_uv;
  v_color = in_color;
  gl_Position = vec4(in_position, 0.0, 1.0);
}
)GLSL";

// Unlit: tint * sampled texture, alpha-blended onto the lit composite.
inline constexpr std::string_view kParticleFragSrc = R"GLSL(#version 330 core
in vec2 v_uv;
in vec4 v_color;
uniform sampler2D uAlbedo;
out vec4 out_color;
void main() {
  out_color = v_color * texture(uAlbedo, v_uv);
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
