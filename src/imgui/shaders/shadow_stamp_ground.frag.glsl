#version 450
// MIT License © 2026 Binary Dice Games
//
// Shadow pass -- a caster's silhouette projected onto the floor. Written with
// "max" blending into the light's mask channel
// (spec/33_2d_shadows/DESIGN.md section 3.3 step 1).

layout(location = 0) in vec2 v_caster_uv;
layout(location = 1) in vec2 v_local;
layout(location = 2) flat in vec4 v_rect;
layout(location = 3) in vec4 v_color;

layout(location = 0) out vec4 out_color;

layout(set = 2, binding = 0) uniform sampler2D caster_tex;

void main() {
  float a = texture(caster_tex, v_caster_uv).a;
  out_color = v_color * a;
}
