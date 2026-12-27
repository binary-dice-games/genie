// MIT License © 2026 Binary Dice Games
//
// Shadow pass -- an upright sprite hides the floor shadow behind it: written
// with the "erase" blend (dst *= 1 - src_alpha) using the sprite's coverage,
// scaled by the vertex alpha while the sprite fades
// (spec/33_2d_shadows/DESIGN.md section 3.3 step 2a).

VARYING(0) in vec2 v_caster_uv;
VARYING(1) in vec2 v_local;
VARYING(2) flat in vec4 v_rect;
VARYING(3) in vec4 v_color;

layout(location = 0) out vec4 out_color;

VARYING(4) flat in uint v_slots; // sprite (4)

#include "texture_slots.glsl"

void main() {
  out_color = vec4(0.0, 0.0, 0.0, slot_texel(v_slots & 15u, v_caster_uv).a * v_color.a);
}
