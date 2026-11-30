// MIT License © 2026 Binary Dice Games
/// @file sketch_primitives.cpp
/// @brief Element -> draw primitives with the hand-drawn look
///        (spec/32_sketch_layer/DESIGN.md 5.1, 5.2).
#include "src/sketch/sketch_primitives.hpp"

#include "src/sketch/sketch_rough.hpp"

#include <algorithm>
#include <cmath>

namespace bdg::genie {

namespace {

std::uint32_t mix(std::int32_t seed, std::uint32_t salt) {
  std::uint32_t h = static_cast<std::uint32_t>(seed) * 2654435761u + salt * 40503u + 0x7f4a7c15u;
  h ^= h >> 15;
  return h;
}

struct builder {
  const sketch_style& style;
  std::vector<sketch_prim>& out;
  std::uint32_t salt = 0;

  color4 stroke_color() const {
    color4 c = style.stroke_color;
    c.a *= style.opacity;
    return c;
  }
  color4 fill_color() const {
    color4 c = style.fill_color;
    c.a *= style.opacity;
    return c;
  }

  void stroke(std::vector<vec2> pts, bool closed = false, int dash = -1) {
    if (pts.size() < 2)
      return;
    sketch_prim p;
    p.type = sketch_prim::kind::Stroke;
    p.points = std::move(pts);
    p.closed = closed;
    p.color = stroke_color();
    p.width = style.stroke_width;
    p.dash = dash >= 0 ? dash : style.stroke_style;
    out.push_back(std::move(p));
  }

  void rough_outline(const std::vector<vec2>& pts, bool closed) {
    if (style.roughness == 0) {
      stroke(pts, closed);
      return;
    }
    for (auto& s : rough_polyline(pts, closed, style.roughness, mix(style.seed, salt++)))
      stroke(std::move(s));
  }

  void fill_triangles(std::vector<vec2> tris) {
    if (tris.empty())
      return;
    sketch_prim p;
    p.type = sketch_prim::kind::Fill;
    p.points = std::move(tris);
    p.color = fill_color();
    out.push_back(std::move(p));
  }

