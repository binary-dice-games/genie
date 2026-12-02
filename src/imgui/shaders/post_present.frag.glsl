#version 450
// MIT License © 2026 Binary Dice Games
//
// Post-processing present pass (spec/34_post_processing/DESIGN.md sections
// 3.7 and 3.9): copies/upscales the chain output to the Viewport's size and
// lays the after-post-processing overlay layers over it. Also the history
// copy. GL port: post_builtin_shaders.hpp (kPresentFragSrc).

layout(location = 0) in vec2 v_uv;
layout(location = 0) out vec4 out_color;

layout(set = 2, binding = 0) uniform sampler2D source_tex;
layout(set = 2, binding = 1) uniform sampler2D overlay_tex;

layout(set = 3, binding = 0, std140) uniform BuiltinPostUniforms {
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
