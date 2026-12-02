// MIT License (c) 2026 Binary Dice Games
// Built-in effect "heat_haze", pass "main" (spec/34_post_processing DESIGN 9).
void main() {
  vec3 m = genie_mask(v_uv);
  float k = channel < 0.5 ? m.r : (channel < 1.5 ? m.g : m.b);
  vec2 w = genie_uv_to_world(v_uv) / max(scale, 1.0);
  vec2 o = vec2(genie_noise(w + vec2(0.0, pp_time.x * speed)),
                genie_noise(w + vec2(5.2, pp_time.x * speed * 1.3))) - 0.5;
  pp_finish(texture(source, v_uv + o * strength * k * pp_source_size.zw));
}
