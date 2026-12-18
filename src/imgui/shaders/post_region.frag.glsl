#version 450
// MIT License © 2026 Binary Dice Games
//
// Post-processing: keeps a slot's output only inside its effect region
// (spec/52_visibility/DESIGN.md section 3.7), from the `sight` buffer. GL
// port: post_builtin_shaders.hpp (kRegionFragSrc).

layout(location = 0) in vec2 v_uv;
layout(location = 0) out vec4 out_color;

layout(set = 2, binding = 0) uniform sampler2D before_tex;
layout(set = 2, binding = 1) uniform sampler2D after_tex;
layout(set = 2, binding = 2) uniform sampler2D sight_tex;

layout(set = 3, binding = 0, std140) uniform BuiltinPostUniforms {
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
