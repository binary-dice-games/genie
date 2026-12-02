#version 450
// MIT License © 2026 Binary Dice Games
//
// Shadow pass -- an upright sprite hides the floor shadow behind it: written
// with the "erase" blend (dst *= 1 - src_alpha) using the sprite's coverage
// (spec/33_2d_shadows/DESIGN.md section 3.3 step 2a).

layout(location = 0) in vec2 v_caster_uv;
layout(location = 1) in vec2 v_local;
layout(location = 2) flat in vec4 v_rect;
layout(location = 3) in vec4 v_color;

layout(location = 0) out vec4 out_color;

layout(set = 2, binding = 0) uniform sampler2D sprite_tex;

void main() {
  out_color = vec4(0.0, 0.0, 0.0, texture(sprite_tex, v_caster_uv).a);
}
