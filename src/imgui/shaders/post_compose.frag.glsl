#version 450
// MIT License © 2026 Binary Dice Games
//
// Post-processing: the chain's first pass (spec/34_post_processing/DESIGN.md
// section 6.8) -- the lit target over the camera background, so effects also
// reach empty areas of the screen. Non-premultiplied output, like the lit
// target. GL port: post_builtin_shaders.hpp (kComposeFragSrc).

layout(location = 0) in vec2 v_uv;
layout(location = 0) out vec4 out_color;

layout(set = 2, binding = 0) uniform sampler2D lit_tex;

layout(set = 3, binding = 0, std140) uniform BuiltinPostUniforms {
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
