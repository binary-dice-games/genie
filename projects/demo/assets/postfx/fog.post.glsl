// MIT License (c) 2026 Binary Dice Games
// Built-in effect "fog", pass "main" (spec/34_post_processing DESIGN 9).
void main() {
  vec4 c = texture(source, v_uv);
  float d = genie_distance(v_uv);
  float f = smoothstep(start, 1.0, d) * density;
  f += (1.0 - v_uv.y) * height_fog;
  vec2 w = genie_uv_to_world(v_uv) / max(noise_scale, 1.0) + vec2(pp_time.x * drift, 0.0);
  f *= mix(1.0, genie_noise(w) * 0.6 + 0.7, noise);
  pp_finish(vec4(mix(c.rgb, color, clamp(f, 0.0, 1.0)), c.a));
}
