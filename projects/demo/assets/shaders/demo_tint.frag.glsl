// MIT License © 2026 Binary Dice Games
//
// Demo sprite shader (docs/examples.md, "Authoring a sprite shader"): tints
// the sprite magenta by "rim_power". The shader toolchain declares the
// varyings, samplers and parameters around this body.

void main() {
  vec4 c = genie_sprite_albedo(v_uv);
  c.rgb = mix(c.rgb, vec3(1.0, 0.0, 1.0), clamp(rim_power, 0.0, 1.0));
  genie_finish(c, genie_sprite_normal(v_uv), v_emissive);
}
