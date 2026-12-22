#version 450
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

layout(location = 0) in vec2 v_uv;
layout(location = 1) in float v_emissive;
layout(location = 2) in vec4 v_color;
layout(location = 3) in vec2 v_facing;
layout(location = 4) in vec2 v_normal_sign;
layout(location = 5) flat in float v_normal_turn;

layout(location = 0) out vec4 out_albedo;
layout(location = 1) out vec4 out_normal;
layout(location = 2) out vec4 out_facing;

layout(set = 2, binding = 0) uniform sampler2D albedo_tex;
layout(set = 2, binding = 1) uniform sampler2D normal_tex;

void main() {
  vec4 albedo = v_color * texture(albedo_tex, v_uv);
  if (albedo.a < 0.001)
    discard;

  // normal_tex is always bound -- render_viewport_deferred() substitutes a
  // shared flat-normal placeholder when an image has no normal page, so
  // this shader never branches on its presence.
  // Mirrored around the [0,1] encoding's centre for a flipped tile; x and y
  // swap first for ground turned a quarter by the view.
  vec2 normal_xy = texture(normal_tex, v_uv).xy - 0.5;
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
