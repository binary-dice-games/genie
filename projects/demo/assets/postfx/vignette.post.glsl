// MIT License (c) 2026 Binary Dice Games
// Built-in effect "vignette", pass "main" (spec/34_post_processing DESIGN 9).
void main() {
  vec4 c = texture(source, v_uv);
  vec2 d = (v_uv - 0.5) * vec2(mix(1.0, pp_output_size.x * pp_output_size.w, roundness), 1.0);
  float v = smoothstep(0.75 - smoothness, 0.75, length(d) * 1.4);
  pp_finish(vec4(mix(c.rgb, color, v * intensity), c.a));
}
