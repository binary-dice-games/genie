// MIT License (c) 2026 Binary Dice Games
// Built-in effect "hit_flash", pass "main" (spec/34_post_processing DESIGN 9).
void main() {
  vec4 c = texture(source, v_uv);
  vec2 d = v_uv - 0.5;
  float e = mix(1.0, smoothstep(0.15, 0.7, length(d)), edge);
  pp_finish(vec4(mix(c.rgb, color, clamp(amount * e, 0.0, 1.0)), c.a));
}
