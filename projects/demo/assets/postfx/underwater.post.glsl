// MIT License (c) 2026 Binary Dice Games
// Built-in effect "underwater", pass "main" (spec/34_post_processing DESIGN 9).
void main() {
  vec2 w = genie_uv_to_world(v_uv);
  vec2 o = vec2(sin(w.y / 18.0 + pp_time.x * 1.7), cos(w.x / 22.0 + pp_time.x * 1.3)) * wobble;
  vec4 c = texture(source, v_uv + o * pp_source_size.zw);
  float n = genie_noise(w / 40.0 + vec2(pp_time.x * 0.3, pp_time.x * 0.2));
  float caustic = pow(1.0 - abs(n * 2.0 - 1.0), 12.0) * caustics;
  vec3 col = mix(c.rgb, c.rgb * tint, tint_strength) + caustic * tint;
  pp_finish(vec4(col, c.a));
}
