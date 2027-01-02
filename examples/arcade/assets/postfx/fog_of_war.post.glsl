// MIT License (c) 2026 Binary Dice Games
// Built-in effect "fog_of_war", pass "main" (spec/52_visibility DESIGN 3.8).
// The remembered look of a place: as it is lit now, or its art without light.
vec3 remembered(vec2 uv, vec3 lit) { return mix(lit, genie_albedo(uv).rgb, memory_light); }

void main() {
  vec4 c = texture(source, v_uv);
  float visible = genie_visible(v_uv);
  float explored = genie_explored(v_uv);
  if (visible > 0.999) { pp_finish(c); return; }
  if (explored <= 0.0) { // never seen: nothing to remember, so nothing to blur
    pp_finish(vec4(mix(fog_color, c.rgb, visible), mix(1.0, c.a, visible)));
    return;
  }
  vec3 memory = remembered(v_uv, c.rgb);
  if (blur > 0.0) {
    for (int i = 0; i < 12; ++i) {
      float a = float(i) * 2.39996;
      float r = sqrt((float(i) + 0.5) / 12.0) * blur;
      vec2 uv = v_uv + vec2(cos(a), sin(a)) * r * pp_source_size.zw;
      memory += remembered(uv, texture(source, uv).rgb);
    }
    memory /= 13.0;
  }
  memory = mix(vec3(genie_luma(memory)), memory, saturation);
  memory *= dim * (1.0 - age_amount * (1.0 - genie_recency(v_uv)));
  vec3 hidden = mix(fog_color, memory, explored);
  float alpha = mix(max(c.a, 1.0 - explored), c.a, visible);
  pp_finish(vec4(mix(hidden, c.rgb, visible), alpha));
}
