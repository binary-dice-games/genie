#version 450
// MIT License © 2026 Binary Dice Games
//
// Shadow pass -- a caster's silhouette projected onto a receiving sprite's
// card, clipped by that sprite's own alpha
// (spec/33_2d_shadows/DESIGN.md section 3.3 step 2b).

layout(location = 0) in vec2 v_caster_uv;
layout(location = 1) in vec2 v_local;
layout(location = 2) flat in vec4 v_rect;
layout(location = 3) in vec4 v_color;

layout(location = 0) out vec4 out_color;

layout(set = 2, binding = 0) uniform sampler2D caster_tex;
layout(set = 2, binding = 1) uniform sampler2D receiver_tex;

void main() {
  float a = texture(caster_tex, v_caster_uv).a;
  bool inside = v_local.x >= 0.0 && v_local.x <= 1.0 && v_local.y >= 0.0 && v_local.y <= 1.0;
  vec2 ruv = mix(v_rect.xy, v_rect.zw, clamp(v_local, 0.0, 1.0));
  float r = inside ? texture(receiver_tex, ruv).a : 0.0;
  out_color = v_color * (a * r);
}
