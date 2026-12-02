// MIT License (c) 2026 Binary Dice Games
// Built-in effect "letterbox", pass "main" (spec/34_post_processing DESIGN 9).
void main() {
  vec4 c = texture(source, v_uv);
  float bar = amount * 0.5;
  float k = step(v_uv.y, bar) + step(1.0 - bar, v_uv.y);
  pp_finish(vec4(mix(c.rgb, color, clamp(k, 0.0, 1.0)), mix(c.a, 1.0, clamp(k, 0.0, 1.0))));
}
