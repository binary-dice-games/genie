#version 450
// MIT License © 2026 Binary Dice Games
//
// Deferred rendering particle pass -- vertex shader
// (spec/07_rendering/DESIGN.md's "Particle pass" section,
// spec/19_particles/DESIGN.md's rendering integration section).
//
// Per-quad vertex data is built entirely on the CPU by
// render_viewport_deferred() (src/imgui/genie_ui_renderer.cpp), exactly
// like geometry.vert.glsl -- this shader is a near-passthrough, differing
// only in the extra per-vertex tint attribute geometry.vert.glsl doesn't
// carry.
//
// See geometry.vert.glsl's note on unverified set/binding numbers.

layout(location = 0) in vec2 in_position;   // clip-space (NDC) x, y
layout(location = 1) in vec3 in_uv_depth;   // texture u, v, quad depth (unused here -- CPU sort only)
layout(location = 2) in vec4 in_color;      // per-particle tint

layout(location = 0) out vec2 v_uv;
layout(location = 1) out vec4 v_color;

void main() {
  v_uv = in_uv_depth.xy;
  v_color = in_color;
  gl_Position = vec4(in_position, 0.0, 1.0);
}
