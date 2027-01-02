// MIT License © 2026 Binary Dice Games
//
// Post-processing aux pass -- vertex shader (spec/34_post_processing/DESIGN.md
// section 3.5). Re-draws the geometry pass's quads (stream 0, as
// geometry.vert.glsl reads them) with motion, depth and mask (stream 1).

layout(location = 0) in vec3 in_position; // clip-space xy, clip w
layout(location = 1) in vec2 in_uv;
layout(location = 2) in vec4 in_color;
layout(location = 3) in uint in_data0;
layout(location = 4) in uint in_data1;
layout(location = 5) in vec4 in_haze; // unused
layout(location = 6) in vec3 in_motion; // velocity px (x, y), depth 0..1
layout(location = 7) in vec4 in_mask;   // mask rgb

VARYING(0) out vec3 v_uv_alpha;
VARYING(1) out vec3 v_motion;
VARYING(2) out vec3 v_mask;
VARYING(3) flat out uint v_slot;

void main() {
  v_uv_alpha = vec3(in_uv * (65535.0 / 32768.0), in_color.a * float(1u << ((in_data1 >> 15u) & 3u)));
  v_motion = in_motion;
  v_mask = in_mask.xyz;
  v_slot = (in_data0 >> 24u) & 15u;
  float w = in_position.z;
  gl_Position = vec4(in_position.x * w, CLIP_Y(in_position.y * w), 0.0, w);
}
