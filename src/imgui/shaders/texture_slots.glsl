// MIT License © 2026 Binary Dice Games
//
// The texture table of a batched draw (spec/66 REN-2, LGT-2): 16 textures,
// and each quad names the slots it samples. compose_shader.cmake pastes this
// where a shader body says #include "texture_slots.glsl".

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

// GLSL 3.30 and ES 3.00 cannot index samplers with a varying, so the slot is
// switched on. Derivatives are undefined inside the branches.

// The full-size image, through the bound sampler.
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

#ifdef TEXTURE_FILTERS
vec4 slot_texel_lod(uint slot, vec2 uv, float level) {
  switch (slot) {
    case 0u:
      return textureLod(tex0, uv, level);
    case 1u:
      return textureLod(tex1, uv, level);
    case 2u:
      return textureLod(tex2, uv, level);
    case 3u:
      return textureLod(tex3, uv, level);
    case 4u:
      return textureLod(tex4, uv, level);
    case 5u:
      return textureLod(tex5, uv, level);
    case 6u:
      return textureLod(tex6, uv, level);
    case 7u:
      return textureLod(tex7, uv, level);
    case 8u:
      return textureLod(tex8, uv, level);
    case 9u:
      return textureLod(tex9, uv, level);
    case 10u:
      return textureLod(tex10, uv, level);
    case 11u:
      return textureLod(tex11, uv, level);
    case 12u:
      return textureLod(tex12, uv, level);
    case 13u:
      return textureLod(tex13, uv, level);
    case 14u:
      return textureLod(tex14, uv, level);
    default:
      return textureLod(tex15, uv, level);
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

// Where a pixel reads a texture: `count` places from `uv` on, `axis` apart.
struct texel_places {
  vec2 uv;
  vec2 axis;
  float level;
  float count;
};

// What texture_filter says (src/math/texture_filter.hpp): 0 linear, 1 nearest,
// 2 pixel art. The bound sampler is linear, with mipmaps if a quad needs them,
// or nearest if all quads of the texture are (geometry_list::samplers). dx and dy
// are the derivatives of uv; max_level is the smallest mipmap in which the
// atlas keeps its images apart (spec/73_texture_filtering). Worked out once
// for all of a quad's textures, and outside the switch over the slots, whose
// branches software renderers all run. sprite_shader_prelude.cpp has the same
// code for sprite shaders.
texel_places places_to_read(vec2 uv, vec2 dx, vec2 dy, vec2 texels, uint filtering, float max_level) {
  vec2 at = uv * texels;
  if (filtering == 1u) // at a texel's centre linear filtering reads that texel alone
    return texel_places((floor(at) + 0.5) / texels, vec2(0.0), 0.0, 1.0);
  dx *= texels; // texels per screen pixel
  dy *= texels;
  if (filtering == 2u) {
    // Within half a screen pixel of a texel's edge, blend across it; anywhere
    // else read the texel's centre. A pixel wider than a texel: plain linear.
    vec2 edge = floor(at + 0.5);
    vec2 width = clamp(sqrt(dx * dx + dy * dy), vec2(0.0001), vec2(1.0));
    uv = (edge + clamp((at - edge) / width, vec2(-0.5), vec2(0.5))) / texels;
  }
  // A pixel's footprint is a stretched ellipse on tilted ground: read up to
  // four places along it, from the mipmap as wide as what is left. Done here,
  // not by the sampler's anisotropy, so that neither leaves the image's padding.
  float along = dot(dx, dx), across = dot(dy, dy);
  vec2 axis = along > across ? dx : dy;
  float major = sqrt(max(along, across));
  if (major <= 1.0 || max_level < 0.5)
    return texel_places(uv, vec2(0.0), 0.0, 1.0);
  float minor = max(abs(dx.x * dy.y - dx.y * dy.x) / major, 1.0);
  float count = clamp(ceil(major / minor - 0.01), 1.0, 4.0);
  float level = clamp(log2(max(major / count, minor)), 0.0, max_level);
  axis *= min(1.0, exp2(max_level) / major) / (texels * count);
  return texel_places(uv - axis * (0.5 * (count - 1.0)), axis, level, count);
}

vec4 slot_filtered(uint slot, texel_places places) {
  vec4 sum = slot_texel_lod(slot, places.uv, places.level);
  if (places.count < 1.5)
    return sum;
  for (float i = 1.0; i < places.count; i += 1.0)
    sum += slot_texel_lod(slot, places.uv + places.axis * i, places.level);
  return sum / places.count;
}
#endif
