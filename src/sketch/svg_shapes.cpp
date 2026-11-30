// MIT License © 2026 Binary Dice Games
/// @file svg_shapes.cpp
/// @brief SVG parsing/flattening via nanosvg (spec/32_sketch_layer/DESIGN.md 5.3).
#include "src/sketch/svg_shapes.hpp"

#include "src/sketch/sketch_rough.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

#define NANOSVG_IMPLEMENTATION
#define NANOSVG_ALL_COLOR_KEYWORDS
#include "nanosvg.h"

namespace bdg::genie {

namespace {

color4 from_abgr(unsigned int c) {
  return {(c & 0xffu) / 255.0f, ((c >> 8) & 0xffu) / 255.0f, ((c >> 16) & 0xffu) / 255.0f,
      ((c >> 24) & 0xffu) / 255.0f};
}

void flatten_cubic(std::vector<vec2>& out, const float* p, int depth = 0) {
  // Flatness test on the control polygon; subdivide otherwise.
  auto dist = [](float px, float py, float ax, float ay, float bx, float by) {
    float dx = bx - ax;
    float dy = by - ay;
    float len = std::sqrt(dx * dx + dy * dy);
    if (len < 1e-6f)
      return std::sqrt((px - ax) * (px - ax) + (py - ay) * (py - ay));
    return std::fabs((px - ax) * dy - (py - ay) * dx) / len;
  };
  float d = std::max(dist(p[2], p[3], p[0], p[1], p[6], p[7]), dist(p[4], p[5], p[0], p[1], p[6], p[7]));
  if (d < 0.15f || depth >= 8) {
    out.push_back({p[6], p[7]});
    return;
  }
  float x01 = (p[0] + p[2]) * 0.5f, y01 = (p[1] + p[3]) * 0.5f;
  float x12 = (p[2] + p[4]) * 0.5f, y12 = (p[3] + p[5]) * 0.5f;
  float x23 = (p[4] + p[6]) * 0.5f, y23 = (p[5] + p[7]) * 0.5f;
  float x012 = (x01 + x12) * 0.5f, y012 = (y01 + y12) * 0.5f;
  float x123 = (x12 + x23) * 0.5f, y123 = (y12 + y23) * 0.5f;
  float xm = (x012 + x123) * 0.5f, ym = (y012 + y123) * 0.5f;
  const float a[8] = {p[0], p[1], x01, y01, x012, y012, xm, ym};
  const float b[8] = {xm, ym, x123, y123, x23, y23, p[6], p[7]};
  flatten_cubic(out, a, depth + 1);
  flatten_cubic(out, b, depth + 1);
}

void warn_if_present(std::string_view data, const char* tag, const char* what, std::vector<std::string>& w) {
  if (data.find(tag) != std::string_view::npos)
    w.push_back(std::string(what) + " is not supported and was ignored");
}

} // namespace

bool parse_svg(std::string_view data, svg_document& out, std::string* error) {
  auto fail = [&](const char* msg) {
    if (error)
      *error = msg;
    return false;
  };
  if (data.size() > svg_limits::kMaxBytes)
    return fail("SVG file exceeds the 256 KiB limit");
  std::vector<char> buf(data.begin(), data.end());
  buf.push_back('\0'); // nanosvg parses in place and needs a terminator
  NSVGimage* img = nsvgParse(buf.data(), "px", 96.0f);
  if (!img)
    return fail("not a valid SVG");
  out = svg_document{};
  out.width = img->width;
  out.height = img->height;
  std::size_t segments = 0;
  for (NSVGshape* s = img->shapes; s; s = s->next) {
    if (!(s->flags & NSVG_FLAGS_VISIBLE))
      continue;
    svg_shape shape;
    shape.opacity = s->opacity;
    if (s->fill.type == NSVG_PAINT_COLOR) {
      shape.has_fill = true;
      shape.fill = from_abgr(s->fill.color);
    } else if (s->fill.type == NSVG_PAINT_LINEAR_GRADIENT || s->fill.type == NSVG_PAINT_RADIAL_GRADIENT) {
      shape.has_fill = true;
      shape.fill = from_abgr(s->fill.gradient->stops[0].color);
    }
    if (s->stroke.type == NSVG_PAINT_COLOR) {
      shape.has_stroke = true;
      shape.stroke = from_abgr(s->stroke.color);
      shape.stroke_width = s->strokeWidth;
    }
    for (NSVGpath* p = s->paths; p; p = p->next) {
      svg_path path;
      path.closed = p->closed != 0;
      if (p->npts < 1)
        continue;
      path.points.push_back({p->pts[0], p->pts[1]});
      for (int i = 0; i + 3 < p->npts; i += 3) {
        flatten_cubic(path.points, &p->pts[i * 2]);
        if (++segments > svg_limits::kMaxSegments) {
          nsvgDelete(img);
          return fail("SVG has more than 2000 path segments");
        }
      }
      if (path.closed && path.points.size() > 1 && (path.points.front() - path.points.back()).length() < 1e-4f)
        path.points.pop_back();
      shape.paths.push_back(std::move(path));
    }
    if (!shape.paths.empty() && (shape.has_fill || shape.has_stroke))
      out.shapes.push_back(std::move(shape));
  }
  nsvgDelete(img);
  if (out.width <= 0.0f || out.height <= 0.0f)
    return fail("SVG has no size (add a viewBox)");
  warn_if_present(data, "<filter", "filters", out.warnings);
  warn_if_present(data, "<mask", "masks", out.warnings);
  warn_if_present(data, "<clipPath", "clip paths", out.warnings);
  warn_if_present(data, "<image", "embedded images", out.warnings);
  warn_if_present(data, "<text", "text", out.warnings);
  return true;
}

void build_svg_primitives(const svg_document& doc, const svg_placement& place, std::vector<sketch_prim>& out) {
  if (doc.width <= 0.0f || doc.height <= 0.0f)
    return;
  const float sx = place.size.x / doc.width;
  const float sy = place.size.y / doc.height;
  const float c = std::cos(place.angle);
  const float s = std::sin(place.angle);
  auto xform = [&](vec2 p) {
    vec2 l{p.x * sx, p.y * sy};
    return place.origin + vec2{l.x * c - l.y * s, l.x * s + l.y * c};
  };
  const bool tinted = place.tint.a > 0.0f;
  std::uint32_t salt = 0;
  for (const auto& shape : doc.shapes) {
    for (const auto& path : shape.paths) {
      std::vector<vec2> pts;
      pts.reserve(path.points.size());
      for (const auto& p : path.points)
        pts.push_back(xform(p));
      if (shape.has_fill && path.closed && pts.size() >= 3) {
        sketch_prim f;
        f.type = sketch_prim::kind::Fill;
        f.points = triangulate(pts);
        color4 col = tinted ? color4{place.tint.r, place.tint.g, place.tint.b, shape.fill.a} : shape.fill;
        col.a *= shape.opacity * place.opacity;
        f.color = col;
        if (!f.points.empty() && col.a > 0.0f)
          out.push_back(std::move(f));
      }
      if (shape.has_stroke && pts.size() >= 2) {
        color4 col = tinted ? color4{place.tint.r, place.tint.g, place.tint.b, shape.stroke.a} : shape.stroke;
        col.a *= shape.opacity * place.opacity;
        float width = std::max(0.5f, shape.stroke_width * place.stroke_scale);
        auto emit = [&](std::vector<vec2> poly, bool closed) {
          sketch_prim p;
          p.type = sketch_prim::kind::Stroke;
          p.points = std::move(poly);
          p.closed = closed;
          p.color = col;
          p.width = width;
          out.push_back(std::move(p));
        };
        if (place.roughness == 0) {
          emit(std::move(pts), path.closed);
        } else {
          std::uint32_t seed = static_cast<std::uint32_t>(place.seed) * 2654435761u + (++salt) * 40503u;
          for (auto& poly : rough_polyline(pts, path.closed, place.roughness, seed))
            emit(std::move(poly), false);
        }
      }
    }
  }
}

} // namespace bdg::genie
