// MIT License © 2026 Binary Dice Games
//
// Deferred rendering geometry pass -- vertex shader
// (spec/07_rendering/DESIGN.md's "Geometry pass" section).
//
// Per-quad vertex data is built entirely on the CPU: world -> clip-space (NDC)
// conversion happens there (view_2d::to_clip()), and the small fields arrive
// packed (src/render/geometry_batch.cpp's pack_vertex(), 32 bytes). This
// shader unpacks them.
//
// Descriptor set/binding numbers follow SDL_GPU's resource-binding
// convention (samplers at set 2, uniform buffers at set 3, per stage).

layout(location = 0) in vec3 in_position; // clip-space (NDC) x, y; clip w
layout(location = 1) in vec2 in_uv; // 1/32768 steps, read as unorm
layout(location = 2) in vec4 in_color; // tint, times data1's scale
// height (16) | emissive (8) | albedo slot (4) | normal slot (4)
layout(location = 3) in uint in_data0;
// upright kind (3) | text | flat normal | negative x, y | turn (2) |
// text style, or 1 for pixel art (6) | tint scale (2) | upright offset (15)
layout(location = 4) in uint in_data1;
layout(location = 5) in vec4 in_haze; // the layer's: color, strength

VARYING(0) out vec2 v_uv;
VARYING(1) out float v_emissive;
VARYING(2) out vec4 v_color;
VARYING(3) out vec2 v_facing;
VARYING(4) out vec2 v_normal_sign;
VARYING(5) flat out float v_normal_turn;
// albedo slot (4) | normal slot (4) | text | flat normal | text style, or
// 1 for pixel art (6); of a sprite shader's quad only the last is used.
VARYING(6) flat out uint v_material;
VARYING(7) flat out vec4 v_haze;

void main() {
  v_uv = in_uv * (65535.0 / 32768.0);
  v_haze = in_haze;
  v_emissive = float((in_data0 >> 16u) & 255u) / 255.0;
  v_color = in_color * float(1u << ((in_data1 >> 15u) & 3u));
  // -1 for a mirrored axis of the normal map; the turn says how a turned view
  // turns it (spec/53_view_directions, spec/61_isometric_view): 1 to swap its
  // x and y first, 2 to turn it an eighth afterwards, 3 for both.
  v_normal_sign = vec2((in_data1 & 32u) != 0u ? -1.0 : 1.0, (in_data1 & 64u) != 0u ? -1.0 : 1.0);
  v_normal_turn = float((in_data1 >> 7u) & 3u);
  v_material = (in_data0 >> 24u) | (((in_data1 >> 3u) & 3u) << 8u) | (((in_data1 >> 9u) & 63u) << 10u);
  // 0, 1, 2 + (128 + dx / 2) / 255 (a card judged at its own occluder), or an
  // isometric wall's 253/255 or 252/255, a standing sprite's 251/255, or a block face's (64 + azimuth) / 255
  // (+ 64 for a slope), or 32/255 for a flat surface above the ground.
  uint kind = in_data1 & 7u;
  float upright = kind == 0u ? 0.0
      : kind == 1u           ? 1.0
      : kind == 2u           ? 2.0 + float(in_data1 >> 17u) / (128.0 * 255.0)
      : kind == 3u           ? 253.0 / 255.0
      : kind == 6u           ? 32.0 / 255.0
      : kind == 7u           ? 251.0 / 255.0
      : kind == 5u           ? (64.0 + float((in_data1 >> 17u) & 127u)) / 255.0
                             : 252.0 / 255.0;
  // Height stored in 1/16 units from -1024; written as (h + 64) / 512, so an
  // 8-bit channel covers -64..448.
  float height = float(in_data0 & 65535u) / 16.0 - 1024.0;
  v_facing = vec2((height + 64.0) / 512.0, upright);
  // to_clip() emits NDC with -1 = the screen's top row. SDL_GPU's NDC is Y-up
  // with a top-left texture origin, so negate Y: render-target row v=0 is then
  // the screen's top, the orientation the lighting pass's UV -> world
  // reconstruction and the final composite both assume
  // (spec/07_rendering/DESIGN.md's "Clip-space orientation").
  // Ground-perspective flat quads carry their depth factor as clip w, so uv
  // and the other varyings interpolate perspective-correctly (spec/49 3.5);
  // everything else has w = 1.
  float w = in_position.z;
  gl_Position = vec4(in_position.x * w, CLIP_Y(in_position.y * w), 0.0, w);
}