  /// Fills the union (even-odd) of @p rings according to the fill style.
  /// @param solid_tris Precomputed triangles for the Solid style.
  void fill_rings(const std::vector<std::vector<vec2>>& rings, std::vector<vec2> solid_tris) {
    if (style.fill_color.a <= 0.0f || style.fill_style == 0)
      return;
    if (style.fill_style == 1) {
      fill_triangles(std::move(solid_tris));
      return;
    }
    float gap = std::max(5.0f, style.stroke_width * 4.0f);
    auto emit = [&](float angle) {
      sketch_prim proto;
      for (auto& [a, b] : hachure_lines(rings, angle, gap)) {
        sketch_prim p;
        p.type = sketch_prim::kind::Stroke;
        p.points = rough_line(a, b, style.roughness, mix(style.seed, salt++));
        p.color = fill_color();
        p.width = std::max(1.0f, style.stroke_width * 0.6f);
        out.push_back(std::move(p));
      }
    };
    emit(-0.7155849933f); // -41 degrees
    if (style.fill_style == 3)
      emit(-0.7155849933f + 1.57079632679f);
  }
};

std::vector<vec2> arrow_head(vec2 tip, vec2 from, float width) {
  vec2 d = tip - from;
  float len = d.length();
  if (len < 1e-4f)
    return {};
  vec2 dir = d / len;
  float head = std::min(len * 0.5f, 12.0f + width * 2.0f);
  const float a = 0.4886921906f; // 28 degrees
  auto rot = [&](vec2 v, float ang) {
    return vec2{v.x * std::cos(ang) - v.y * std::sin(ang), v.x * std::sin(ang) + v.y * std::cos(ang)};
  };
  vec2 l = tip - rot(dir, a) * head;
  vec2 r = tip - rot(dir, -a) * head;
  return {l, tip, r};
}

} // namespace

void build_sketch_primitives(const sketch_shape& shape, const sketch_style& style, std::vector<sketch_prim>& out) {
  builder b{style, out};
  switch (shape.kind) {
  case sketch_kind::Rectangle: {
    auto rings = shape_world_rings(shape);
    if (rings.empty())
      break;
    b.fill_rings(rings, triangulate(rings[0]));
    b.rough_outline(rings[0], true);
    break;
  }
  case sketch_kind::Ellipse: {
    auto rings = shape_world_rings(shape);
    if (rings.empty())
      break;
    b.fill_rings(rings, triangulate(rings[0]));
    // A rough ellipse is two slightly different loops overlapping at the ends.
    if (style.roughness == 0) {
      b.stroke(rings[0], true);
    } else {
      for (int pass = 0; pass < 2; ++pass) {
        std::vector<vec2> ring = rings[0];
        float amp = rough_amplitude(style.roughness) * 1.2f;
        std::uint32_t h = mix(style.seed, 100u + pass);
        for (std::size_t i = 0; i < ring.size(); ++i) {
          h = h * 1664525u + 1013904223u;
          float j = (static_cast<float>(h >> 8) / 16777216.0f - 0.5f) * 2.0f * amp;
          vec2 c = shape_center(shape);
          vec2 dir = ring[i] - c;
          float len = dir.length();
          if (len > 1e-4f)
            ring[i] += dir / len * j;
        }
        ring.push_back(ring.front());
        b.stroke(std::move(ring));
      }
    }
    break;
  }
  case sketch_kind::Polygon:
  case sketch_kind::Freehand:
  case sketch_kind::Line:
  case sketch_kind::Arrow: {
    auto rings = shape_world_rings(shape);
    if (rings.empty())
      break;
    bool area = is_area(shape);
    if (shape.kind == sketch_kind::Freehand) {
      auto smooth = chaikin(rings[0], area, 2);
      if (area)
        b.fill_rings({smooth}, triangulate(smooth));
      b.stroke(std::move(smooth), area);
    } else if (area) {
      b.fill_rings(rings, triangulate(rings[0]));
      b.rough_outline(rings[0], true);
    } else {
      b.rough_outline(rings[0], false);
      if (shape.kind == sketch_kind::Arrow && rings[0].size() >= 2) {
        const auto& p = rings[0];
        b.stroke(arrow_head(p.back(), p[p.size() - 2], style.stroke_width), false, 0);
      }
    }
    break;
  }
  case sketch_kind::CellShape: {
    auto rings = shape_world_rings(shape);
    if (rings.empty())
      break;
    if (style.rounded_corners)
      for (auto& ring : rings)
        ring = chaikin(ring, true, 2);
    // Solid fill from merged row runs (sharp) or scanline bands over the
    // smoothed outline (rounded), so the fill follows the drawn edge.
    std::vector<vec2> tris;
    if (style.fill_style == 1 && style.fill_color.a > 0.0f && style.rounded_corners) {
      tris = scanline_fill(rings, std::max(0.5f, shape.cell_size / 8.0f));
    } else if (style.fill_style == 1 && style.fill_color.a > 0.0f) {
      for (const auto& run : shape.cells.runs()) {
        vec2 lo = shape.origin + vec2{static_cast<float>(run.x0), static_cast<float>(run.y)} * shape.cell_size;
        vec2 hi = shape.origin + vec2{static_cast<float>(run.x1 + 1), static_cast<float>(run.y + 1)} * shape.cell_size;
        tris.insert(tris.end(), {lo, {hi.x, lo.y}, hi, lo, hi, {lo.x, hi.y}});
      }
    }
    b.fill_rings(rings, std::move(tris));
    for (auto& ring : rings)
      b.rough_outline(ring, true);
    break;
  }
  case sketch_kind::Text: {
    sketch_prim p;
    p.type = sketch_prim::kind::Text;
    p.points = {shape.origin};
    p.color = b.stroke_color();
    p.text = style.text;
    p.font_size = style.font_size;
    p.angle = shape.angle;
    out.push_back(std::move(p));
    break;
  }
  case sketch_kind::Symbol: {
    // Placeholder box with a question mark until an SVG is available.
    auto rings = shape_world_rings(shape);
    if (rings.empty())
      break;
    sketch_style dashed = style;
    dashed.stroke_style = 1;
    builder pb{dashed, out};
    pb.stroke(rings[0], true);
    if (style.symbol_missing) {
      sketch_prim p;
      p.type = sketch_prim::kind::Text;
      p.points = {shape_center(shape)};
      p.color = pb.stroke_color();
      p.text = "?";
      p.centered = true;
      p.font_size = std::max(8.0f, std::min(shape.size.x, shape.size.y) * 0.6f);
      p.angle = shape.angle;
      out.push_back(std::move(p));
    }
    break;
  }
  }
}

} // namespace bdg::genie
