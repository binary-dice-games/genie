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
  // to_clip() (genie_ui_renderer.cpp) emits NDC with -1 = the screen's top
  // row. SDL_GPU's NDC is Y-up with a top-left texture origin, so negate Y:
  // render-target row v=0 is then the screen's top, the orientation the
  // lighting pass's UV -> world reconstruction and the final composite both
  // assume (spec/07_rendering/DESIGN.md's "Clip-space orientation").
  gl_Position = vec4(in_position.x, -in_position.y, 0.0, 1.0);
}
