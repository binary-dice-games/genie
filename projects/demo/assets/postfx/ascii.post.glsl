// MIT License (c) 2026 Binary Dice Games
// Built-in effect "ascii", pass "main" (spec/34_post_processing DESIGN 9).
float glyph(vec2 p, float level) {
  // p in 0..1 inside the cell; 5 procedural glyphs: blank . : + #
  vec2 q = p - 0.5;
  if (level < 0.2) return 0.0;
  if (level < 0.4) return step(length(q - vec2(0.0, 0.25)), 0.1);
  if (level < 0.6) return step(length(q - vec2(0.0, 0.25)), 0.1) + step(length(q + vec2(0.0, 0.15)), 0.1);
  if (level < 0.8) return step(abs(q.x), 0.07) * step(abs(q.y), 0.35) + step(abs(q.y), 0.07) * step(abs(q.x), 0.35);
  return step(abs(fract(q.x * 3.0 + 0.5) - 0.5), 0.12) * step(abs(q.y), 0.4) +
         step(abs(fract(q.y * 3.0 + 0.5) - 0.5), 0.12) * step(abs(q.x), 0.4);
}
void main() {
  vec2 cells = pp_output_size.xy / cell_size;
  vec2 cell = floor(v_uv * cells);
  vec4 c = texture(source, (cell + 0.5) / cells);
  float g = clamp(glyph(fract(v_uv * cells), genie_luma(c.rgb)), 0.0, 1.0);
  vec3 ink = color_mode > 0.5 ? c.rgb : vec3(0.3, 1.0, 0.4);
  pp_finish(vec4(ink * g, 1.0));
}
