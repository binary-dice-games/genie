// MIT License (c) 2026 Binary Dice Games
// Built-in effect "afterimage", pass "main" (spec/34_post_processing DESIGN 9).
void main() {
  vec4 c = texture(source, v_uv);
  vec3 prev = texture(feedback, v_uv).rgb * decay;
  pp_finish(vec4(max(c.rgb, prev), c.a));
}
