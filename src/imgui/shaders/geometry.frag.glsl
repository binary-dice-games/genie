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

SAMPLER(0) uniform sampler2D tex0;
SAMPLER(1) uniform sampler2D tex1;
SAMPLER(2) uniform sampler2D tex2;
SAMPLER(3) uniform sampler2D tex3;
SAMPLER(4) uniform sampler2D tex4;
SAMPLER(5) uniform sampler2D tex5;
SAMPLER(6) uniform sampler2D tex6;
SAMPLER(7) uniform sampler2D tex7;
SAMPLER(8) uniform sampler2D tex8;
SAMPLER(9) uniform sampler2D tex9;
SAMPLER(10) uniform sampler2D tex10;
SAMPLER(11) uniform sampler2D tex11;
SAMPLER(12) uniform sampler2D tex12;
SAMPLER(13) uniform sampler2D tex13;
SAMPLER(14) uniform sampler2D tex14;
SAMPLER(15) uniform sampler2D tex15;

UNIFORM_BLOCK uniform GeometryUniforms {
  vec4 outline_colors[64];
  vec4 text_params[64];
};

// GLSL 3.30 and ES 3.00 cannot index samplers with a varying, so the slot is
// switched on. Every texture has one mip level, and derivatives are undefined
// inside the branches: sample level 0.
vec4 slot_texel(uint slot, vec2 uv) {
  switch (slot) {
    case 0u:
      return textureLod(tex0, uv, 0.0);
    case 1u:
      return textureLod(tex1, uv, 0.0);
    case 2u:
      return textureLod(tex2, uv, 0.0);
    case 3u:
      return textureLod(tex3, uv, 0.0);
    case 4u:
      return textureLod(tex4, uv, 0.0);
    case 5u:
      return textureLod(tex5, uv, 0.0);
    case 6u:
      return textureLod(tex6, uv, 0.0);
    case 7u:
      return textureLod(tex7, uv, 0.0);
    case 8u:
      return textureLod(tex8, uv, 0.0);
    case 9u:
      return textureLod(tex9, uv, 0.0);
    case 10u:
      return textureLod(tex10, uv, 0.0);
    case 11u:
      return textureLod(tex11, uv, 0.0);
    case 12u:
      return textureLod(tex12, uv, 0.0);
    case 13u:
      return textureLod(tex13, uv, 0.0);
    case 14u:
      return textureLod(tex14, uv, 0.0);
    default:
      return textureLod(tex15, uv, 0.0);
  }
}

void main() {
  vec4 texel = slot_texel(v_material & 15u, v_uv);
  // Outside the branches: derivatives are undefined in non-uniform flow.
  float width = max(fwidth(texel.a), 1e-4);
  if ((v_material & 256u) != 0u) {
    uint style = v_material >> 10u;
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
    out_albedo = vec4(rgb, alpha);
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
  vec2 normal_xy =
      (v_material & 512u) != 0u ? vec2(128.0 / 255.0) : slot_texel((v_material >> 4u) & 15u, v_uv).xy;
  normal_xy -= 0.5;
  int normal_turn = int(v_normal_turn + 0.5); // bit 0: swap, bit 1: eighth of a turn
  if (normal_turn == 1 || normal_turn == 3)
    normal_xy = normal_xy.yx;
  normal_xy *= v_normal_sign;
  if (normal_turn >= 2)
    normal_xy = vec2(normal_xy.x - normal_xy.y, normal_xy.x + normal_xy.y) * 0.70710678;
  normal_xy += 0.5;

  out_albedo = albedo;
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
