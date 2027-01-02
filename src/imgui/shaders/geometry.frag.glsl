// MIT License © 2026 Binary Dice Games
//
// Deferred rendering geometry pass -- fragment shader
// (spec/07_rendering/DESIGN.md's "Geometry pass" section).
//
// Writes the three G-buffer targets, blended over what is already there
// (spec/28_unified_deferred_rendering/DESIGN.md sections 3.2-3.3):
//   albedo = (albedo.rgb, coverage)
//   normal = (normal.x, normal.y as stored in the [0,1] normal map, emissive,
//             coverage)
//   facing = (height above the sprite base: coarse, upright, height: remainder,
//             coverage)
// There is no depth output: quads are submitted in sort order and later
// ones cover earlier ones.
//
// Descriptor set/binding numbers follow SDL_GPU's resource-binding
// convention (samplers at set 2, uniform buffers at set 3, per stage).
//
// One draw holds up to 16 textures: each quad names its albedo and normal
// slots (spec/66 REN-2). A glyph quad of a text_component takes the text
// branch (spec/34_post_processing/DESIGN.md section 3.8), with its outline in
// the style table.

VARYING(0) in vec2 v_uv;
VARYING(1) in float v_emissive;
VARYING(2) in vec4 v_color;
VARYING(3) in vec2 v_facing;
VARYING(4) in vec2 v_normal_sign;
VARYING(5) flat in float v_normal_turn;

layout(location = 0) out vec4 out_albedo;
layout(location = 1) out vec4 out_normal;
layout(location = 2) out vec4 out_facing;

VARYING(6) flat in uint v_material;
VARYING(7) flat in vec4 v_haze; // the layer's: mixed in before the light, which dims it too

#include "texture_slots.glsl"

// Through the bound sampler, which filters and picks the mipmap. dx and dy are
// uv's derivatives, taken outside the branches.
vec4 slot_filtered(uint slot, vec2 uv, vec2 dx, vec2 dy) {
  switch (slot) {
    case 0u:
      return textureGrad(tex0, uv, dx, dy);
    case 1u:
      return textureGrad(tex1, uv, dx, dy);
    case 2u:
      return textureGrad(tex2, uv, dx, dy);
    case 3u:
      return textureGrad(tex3, uv, dx, dy);
    case 4u:
      return textureGrad(tex4, uv, dx, dy);
    case 5u:
      return textureGrad(tex5, uv, dx, dy);
    case 6u:
      return textureGrad(tex6, uv, dx, dy);
    case 7u:
      return textureGrad(tex7, uv, dx, dy);
    case 8u:
      return textureGrad(tex8, uv, dx, dy);
    case 9u:
      return textureGrad(tex9, uv, dx, dy);
    case 10u:
      return textureGrad(tex10, uv, dx, dy);
    case 11u:
      return textureGrad(tex11, uv, dx, dy);
    case 12u:
      return textureGrad(tex12, uv, dx, dy);
    case 13u:
      return textureGrad(tex13, uv, dx, dy);
    case 14u:
      return textureGrad(tex14, uv, dx, dy);
    default:
      return textureGrad(tex15, uv, dx, dy);
  }
}

ivec2 slot_size(uint slot) {
  switch (slot) {
    case 0u:
      return textureSize(tex0, 0);
    case 1u:
      return textureSize(tex1, 0);
    case 2u:
      return textureSize(tex2, 0);
    case 3u:
      return textureSize(tex3, 0);
    case 4u:
      return textureSize(tex4, 0);
    case 5u:
      return textureSize(tex5, 0);
    case 6u:
      return textureSize(tex6, 0);
    case 7u:
      return textureSize(tex7, 0);
    case 8u:
      return textureSize(tex8, 0);
    case 9u:
      return textureSize(tex9, 0);
    case 10u:
      return textureSize(tex10, 0);
    case 11u:
      return textureSize(tex11, 0);
    case 12u:
      return textureSize(tex12, 0);
    case 13u:
      return textureSize(tex13, 0);
    case 14u:
      return textureSize(tex14, 0);
    default:
      return textureSize(tex15, 0);
  }
}

// PixelArt (spec/73_texture_filtering), for a linear sampler: the centre of
// the texel, or, within half a screen pixel of its edge, a place that blends
// across the edge. Unchanged where a pixel is wider than a texel.
// genie_filtered() in sprite_shader_prelude.cpp does the same.
vec2 pixel_art_uv(vec2 uv, vec2 dx, vec2 dy, vec2 texels) {
  vec2 at = uv * texels;
  vec2 edge = floor(at + 0.5);
  vec2 width = clamp(sqrt(dx * dx + dy * dy) * texels, vec2(0.0001), vec2(1.0));
  return (edge + clamp((at - edge) / width, vec2(-0.5), vec2(0.5))) / texels;
}

