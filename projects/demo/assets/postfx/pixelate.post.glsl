// MIT License (c) 2026 Binary Dice Games
// Built-in effect "pixelate", pass "main" (spec/34_post_processing DESIGN 9).
void main() {
  vec2 uv;
  if (world_units > 0.5) {
    vec2 w = genie_uv_to_world(v_uv);
    w = (floor(w / block) + 0.5) * block;
    uv = genie_world_to_uv(w);
  } else {
    vec2 px = (floor(v_uv * pp_source_size.xy / block) + 0.5) * block;
    uv = px * pp_source_size.zw;
  }
  pp_finish(texture(source, uv));
}
