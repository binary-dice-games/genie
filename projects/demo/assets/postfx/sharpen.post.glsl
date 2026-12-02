// MIT License (c) 2026 Binary Dice Games
// Built-in effect "sharpen", pass "main" (spec/34_post_processing DESIGN 9).
void main() {
  vec2 o = pp_source_size.zw;
  vec3 c = texture(source, v_uv).rgb;
  vec3 n = texture(source, v_uv - vec2(0.0, o.y)).rgb;
  vec3 s = texture(source, v_uv + vec2(0.0, o.y)).rgb;
  vec3 e = texture(source, v_uv + vec2(o.x, 0.0)).rgb;
  vec3 w = texture(source, v_uv - vec2(o.x, 0.0)).rgb;
  vec3 mn = min(c, min(min(n, s), min(e, w)));
  vec3 mx = max(c, max(max(n, s), max(e, w)));
  vec3 amp = sqrt(clamp(min(mn, 1.0 - mx) / max(mx, vec3(1e-4)), 0.0, 1.0));
  vec3 k = -amp * mix(0.125, 0.2, strength);
  vec3 col = (c + (n + s + e + w) * k) / (1.0 + 4.0 * k);
  pp_finish(vec4(clamp(col, 0.0, 1.0), texture(source, v_uv).a));
}
