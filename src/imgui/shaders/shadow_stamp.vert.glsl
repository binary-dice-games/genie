#version 450
// MIT License © 2026 Binary Dice Games
//
// Shadow pass -- vertex shader shared by the ground stamp, receiver stamp and
// erase fragment shaders (spec/33_2d_shadows/DESIGN.md section 3.3). Mirrors
// genie_ui_renderer's shadow_vertex; keep gl_gbuffer_shaders.hpp's
// kShadowStampVertSrc in sync.

layout(location = 0) in vec2 in_position; // clip-space (NDC) x, y
layout(location = 1) in vec2 in_caster_uv; // caster silhouette (or erased sprite) uv
layout(location = 2) in vec2 in_local; // receiver-local coordinates, 0..1 inside the receiver quad
layout(location = 3) in vec4 in_rect; // receiver uv rect (u0, v0, u1, v1)
layout(location = 4) in vec4 in_color; // one-hot light channel * fade
layout(location = 5) in vec2 in_w; // x = clip w (ground depth factor under perspective, else 1)

layout(location = 0) out vec2 v_caster_uv;
layout(location = 1) out vec2 v_local;
layout(location = 2) flat out vec4 v_rect;
layout(location = 3) out vec4 v_color;

void main() {
  v_caster_uv = in_caster_uv;
  v_local = in_local;
  v_rect = in_rect;
  v_color = in_color;
  // Same Y negation as geometry.vert.glsl (SDL_GPU: Y-up NDC, top-left texture origin).
  gl_Position = vec4(in_position.x * in_w.x, -in_position.y * in_w.x, 0.0, in_w.x);
}
