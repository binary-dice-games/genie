// MIT License © 2026 Binary Dice Games
/**
 * @file post_builtin_shaders.hpp
 * @brief `#version 330 core` ports of the post-processing chain's built-in
 *        passes (`src/imgui/shaders/post_*.frag.glsl`: compose, resolve,
 *        present; `aux.*.glsl`: the motion/depth/mask aux pass; `text.frag.glsl`: the
 *        font shader) for `sdl3_gl_renderer` (spec/34_post_processing/DESIGN.md
 *        section 4), kept in the common GLSL 3.30 / ES 3.00 subset like
 *        `gl_gbuffer_shaders.hpp`. Kept in sync with the SPIR-V sources by
 *        hand; the vertex stage is `gl_gbuffer_shaders::kLightingVertSrc`.
 */
#pragma once

#include <string_view>

namespace bdg::genie::post_builtin_shaders {

inline constexpr std::string_view kComposeFragSrc = R"GLSL(#version 330 core
in vec2 v_uv;
layout(location = 0) out vec4 out_color;

uniform sampler2D lit_tex;

layout(std140) uniform BuiltinPostUniforms {
  vec4 u0; // background rgba
  vec4 u1; // x: 1 = paint the background ("SolidColor")
  vec4 u2;
};

void main() {
  vec4 lit = texture(lit_tex, v_uv);
  if (u1.x > 0.5) {
    float a = lit.a + u0.a * (1.0 - lit.a);
    vec3 c = lit.rgb * lit.a + u0.rgb * u0.a * (1.0 - lit.a);
    out_color = vec4(a > 0.0 ? c / a : vec3(0.0), a);
  } else {
    out_color = lit;
  }
}
)GLSL";

inline constexpr std::string_view kRegionFragSrc = R"GLSL(#version 330 core
in vec2 v_uv;
layout(location = 0) out vec4 out_color;

uniform sampler2D before_tex;
uniform sampler2D after_tex;
uniform sampler2D sight_tex;

layout(std140) uniform BuiltinPostUniforms {
  vec4 u0; // x: region (1 visible, 2 hidden, 3 remembered, 4 unexplored)
  vec4 u1;
  vec4 u2;
};

void main() {
  vec4 sight = texture(sight_tex, v_uv);
  float w = sight.r;
  if (u0.x > 3.5)
    w = 1.0 - sight.g;
  else if (u0.x > 2.5)
    w = sight.g * (1.0 - sight.r);
  else if (u0.x > 1.5)
    w = 1.0 - sight.r;
  out_color = mix(texture(before_tex, v_uv), texture(after_tex, v_uv), clamp(w, 0.0, 1.0));
}
)GLSL";

inline constexpr std::string_view kResolveFragSrc = R"GLSL(#version 330 core
in vec2 v_uv;
layout(location = 0) out vec4 out_color;

uniform sampler2D source_tex;

layout(std140) uniform BuiltinPostUniforms {
  vec4 u0; // x: exposure, y: tonemapper (0 none, 1 Reinhard, 2 ACES, 3 AgX)
  vec4 u1; // rgb: colour filter x gamma (the former composite tint)
  vec4 u2;
};

vec3 aces(vec3 c) {
  return clamp((c * (2.51 * c + 0.03)) / (c * (2.43 * c + 0.59) + 0.14), 0.0, 1.0);
}

vec3 agx(vec3 c) {
  const mat3 inset = mat3(0.842479062253094, 0.0423282422610123, 0.0423756549057051,
                          0.0784335999999992, 0.878468636469772, 0.0784336,
                          0.0792237451477643, 0.0791661274605434, 0.879142973793104);
  const mat3 outset = mat3(1.19687900512017, -0.0528968517574562, -0.0529716355144438,
                           -0.0980208811401368, 1.15190312990417, -0.0980434501171241,
                           -0.0990297440797205, -0.0989611768448433, 1.15107367264116);
  c = inset * c;
  c = clamp(log2(max(c, vec3(1e-10))), -12.47393, 4.026069);
  c = (c + 12.47393) / 16.49999;
  vec3 x2 = c * c;
  vec3 x4 = x2 * x2;
  c = 15.5 * x4 * x2 - 40.14 * x4 * c + 31.96 * x4 - 6.868 * x2 * c + 0.4298 * x2 + 0.1191 * c - 0.00232;
  return outset * c;
}

