// MIT License (c) 2026 Binary Dice Games
// Built-in effect "glitch", pass "main" (spec/34_post_processing DESIGN 9).
void main() {
  float t = floor(pp_time.x * rate);
  vec2 block = floor(v_uv * vec2(blocks, blocks * 0.5));
  float h = genie_hash(block + t);
  float on = step(1.0 - intensity * 0.5, h);
  vec2 uv = v_uv + vec2((genie_hash(block.yy + t) - 0.5) * 0.2 * on, 0.0);
  float tear = step(1.0 - intensity * 0.05, genie_hash(vec2(floor(v_uv.y * 120.0), t)));
  uv.x += tear * 0.05;
  float split = intensity * 6.0 * pp_source_size.z;
  vec3 c = vec3(texture(source, uv + vec2(split, 0.0)).r, texture(source, uv).g, texture(source, uv - vec2(split, 0.0)).b);
  pp_finish(vec4(c, 1.0));
}
