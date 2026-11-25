#version 450
// MIT License © 2026 Binary Dice Games
//
// Deferred rendering lighting pass -- vertex shader
// (spec/07_rendering/DESIGN.md's "Lighting pass" section).
//
// A full-screen pass: render_viewport_deferred() supplies a single
// hardcoded clip-space quad (4 vertices, position + uv only -- no per-quad
// data, unlike the geometry pass), so this shader is a pure passthrough.
//
// See geometry.vert.glsl's note on unverified set/binding numbers.

layout(location = 0) in vec2 in_position; // clip-space (NDC) x, y
layout(location = 1) in vec2 in_uv;

layout(location = 0) out vec2 v_uv;

void main() {
  v_uv = in_uv;
  gl_Position = vec4(in_position, 0.0, 1.0);
}
