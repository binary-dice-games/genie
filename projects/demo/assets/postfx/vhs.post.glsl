// MIT License (c) 2026 Binary Dice Games
// Built-in effect "vhs", pass "main" (spec/34_post_processing DESIGN 9).
void main() {
  float t = pp_time.x;
  float wob = (genie_noise(vec2(v_uv.y * 40.0, t * 4.0)) - 0.5) * wobble;
  float head = smoothstep(0.94, 1.0, v_uv.y) * head_switch;
  vec2 uv = v_uv + vec2((wob + head * (genie_hash(vec2(v_uv.y * 200.0, t)) - 0.5) * 8.0) * pp_source_size.z, 0.0);
  vec3 c;
  c.r = texture(source, uv + vec2(chroma_bleed * pp_source_size.z, 0.0)).r;
  c.g = texture(source, uv).g;
  c.b = texture(source, uv - vec2(chroma_bleed * pp_source_size.z, 0.0)).b;
  float band = step(0.995, genie_noise(vec2(t * 3.0, floor(v_uv.y * 60.0)))) * tracking_noise;
  c += band * genie_hash(v_uv * pp_output_size.xy + t);
  c = mix(c, texture(feedback, v_uv).rgb, smear);
  pp_finish(vec4(clamp(c, 0.0, 1.0), 1.0));
}
