#version 450
// MIT License © 2026 Binary Dice Games
//
// Deferred rendering geometry pass -- vertex shader
// (spec/07_rendering/DESIGN.md's "Geometry pass" section).
//
// Per-quad vertex data is built entirely on the CPU by
// render_viewport_deferred() (src/imgui/genie_ui_renderer.cpp): world ->
// clip-space (NDC) conversion happens there (view_2d::to_clip()). This
// shader is therefore a near-passthrough.
//
// Descriptor set/binding numbers follow SDL_GPU's resource-binding
// convention (samplers at set 2, uniform buffers at set 3, per stage).

layout(location = 0) in vec2 in_position; // clip-space (NDC) x, y
layout(location = 1) in vec3 in_uv_emissive; // texture u, v, emissive
layout(location = 2) in vec4 in_color; // tint: mesh colour or particle colour
layout(location = 3) in vec2 in_facing; // height above the sprite base, upright flag
// -1 for a mirrored axis of the normal map; the magnitude is 1 + how a turned
// view turns it (spec/53_view_directions, spec/61_isometric_view): 1 to swap
// its x and y first, 2 to turn it an eighth afterwards, 3 for both; z: clip w.
layout(location = 4) in vec3 in_normal_sign_w;

layout(location = 0) out vec2 v_uv;
layout(location = 1) out float v_emissive;
layout(location = 2) out vec4 v_color;
layout(location = 3) out vec2 v_facing;
layout(location = 4) out vec2 v_normal_sign;
layout(location = 5) flat out float v_normal_turn;

void main() {
  v_uv = in_uv_emissive.xy;
  v_emissive = in_uv_emissive.z;
  v_color = in_color;
  v_normal_sign = sign(in_normal_sign_w.xy);
  v_normal_turn = abs(in_normal_sign_w.x) - 1.0;
  // Stored as (h + 64) / 512, so an 8-bit channel covers -64..448.
  v_facing = vec2((in_facing.x + 64.0) / 512.0, in_facing.y);
  // to_clip() (genie_ui_renderer.cpp) emits NDC with -1 = the screen's top
  // row. SDL_GPU's NDC is Y-up with a top-left texture origin, so negate Y:
  // render-target row v=0 is then the screen's top, the orientation the
  // lighting pass's UV -> world reconstruction and the final composite both
  // assume (spec/07_rendering/DESIGN.md's "Clip-space orientation").
  // Ground-perspective flat quads carry their depth factor as clip w, so uv
  // and the other varyings interpolate perspective-correctly (spec/49 3.5);
  // everything else has w = 1.
  float w = in_normal_sign_w.z;
  gl_Position = vec4(in_position.x * w, -in_position.y * w, 0.0, w);
}