UNIFORM_BLOCK uniform GeometryUniforms {
  vec4 outline_colors[64];
  vec4 text_params[64];
};

void main() {
  bool text = (v_material & 256u) != 0u;
  uint bits = v_material >> 10u; // a glyph's style, or 1 for pixel art
  uint albedo_slot = v_material & 15u;
  vec2 dx = dFdx(v_uv), dy = dFdy(v_uv);
  vec2 uv = v_uv;
  if (!text && bits == 1u) // the pages of an atlas have one size: this does for both
    uv = pixel_art_uv(uv, dx, dy, vec2(slot_size(albedo_slot)));
  vec4 texel = slot_filtered(albedo_slot, uv, dx, dy);
  // Outside the branches: derivatives are undefined in non-uniform flow.
  float width = max(fwidth(texel.a), 1e-4);
  if (text) {
    uint style = bits;
    vec4 outline_color = outline_colors[style];
    vec4 params = text_params[style]; // x: 1 = SDF glyphs (else coverage), y: outline width (0..0.5)
    float fill;
    float outer;
    if (params.x > 0.5) {
      // Signed distance: 0.5 is the edge; fwidth() keeps it one pixel wide
      // at any zoom.
      float dist = texel.a - 0.5;
      fill = smoothstep(-width, width, dist);
      outer = params.y > 0.0 ? smoothstep(-width, width, dist + params.y) : fill;
    } else {
      fill = texel.a;
      outer = fill;
    }
    float a_fill = v_color.a * fill;
    float a_outline = outline_color.a * max(outer - fill, 0.0);
    float alpha = a_fill + a_outline * (1.0 - a_fill);
    if (alpha < 0.001)
      discard;
    vec3 rgb = (v_color.rgb * a_fill + outline_color.rgb * a_outline * (1.0 - a_fill)) / alpha;
    out_albedo = vec4(mix(rgb, v_haze.rgb, v_haze.a), alpha);
    out_normal = vec4(0.5, 0.5, v_emissive, alpha);
    out_facing = vec4(0.0, 0.0, 0.0, alpha); // text is lit from every side
    return;
  }
  vec4 albedo = v_color * texel;
  if (albedo.a < 0.001)
    discard;

  // normal_tex is always bound -- render_viewport_deferred() substitutes a
  // shared flat-normal placeholder when an image has no normal page, so
  // this shader never branches on its presence.
  // Mirrored around the [0,1] encoding's centre for a flipped tile; x and y
  // swap first for ground turned a quarter by the view.
  vec4 normal = slot_filtered((v_material >> 4u) & 15u, uv, dx, dy);
  vec2 normal_xy = (v_material & 512u) != 0u ? vec2(128.0 / 255.0) : normal.xy;
  normal_xy -= 0.5;
  int normal_turn = int(v_normal_turn + 0.5); // bit 0: swap, bit 1: eighth of a turn
  if (normal_turn == 1 || normal_turn == 3)
    normal_xy = normal_xy.yx;
  normal_xy *= v_normal_sign;
  if (normal_turn >= 2)
    normal_xy = vec2(normal_xy.x - normal_xy.y, normal_xy.x + normal_xy.y) * 0.70710678;
  normal_xy += 0.5;

  out_albedo = vec4(mix(albedo.rgb, v_haze.rgb, v_haze.a), albedo.a);
  // Emissive in B, so alpha can carry coverage for the blend; the lighting
  // pass rebuilds normal z.
  out_normal = vec4(normal_xy, v_emissive, albedo.a);
  // The height is split over R (coarse) and B (the remainder) so the 8-bit
  // target keeps ~16 bits: one channel alone steps every ~2 world units and
  // the lighting pass shows the steps as horizontal bands near lights.
  float height_scaled = clamp(v_facing.x, 0.0, 1.0) * 255.0;
  float height_coarse = floor(height_scaled);
  // v_facing.y above 1.5: a card judged at its own occluder, carrying the
  // column offset (+2) where the fine height goes (see the lighting shader).
  out_facing = v_facing.y > 1.5
      ? vec4(floor(height_scaled + 0.5) / 255.0, 254.0 / 255.0, v_facing.y - 2.0, albedo.a)
      : vec4(height_coarse / 255.0, v_facing.y, height_scaled - height_coarse, albedo.a);
}
