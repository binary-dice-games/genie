// MIT License (c) 2026 Binary Dice Games
// Built-in effect "depth_of_field", pass "main" (spec/34_post_processing DESIGN 9).
void main() {
  float d = genie_distance(v_uv);
  float blur = clamp((abs(d - focus) - range) / max(falloff, 1e-3), 0.0, 1.0) * max_blur;
  vec4 c = texture(source, v_uv);
  if (blur < 0.25) { pp_finish(c); return; }
  vec3 sum = c.rgb;
  float n = 1.0;
  for (int i = 0; i < 16; ++i) {
    float a = float(i) * 2.39996;
    float r = sqrt((float(i) + 0.5) / 16.0) * blur;
    sum += texture(source, v_uv + vec2(cos(a), sin(a)) * r * pp_source_size.zw).rgb;
    n += 1.0;
  }
  pp_finish(vec4(sum / n, c.a));
}
