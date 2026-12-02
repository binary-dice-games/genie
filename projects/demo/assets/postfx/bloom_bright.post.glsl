// MIT License (c) 2026 Binary Dice Games
// Built-in effect "bloom", pass "bright" (spec/34_post_processing DESIGN 9).
void main() {
  vec4 c = texture(source, v_uv);
  float l = max(c.r, max(c.g, c.b));
  float soft = clamp(l - threshold + knee, 0.0, 2.0 * knee);
  soft = soft * soft / (4.0 * knee + 1e-4);
  float w = max(soft, l - threshold) / max(l, 1e-4);
  pp_finish(vec4(c.rgb * w, 1.0));
}
