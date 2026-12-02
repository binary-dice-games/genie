// MIT License (c) 2026 Binary Dice Games
// Built-in effect "bloom", pass "main" (spec/34_post_processing DESIGN 9).
void main() {
  vec4 c = texture(source, v_uv);
  vec3 glow = texture(pass_bright, v_uv).rgb * 0.3 + texture(pass_down1, v_uv).rgb * 0.4 +
              texture(pass_down2, v_uv).rgb * 0.6;
  pp_finish(vec4(c.rgb + glow * tint * intensity, c.a));
}
