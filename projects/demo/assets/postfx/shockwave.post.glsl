// MIT License (c) 2026 Binary Dice Games
// Built-in effect "shockwave", pass "main" (spec/34_post_processing DESIGN 9).
void main() {
  vec2 w = genie_uv_to_world(v_uv);
  vec2 d = w - center;
  float dist = length(d);
  float r = progress * max_radius;
  float ring = 1.0 - smoothstep(0.0, thickness, abs(dist - r));
  float fade = 1.0 - progress;
  vec2 dir = dist > 1e-3 ? d / dist : vec2(0.0);
  vec2 uv = v_uv - dir * ring * fade * strength * pp_source_size.zw;
  pp_finish(texture(source, uv));
}
