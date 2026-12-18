// MIT License (c) 2026 Binary Dice Games
// Built-in effect "desaturate", pass "main" (spec/52_visibility DESIGN 3.8).
void main() {
  vec4 c = texture(source, v_uv);
  pp_finish(vec4(mix(c.rgb, vec3(genie_luma(c.rgb)), amount), c.a));
}
