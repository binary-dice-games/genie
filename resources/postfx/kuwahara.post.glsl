// MIT License (c) 2026 Binary Dice Games
// Built-in effect "kuwahara", pass "main" (spec/34_post_processing DESIGN 9).
void main() {
  vec2 o = pp_source_size.zw;
  int r = int(radius);
  vec3 mean[4];
  vec3 var[4];
  for (int k = 0; k < 4; ++k) { mean[k] = vec3(0.0); var[k] = vec3(0.0); }
  float n = float((r + 1) * (r + 1));
  for (int j = 0; j <= 6; ++j) {
    if (j > r) break;
    for (int i = 0; i <= 6; ++i) {
      if (i > r) break;
      vec3 a = texture(source, v_uv + vec2(-float(i), -float(j)) * o).rgb;
      vec3 b = texture(source, v_uv + vec2(float(i), -float(j)) * o).rgb;
      vec3 c = texture(source, v_uv + vec2(float(i), float(j)) * o).rgb;
      vec3 d = texture(source, v_uv + vec2(-float(i), float(j)) * o).rgb;
      mean[0] += a; var[0] += a * a;
      mean[1] += b; var[1] += b * b;
      mean[2] += c; var[2] += c * c;
      mean[3] += d; var[3] += d * d;
    }
  }
  float best = 1e9;
  vec3 col = texture(source, v_uv).rgb;
  for (int k = 0; k < 4; ++k) {
    vec3 m = mean[k] / n;
    vec3 v = abs(var[k] / n - m * m);
    float s = v.r + v.g + v.b;
    if (s < best) { best = s; col = m; }
  }
  pp_finish(vec4(col, texture(source, v_uv).a));
}
