// MIT License (c) 2026 Binary Dice Games
// Built-in effect "palette", pass "main" (spec/34_post_processing DESIGN 9).
float bayer4(vec2 p) {
  int x = int(mod(p.x, 4.0));
  int y = int(mod(p.y, 4.0));
  int i = x + y * 4;
  float m[16] = float[16](0.0, 8.0, 2.0, 10.0, 12.0, 4.0, 14.0, 6.0, 3.0, 11.0, 1.0, 9.0, 15.0, 7.0, 13.0, 5.0);
  return m[i] / 16.0 - 0.5;
}
void main() {
  vec4 src = texture(source, v_uv);
  vec3 c = src.rgb + bayer4(v_uv * pp_output_size.xy) * dither / max(colors - 1.0, 1.0);
  int n = int(colors);
  vec3 best = vec3(0.0);
  float best_d = 1e9;
  for (int i = 0; i < 64; ++i) {
    if (i >= n) break;
    vec3 p = texture(palette, vec2((float(i) + 0.5) / colors, 0.5)).rgb;
    vec3 diff = c - p;
    float d = dot(diff, diff);
    if (d < best_d) { best_d = d; best = p; }
  }
  pp_finish(vec4(best, src.a));
}
