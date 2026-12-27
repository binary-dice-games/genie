// MIT License © 2026 Binary Dice Games
//
// Shadow pass -- a caster's silhouette projected onto a receiving sprite's
// card, clipped by that sprite's own alpha
// (spec/33_2d_shadows/DESIGN.md section 3.3 step 2b).

VARYING(0) in vec2 v_caster_uv;
VARYING(1) in vec2 v_local;
VARYING(2) flat in vec4 v_rect;
VARYING(3) in vec4 v_color;

layout(location = 0) out vec4 out_color;

VARYING(4) flat in uint v_slots; // caster (4) | receiver (4)

#include "texture_slots.glsl"

void main() {
  float a = slot_texel(v_slots & 15u, v_caster_uv).a;
  bool inside = v_local.x >= 0.0 && v_local.x <= 1.0 && v_local.y >= 0.0 && v_local.y <= 1.0;
  vec2 ruv = mix(v_rect.xy, v_rect.zw, clamp(v_local, 0.0, 1.0));
  float r = inside ? slot_texel(v_slots >> 4u, ruv).a : 0.0;
  out_color = v_color * (a * r);
}
