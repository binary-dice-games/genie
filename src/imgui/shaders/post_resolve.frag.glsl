#version 450
// MIT License © 2026 Binary Dice Games
//
// Post-processing resolve between the Scene and Final stages
// (spec/34_post_processing/DESIGN.md section 3.4): exposure, tone curve,
// then the camera's colour filter and gamma multiply, clamped to [0, 1].
// GL port: post_builtin_shaders.hpp (kResolveFragSrc).

layout(location = 0) in vec2 v_uv;
layout(location = 0) out vec4 out_color;

layout(set = 2, binding = 0) uniform sampler2D source_tex;

layout(set = 3, binding = 0, std140) uniform BuiltinPostUniforms {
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
