// MIT License © 2026 Binary Dice Games
/// @file sketch_raster.cpp
/// @brief CPU rasterizer for sketch primitives (spec/32_sketch_layer/DESIGN.md D4).
#include "src/sketch/sketch_raster.hpp"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <iterator>
#include <mutex>

#define STB_TRUETYPE_IMPLEMENTATION
#define STBTT_STATIC
#include <stb_truetype.h>

namespace bdg::genie {

namespace {

struct font_state {
  std::mutex mtx;
  std::vector<unsigned char> data;
  stbtt_fontinfo info{};
  bool loaded = false;
};

font_state& font() {
  static font_state f;
  return f;
}

/// Pixel-space mask the size of the image region a primitive touches.
struct mask {
  int x0 = 0, y0 = 0, w = 0, h = 0;
  std::vector<float> cov;
  bool empty() const { return w <= 0 || h <= 0; }
  float& at(int x, int y) { return cov[static_cast<std::size_t>(y - y0) * w + (x - x0)]; }
};

mask make_mask(float minx, float miny, float maxx, float maxy, int img_w, int img_h) {
  mask m;
  m.x0 = std::max(0, static_cast<int>(std::floor(minx)));
  m.y0 = std::max(0, static_cast<int>(std::floor(miny)));
  int x1 = std::min(img_w, static_cast<int>(std::ceil(maxx)) + 1);
  int y1 = std::min(img_h, static_cast<int>(std::ceil(maxy)) + 1);
  m.w = x1 - m.x0;
  m.h = y1 - m.y0;
  if (m.w > 0 && m.h > 0)
    m.cov.assign(static_cast<std::size_t>(m.w) * m.h, 0.0f);
  return m;
}

float seg_dist(float px, float py, vec2 a, vec2 b) {
  float dx = b.x - a.x;
  float dy = b.y - a.y;
  float len2 = dx * dx + dy * dy;
  float t = len2 > 0.0f ? std::clamp(((px - a.x) * dx + (py - a.y) * dy) / len2, 0.0f, 1.0f) : 0.0f;
  float cx = a.x + dx * t - px;
  float cy = a.y + dy * t - py;
  return std::sqrt(cx * cx + cy * cy);
}

void blend(raster_image& img, int x, int y, const color4& c, float coverage) {
  float a = std::clamp(c.a * coverage, 0.0f, 1.0f);
  if (a <= 0.0f)
    return;
  std::uint8_t* px = &img.rgba[(static_cast<std::size_t>(y) * img.width + x) * 4];
  float da = px[3] / 255.0f;
  float oa = a + da * (1.0f - a);
  if (oa <= 0.0f)
    return;
  auto mixc = [&](float src, std::uint8_t dst) { return (src * a + (dst / 255.0f) * da * (1.0f - a)) / oa; };
  px[0] = static_cast<std::uint8_t>(std::clamp(mixc(c.r, px[0]), 0.0f, 1.0f) * 255.0f + 0.5f);
  px[1] = static_cast<std::uint8_t>(std::clamp(mixc(c.g, px[1]), 0.0f, 1.0f) * 255.0f + 0.5f);
  px[2] = static_cast<std::uint8_t>(std::clamp(mixc(c.b, px[2]), 0.0f, 1.0f) * 255.0f + 0.5f);
  px[3] = static_cast<std::uint8_t>(oa * 255.0f + 0.5f);
}

void flush(raster_image& img, mask& m, const color4& c) {
  for (int y = m.y0; y < m.y0 + m.h; ++y)
    for (int x = m.x0; x < m.x0 + m.w; ++x)
      if (float cv = m.at(x, y); cv > 0.0f)
        blend(img, x, y, c, std::min(cv, 1.0f));
}

void stroke_polyline(raster_image& img, const std::vector<vec2>& pts, bool closed, float width, const color4& c) {
  if (pts.size() < 2)
    return;
  float half = std::max(0.5f, width * 0.5f);
  float minx = 1e30f, miny = 1e30f, maxx = -1e30f, maxy = -1e30f;
  for (auto& p : pts) {
    minx = std::min(minx, p.x);
    miny = std::min(miny, p.y);
    maxx = std::max(maxx, p.x);
    maxy = std::max(maxy, p.y);
  }
  mask m = make_mask(minx - half - 1, miny - half - 1, maxx + half + 1, maxy + half + 1, img.width, img.height);
  if (m.empty())
    return;
  std::size_t n = pts.size();
  std::size_t segs = closed ? n : n - 1;
  for (std::size_t i = 0; i < segs; ++i) {
    vec2 a = pts[i];
    vec2 b = pts[(i + 1) % n];
    int sx0 = std::max(m.x0, static_cast<int>(std::floor(std::min(a.x, b.x) - half - 1)));
    int sx1 = std::min(m.x0 + m.w - 1, static_cast<int>(std::ceil(std::max(a.x, b.x) + half + 1)));
    int sy0 = std::max(m.y0, static_cast<int>(std::floor(std::min(a.y, b.y) - half - 1)));
    int sy1 = std::min(m.y0 + m.h - 1, static_cast<int>(std::ceil(std::max(a.y, b.y) + half + 1)));
    for (int y = sy0; y <= sy1; ++y)
      for (int x = sx0; x <= sx1; ++x) {
        float d = seg_dist(x + 0.5f, y + 0.5f, a, b);
        float cv = std::clamp(half - d + 0.5f, 0.0f, 1.0f);
        float& dst = m.at(x, y);
        dst = std::max(dst, cv);
      }
  }
  flush(img, m, c);
}

void fill_triangles(raster_image& img, const std::vector<vec2>& tris, const color4& c) {
  if (tris.size() < 3)
    return;
  float minx = 1e30f, miny = 1e30f, maxx = -1e30f, maxy = -1e30f;
  for (auto& p : tris) {
    minx = std::min(minx, p.x);
    miny = std::min(miny, p.y);
    maxx = std::max(maxx, p.x);
    maxy = std::max(maxy, p.y);
  }
  mask m = make_mask(minx - 1, miny - 1, maxx + 1, maxy + 1, img.width, img.height);
  if (m.empty())
    return;
  for (std::size_t t = 0; t + 2 < tris.size(); t += 3) {
    vec2 a = tris[t], b = tris[t + 1], cpt = tris[t + 2];
    float area = (b.x - a.x) * (cpt.y - a.y) - (b.y - a.y) * (cpt.x - a.x);
    if (std::fabs(area) < 1e-6f)
      continue;
    if (area < 0)
      std::swap(b, cpt);
    int x0 = std::max(m.x0, static_cast<int>(std::floor(std::min({a.x, b.x, cpt.x}))) - 1);
    int x1 = std::min(m.x0 + m.w - 1, static_cast<int>(std::ceil(std::max({a.x, b.x, cpt.x}))) + 1);
    int y0 = std::max(m.y0, static_cast<int>(std::floor(std::min({a.y, b.y, cpt.y}))) - 1);
    int y1 = std::min(m.y0 + m.h - 1, static_cast<int>(std::ceil(std::max({a.y, b.y, cpt.y}))) + 1);
    auto edge = [](vec2 p, vec2 q, float px, float py) {
      float dx = q.x - p.x, dy = q.y - p.y;
      float len = std::sqrt(dx * dx + dy * dy);
      return len > 0 ? ((px - p.x) * dy - (py - p.y) * dx) / len * -1.0f : 1.0f;
    };
    for (int y = y0; y <= y1; ++y)
      for (int x = x0; x <= x1; ++x) {
        float px = x + 0.5f, py = y + 0.5f;
        float d = std::min({edge(a, b, px, py), edge(b, cpt, px, py), edge(cpt, a, px, py)});
        float cv = std::clamp(d + 0.5f, 0.0f, 1.0f);
        if (cv > 0.0f) {
          // Additive (clamped) so triangles sharing an edge leave no seam.
          float& dst = m.at(x, y);
          dst = std::min(1.0f, dst + cv);
        }
      }
  }
  flush(img, m, c);
}

/// Splits @p pts into dash runs (pixel units), matching the editor overlay.
std::vector<std::vector<vec2>> dashes(const std::vector<vec2>& pts, bool closed, float width, int style) {
  float on = style == 1 ? 10.0f : width;
  float off = style == 1 ? 7.0f : width * 2.5f;
  std::vector<std::vector<vec2>> out;
  std::vector<vec2> run;
  float phase = 0.0f;
  bool drawing = true;
  std::size_t n = pts.size();
  std::size_t segs = closed ? n : n - 1;
  for (std::size_t i = 0; i < segs; ++i) {
    vec2 a = pts[i], b = pts[(i + 1) % n];
    float len = (b - a).length();
    if (len < 1e-3f)
      continue;
    if (drawing && run.empty())
      run.push_back(a);
    float pos = 0;
    while (pos < len) {
      float limit = drawing ? on : off;
      float step = std::min(limit - phase, len - pos);
      pos += step;
      phase += step;
      vec2 p = a + (b - a) * (pos / len);
      if (drawing)
        run.push_back(p);
      if (phase >= limit - 1e-4f) {
        if (drawing && run.size() >= 2)
          out.push_back(run);
        run.clear();
        drawing = !drawing;
        phase = 0;
        if (drawing)
          run.push_back(p);
      }
    }
  }
  if (drawing && run.size() >= 2)
    out.push_back(run);
  return out;
}

void draw_text(raster_image& img, const sketch_prim& p, vec2 pos, float size_px) {
  auto& f = font();
  std::lock_guard<std::mutex> lock(f.mtx);
  if (!f.loaded || size_px < 4.0f || p.text.empty()) {
    if (!p.text.empty()) // no font: an underline marks where text goes
      stroke_polyline(img, {pos + vec2{0, size_px}, pos + vec2{size_px * 0.5f * p.text.size(), size_px}}, false, 1.0f, p.color);
    return;
  }
  float scale = stbtt_ScaleForPixelHeight(&f.info, size_px);
  int ascent, descent, gap;
  stbtt_GetFontVMetrics(&f.info, &ascent, &descent, &gap);
  float total = 0;
  for (unsigned char ch : p.text) {
    int adv, lsb;
    stbtt_GetCodepointHMetrics(&f.info, ch, &adv, &lsb);
    total += adv * scale;
  }
  if (p.centered) {
    pos.x -= total * 0.5f;
    pos.y -= (ascent - descent) * scale * 0.5f;
  }
  float pen = pos.x;
  float baseline = pos.y + ascent * scale;
  for (unsigned char ch : p.text) {
    int w, h, xo, yo;
    unsigned char* bmp = stbtt_GetCodepointBitmap(&f.info, scale, scale, ch, &w, &h, &xo, &yo);
    if (bmp) {
      int gx = static_cast<int>(std::lround(pen)) + xo;
      int gy = static_cast<int>(std::lround(baseline)) + yo;
      for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
          int ix = gx + x, iy = gy + y;
          if (ix >= 0 && iy >= 0 && ix < img.width && iy < img.height)
            blend(img, ix, iy, p.color, bmp[y * w + x] / 255.0f);
        }
      stbtt_FreeBitmap(bmp, nullptr);
    }
    int adv, lsb;
    stbtt_GetCodepointHMetrics(&f.info, ch, &adv, &lsb);
    pen += adv * scale;
  }
}

} // namespace