void main() {
  vec4 s = texture(source_tex, v_uv);
  vec3 c = max(s.rgb * u0.x, vec3(0.0));
  if (u0.y > 2.5)
    c = agx(c);
  else if (u0.y > 1.5)
    c = aces(c);
  else if (u0.y > 0.5)
    c = c / (1.0 + c);
  out_color = vec4(clamp(c * u1.rgb, 0.0, 1.0), clamp(s.a, 0.0, 1.0));
}
)GLSL";

inline constexpr std::string_view kPresentFragSrc = R"GLSL(#version 330 core
in vec2 v_uv;
layout(location = 0) out vec4 out_color;

uniform sampler2D source_tex;
uniform sampler2D overlay_tex;

layout(std140) uniform BuiltinPostUniforms {
  vec4 u0; // x: 1 = blend overlay_tex over source_tex
  vec4 u1;
  vec4 u2;
};

void main() {
  vec4 s = texture(source_tex, v_uv);
  if (u0.x > 0.5) {
    vec4 o = texture(overlay_tex, v_uv);
    float a = o.a + s.a * (1.0 - o.a);
    vec3 c = o.rgb * o.a + s.rgb * s.a * (1.0 - o.a);
    out_color = vec4(a > 0.0 ? c / a : vec3(0.0), a);
  } else {
    out_color = s;
  }
}
)GLSL";

inline constexpr std::string_view kAuxVertSrc = R"GLSL(#version 330 core
layout(location = 0) in vec2 in_position;
layout(location = 1) in vec3 in_uv_alpha;
layout(location = 2) in vec3 in_motion;
layout(location = 3) in vec4 in_mask;
out vec3 v_uv_alpha;
out vec3 v_motion;
out vec3 v_mask;
void main() {
  v_uv_alpha = in_uv_alpha;
  v_motion = in_motion;
  v_mask = in_mask.xyz;
  gl_Position = vec4(in_position * in_mask.w, 0.0, in_mask.w);
}
)GLSL";

inline constexpr std::string_view kAuxFragSrc = R"GLSL(#version 330 core
in vec3 v_uv_alpha;
in vec3 v_motion;
in vec3 v_mask;
layout(location = 0) out vec4 out_motion;
layout(location = 1) out vec4 out_mask;
uniform sampler2D albedo_tex;
void main() {
  float a = texture(albedo_tex, v_uv_alpha.xy).a * v_uv_alpha.z;
  if (a < 0.001)
    discard;
  vec2 velocity = clamp(0.5 + v_motion.xy / 128.0, 0.0, 1.0);
  out_motion = vec4(velocity, clamp(v_motion.z, 0.0, 1.0), a);
  out_mask = vec4(clamp(v_mask, 0.0, 1.0), a);
}
)GLSL";

inline constexpr std::string_view kTextFragSrc = R"GLSL(#version 330 core
in vec2 v_uv;
in float v_emissive;
in vec4 v_color;

layout(location = 0) out vec4 out_albedo;
layout(location = 1) out vec4 out_normal;
layout(location = 2) out vec4 out_facing;

uniform sampler2D glyph_tex;

layout(std140) uniform TextUniforms {
  vec4 outline_color;
  vec4 params; // x: 1 = SDF glyphs (else coverage), y: outline width in SDF units (0..0.5)
};

void main() {
  float sample_a = texture(glyph_tex, v_uv).a;
  float fill;
  float outer;
  if (params.x > 0.5) {
    // Signed distance: 0.5 is the edge; fwidth() keeps it one pixel wide
    // at any zoom.
    float dist = sample_a - 0.5;
    float w = max(fwidth(dist), 1e-4);
    fill = smoothstep(-w, w, dist);
    outer = params.y > 0.0 ? smoothstep(-w, w, dist + params.y) : fill;
  } else {
    fill = sample_a;
    outer = fill;
  }
  float a_fill = v_color.a * fill;
  float a_outline = outline_color.a * max(outer - fill, 0.0);
  float alpha = a_fill + a_outline * (1.0 - a_fill);
  if (alpha < 0.001)
    discard;
  vec3 rgb = (v_color.rgb * a_fill + outline_color.rgb * a_outline * (1.0 - a_fill)) / alpha;
  out_albedo = vec4(rgb, alpha);
  out_normal = vec4(0.5, 0.5, v_emissive, alpha);
  out_facing = vec4(0.0, 0.0, 0.0, alpha);
}
)GLSL";

} // namespace bdg::genie::post_builtin_shaders
