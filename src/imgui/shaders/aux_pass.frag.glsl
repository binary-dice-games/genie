#version 450
// MIT License © 2026 Binary Dice Games
//
// Post-processing aux pass -- fragment shader (spec/34_post_processing/DESIGN.md
// section 3.5): coverage from the quad's albedo texel times its tint alpha,
// blended "over" like the G-buffer. Target 0 = (velocity encoded 0.5 + v/128,
// depth, coverage), target 1 = (mask rgb, coverage). GL port:
// post_builtin_shaders.hpp (kAuxFragSrc).

layout(location = 0) in vec3 v_uv_alpha;
layout(location = 1) in vec3 v_motion;
layout(location = 2) in vec3 v_mask;

layout(location = 0) out vec4 out_motion;
layout(location = 1) out vec4 out_mask;

layout(set = 2, binding = 0) uniform sampler2D albedo_tex;

void main() {
  float a = texture(albedo_tex, v_uv_alpha.xy).a * v_uv_alpha.z;
  if (a < 0.001)
    discard;
  vec2 velocity = clamp(0.5 + v_motion.xy / 128.0, 0.0, 1.0);
  out_motion = vec4(velocity, clamp(v_motion.z, 0.0, 1.0), a);
  out_mask = vec4(clamp(v_mask, 0.0, 1.0), a);
}
