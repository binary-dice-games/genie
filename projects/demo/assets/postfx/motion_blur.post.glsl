// MIT License (c) 2026 Binary Dice Games
// Built-in effect "motion_blur", pass "main" (spec/34_post_processing DESIGN 9).
void main() {
  vec2 v = genie_velocity(v_uv) * strength;
  vec4 c = texture(source, v_uv);
  if (dot(v, v) < 0.25) { pp_finish(c); return; }
  vec3 sum = vec3(0.0);
  int n = int(samples);
  for (int i = 0; i < 32; ++i) {
    if (i >= n) break;
    float t = float(i) / max(float(n - 1), 1.0) - 0.5;
    sum += texture(source, v_uv - v * t * pp_source_size.zw).rgb;
  }
  pp_finish(vec4(sum / float(max(n, 1)), c.a));
}