bool sketch_raster_load_font(const std::filesystem::path& ttf) {
  std::ifstream in(ttf, std::ios::binary);
  if (!in)
    return false;
  std::vector<unsigned char> data((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  auto& f = font();
  std::lock_guard<std::mutex> lock(f.mtx);
  f.data = std::move(data);
  f.loaded = stbtt_InitFont(&f.info, f.data.data(), stbtt_GetFontOffsetForIndex(f.data.data(), 0)) != 0;
  return f.loaded;
}

bool sketch_raster_has_font() {
  auto& f = font();
  std::lock_guard<std::mutex> lock(f.mtx);
  return f.loaded;
}

raster_image rasterize_sketch(
    const std::vector<sketch_prim>& prims, const rect& world, int width_px, const color4& background) {
  raster_image img;
  float ww = std::max(1e-3f, world.max.x - world.min.x);
  float wh = std::max(1e-3f, world.max.y - world.min.y);
  img.width = std::clamp(width_px, 1, 4096);
  float ppu = static_cast<float>(img.width) / ww;
  img.height = std::clamp(static_cast<int>(std::ceil(wh * ppu)), 1, 4096);
  ppu = std::min(ppu, static_cast<float>(img.height) / wh);
  img.rgba.resize(static_cast<std::size_t>(img.width) * img.height * 4);
  for (std::size_t i = 0; i < img.rgba.size(); i += 4) {
    img.rgba[i] = static_cast<std::uint8_t>(std::clamp(background.r, 0.0f, 1.0f) * 255.0f + 0.5f);
    img.rgba[i + 1] = static_cast<std::uint8_t>(std::clamp(background.g, 0.0f, 1.0f) * 255.0f + 0.5f);
    img.rgba[i + 2] = static_cast<std::uint8_t>(std::clamp(background.b, 0.0f, 1.0f) * 255.0f + 0.5f);
    img.rgba[i + 3] = static_cast<std::uint8_t>(std::clamp(background.a, 0.0f, 1.0f) * 255.0f + 0.5f);
  }
  auto to_px = [&](vec2 w) { return vec2{(w.x - world.min.x) * ppu, (w.y - world.min.y) * ppu}; };

  for (const auto& p : prims) {
    switch (p.type) {
    case sketch_prim::kind::Fill: {
      std::vector<vec2> tris;
      tris.reserve(p.points.size());
      for (auto& v : p.points)
        tris.push_back(to_px(v));
      fill_triangles(img, tris, p.color);
      break;
    }
    case sketch_prim::kind::Stroke: {
      std::vector<vec2> pts;
      pts.reserve(p.points.size());
      for (auto& v : p.points)
        pts.push_back(to_px(v));
      float width = std::max(1.0f, p.width * ppu);
      if (p.dash == 0) {
        stroke_polyline(img, pts, p.closed, width, p.color);
      } else {
        for (auto& run : dashes(pts, p.closed, width, p.dash))
          stroke_polyline(img, run, false, width, p.color);
      }
      break;
    }
    case sketch_prim::kind::Text:
      if (!p.points.empty())
        draw_text(img, p, to_px(p.points[0]), p.font_size * ppu);
      break;
    }
  }
  return img;
}

} // namespace bdg::genie
