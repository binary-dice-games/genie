// MIT License (c) 2026 Binary Dice Games
// Built-in effect "old_film", pass "main" (spec/34_post_processing DESIGN 9).
void main() {
  float t = floor(pp_time.x * 18.0);
  vec2 weave_off = vec2(genie_hash(vec2(t, 1.0)) - 0.5, genie_hash(vec2(t, 2.0)) - 0.5) * weave * pp_source_size.zw;
  vec3 c = texture(source, v_uv + weave_off).rgb;
  float l = genie_luma(c);
  c = mix(c, vec3(l) * vec3(1.07, 0.95, 0.78), sepia);
  float sx = genie_hash(vec2(t, 7.0));
  float scratch = smoothstep(0.0015, 0.0, abs(v_uv.x - sx)) * step(0.5, genie_hash(vec2(t, 9.0))) * scratches;
  float speck = step(1.0 - dust * 0.004, genie_hash(floor(v_uv * pp_output_size.xy / 2.0) + t));
  c = c * (1.0 - flicker * genie_hash(vec2(t, 4.0))) + scratch * 0.6 - speck * 0.5;
  vec2 d = v_uv - 0.5;
  c *= 1.0 - dot(d, d) * vignette;
  pp_finish(vec4(clamp(c, 0.0, 1.0), 1.0));
}
