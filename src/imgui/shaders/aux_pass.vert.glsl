#version 450
// MIT License © 2026 Binary Dice Games
//
// Post-processing aux pass -- vertex shader (spec/34_post_processing/DESIGN.md
// section 3.5). Re-draws the geometry pass's quads with per-vertex motion,
// depth and mask; Y is negated like geometry.vert.glsl. GL port:
// post_builtin_shaders.hpp (kAuxVertSrc).

layout(location = 0) in vec2 in_position;   // clip-space xy
layout(location = 1) in vec3 in_uv_alpha;   // atlas uv, tint alpha
layout(location = 2) in vec3 in_motion;     // velocity px (x, y), depth 0..1
layout(location = 3) in vec4 in_mask;       // mask rgb, clip w

layout(location = 0) out vec3 v_uv_alpha;
layout(location = 1) out vec3 v_motion;
layout(location = 2) out vec3 v_mask;

void main() {
  v_uv_alpha = in_uv_alpha;
  v_motion = in_motion;
  v_mask = in_mask.xyz;
  gl_Position = vec4(in_position.x * in_mask.w, -in_position.y * in_mask.w, 0.0, in_mask.w);
}
