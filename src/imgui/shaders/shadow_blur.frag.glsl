#version 450
// MIT License © 2026 Binary Dice Games
//
// Shadow pass -- separable 9-tap blur of the shadow mask, one radius per light
// channel (spec/33_2d_shadows/DESIGN.md section 3.5). Run once horizontally and
// once vertically; the uniform block mirrors gpu_blur_uniforms in
// genie_ui_renderer.cpp.

layout(location = 0) in vec2 v_uv;
layout(location = 0) out vec4 out_color;

layout(set = 2, binding = 0) uniform sampler2D mask_tex;

layout(set = 3, binding = 0) uniform ShaderUniforms {
  vec4 step_uv; // xy = uv step of one mask pixel along the blur axis
  vec4 radius_px; // per channel (rgba): blur half-width in mask pixels
} u;

void main() {
  vec4 sum = vec4(0.0);
  float wsum = 0.0;
  for (int k = -4; k <= 4; ++k) {
    float fk = float(k);
    float w = exp(-0.125 * fk * fk);
    wsum += w;
    vec4 r = u.radius_px * 0.25 * fk;
    sum.r += w * texture(mask_tex, v_uv + u.step_uv.xy * r.r).r;
    sum.g += w * texture(mask_tex, v_uv + u.step_uv.xy * r.g).g;
    sum.b += w * texture(mask_tex, v_uv + u.step_uv.xy * r.b).b;
    sum.a += w * texture(mask_tex, v_uv + u.step_uv.xy * r.a).a;
  }
  out_color = sum / wsum;
}
