#version 450
// MIT License © 2026 Binary Dice Games
//
// The font shader (spec/34_post_processing/DESIGN.md section 3.8): a
// text_component's glyph quads in the geometry pass, writing the G-buffer
// contract (albedo = rgb + coverage; normal = flat, emissive, coverage) so
// text sorts, blends, lights and post-processes like sprites. Same vertex
// shader as the geometry pass. GL port: post_builtin_shaders.hpp
// (kTextFragSrc).

layout(location = 0) in vec2 v_uv;
layout(location = 1) in float v_emissive;
layout(location = 2) in vec4 v_color;

layout(location = 0) out vec4 out_albedo;
layout(location = 1) out vec4 out_normal;
layout(location = 2) out vec4 out_facing; // text is lit from every side

layout(set = 2, binding = 0) uniform sampler2D glyph_tex;

layout(set = 3, binding = 0, std140) uniform TextUniforms {
  vec4 outline_color;
  vec4 params; // x: 1 = SDF glyphs (else coverage), y: outline width in SDF units (0..0.5)
};

void main() {
  float sample_a = texture(glyph_tex, v_uv).a;
  float fill;
  float outer;
  if (params.x > 0.5) {
    // Signed distance: 0.5 is the edge; fwidth() keeps it one pixel wide
    // at any zoom.
    float dist = sample_a - 0.5;
    float w = max(fwidth(dist), 1e-4);
    fill = smoothstep(-w, w, dist);
    outer = params.y > 0.0 ? smoothstep(-w, w, dist + params.y) : fill;
  } else {
    fill = sample_a;
    outer = fill;
  }
  float a_fill = v_color.a * fill;
  float a_outline = outline_color.a * max(outer - fill, 0.0);
  float alpha = a_fill + a_outline * (1.0 - a_fill);
  if (alpha < 0.001)
    discard;
  vec3 rgb = (v_color.rgb * a_fill + outline_color.rgb * a_outline * (1.0 - a_fill)) / alpha;
  out_albedo = vec4(rgb, alpha);
  out_normal = vec4(0.5, 0.5, v_emissive, alpha);
  out_facing = vec4(0.0, 0.0, 0.0, alpha);
}
