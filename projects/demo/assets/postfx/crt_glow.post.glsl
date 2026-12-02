// MIT License (c) 2026 Binary Dice Games
// Built-in effect "crt", pass "glow" (spec/34_post_processing DESIGN 9).
void main() {
  vec2 px = pp_source_size.zw * 2.0;
  vec3 s = vec3(0.0);
  for (int y = -2; y <= 2; ++y)
    for (int x = -2; x <= 2; ++x)
      s += texture(source, v_uv + vec2(float(x), float(y)) * px).rgb;
  pp_finish(vec4(s / 25.0, 1.0));
}
