// MIT License © 2026 Binary Dice Games
/// @file text_layout.cpp
/// @brief Implements genie's glyph atlas and text layout
///        (spec/34_post_processing/DESIGN.md section 3.8).
#include "src/render/text_layout.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>

// Private copy (static functions), like sketch_raster.cpp and thumbnail.cpp,
// which may share a binary with this file.
#define STB_TRUETYPE_IMPLEMENTATION
#define STBTT_STATIC
#include <stb_truetype.h>

namespace bdg::genie::text {

struct font_face::impl {
  std::vector<uint8_t> bytes;
  stbtt_fontinfo info{};
};

namespace {

constexpr int kGlyphPadding = 1; ///< Empty texels between packed glyphs.

uint64_t glyph_key(uint32_t codepoint, int pixel_size) {
  return (static_cast<uint64_t>(codepoint) << 16) | static_cast<uint64_t>(pixel_size & 0xFFFF);
}

} // namespace

std::shared_ptr<font_face> font_face::load(std::vector<uint8_t> ttf_bytes, glyph_mode mode) {
  if (ttf_bytes.size() < 12)
    return nullptr;
  std::shared_ptr<font_face> face{new font_face()};
  face->impl_ = std::make_unique<impl>();
  face->impl_->bytes = std::move(ttf_bytes);
  const unsigned char* data = face->impl_->bytes.data();
  const int offset = stbtt_GetFontOffsetForIndex(data, 0);
  if (offset < 0 || !stbtt_InitFont(&face->impl_->info, data, offset))
    return nullptr;
  face->mode_ = mode;
  return face;
}

font_face::~font_face() = default;

int font_face::raster_size(float font_px) const {
  if (mode_ == glyph_mode::sdf)
    return kSdfPixels;
  return std::clamp(static_cast<int>(std::lround(font_px)), 4, 256);
}

void font_face::vertical_metrics(int pixel_size, float& ascent, float& descent, float& line_gap) const {
  int a = 0, d = 0, g = 0;
  stbtt_GetFontVMetrics(&impl_->info, &a, &d, &g);
  const float scale = stbtt_ScaleForMappingEmToPixels(&impl_->info, static_cast<float>(pixel_size));
  ascent = static_cast<float>(a) * scale;
  descent = static_cast<float>(d) * scale;
  line_gap = static_cast<float>(g) * scale;
}

float font_face::kerning(uint32_t a, uint32_t b, int pixel_size) const {
  const float scale = stbtt_ScaleForMappingEmToPixels(&impl_->info, static_cast<float>(pixel_size));
  return static_cast<float>(stbtt_GetCodepointKernAdvance(&impl_->info, static_cast<int>(a), static_cast<int>(b))) *
      scale;
}

bool font_face::place(int w, int h, int& x, int& y, int& page) {
  if (w + 2 * kGlyphPadding > kPageSize || h + 2 * kGlyphPadding > kPageSize)
    return false;
  if (pages_.empty() || shelf_x_ + w + kGlyphPadding > kPageSize) {
    // Next shelf (or the first page).
    if (!pages_.empty()) {
      shelf_y_ += shelf_h_ + kGlyphPadding;
      shelf_x_ = kGlyphPadding;
      shelf_h_ = 0;
    }
  }
  if (pages_.empty() || shelf_y_ + h + kGlyphPadding > kPageSize) {
    glyph_page p;
    p.rgba.assign(static_cast<size_t>(kPageSize) * kPageSize * 4, 0);
    for (size_t i = 0; i < p.rgba.size(); i += 4)
      p.rgba[i] = p.rgba[i + 1] = p.rgba[i + 2] = 255;
    pages_.push_back(std::move(p));
    shelf_x_ = kGlyphPadding;
    shelf_y_ = kGlyphPadding;
    shelf_h_ = 0;
  }
  x = shelf_x_;
  y = shelf_y_;
  page = static_cast<int>(pages_.size()) - 1;
  shelf_x_ += w + kGlyphPadding;
  shelf_h_ = std::max(shelf_h_, h);
  return true;
}

const glyph& font_face::get(uint32_t codepoint, int pixel_size) {
  const int px = raster_size(static_cast<float>(pixel_size));
  const uint64_t key = glyph_key(codepoint, px);
  auto it = glyphs_.find(key);
  if (it != glyphs_.end())
    return it->second;

  // A codepoint this font lacks comes from the first fallback that has it;
  // the glyph is copied into this face's pages so one face draws the text.
  if (!has_glyph(codepoint)) {
    for (const auto& fallback : fallbacks_) {
      if (!fallback || !fallback->has_glyph(codepoint))
        continue;
      const glyph& src = fallback->get(codepoint, px);
      glyph g = src;
      if (src.has_image) {
        const glyph_page& sp = fallback->pages_[static_cast<size_t>(src.page)];
        const int sx = static_cast<int>(std::lround(src.u0 * kPageSize));
        const int sy = static_cast<int>(std::lround(src.v0 * kPageSize));
        const int w = static_cast<int>(std::lround((src.u1 - src.u0) * kPageSize));
        const int h = static_cast<int>(std::lround((src.v1 - src.v0) * kPageSize));
        int x = 0, y = 0, page = 0;
        if (place(w, h, x, y, page)) {
          glyph_page& p = pages_[static_cast<size_t>(page)];
          for (int row = 0; row < h; ++row)
            for (int col = 0; col < w; ++col)
              p.rgba[(static_cast<size_t>(y + row) * kPageSize + static_cast<size_t>(x + col)) * 4 + 3] =
                  sp.rgba[(static_cast<size_t>(sy + row) * kPageSize + static_cast<size_t>(sx + col)) * 4 + 3];
          p.dirty = true;
          g.page = page;
          g.u0 = static_cast<float>(x) / kPageSize;
          g.v0 = static_cast<float>(y) / kPageSize;
          g.u1 = static_cast<float>(x + w) / kPageSize;
          g.v1 = static_cast<float>(y + h) / kPageSize;
        } else {
          g.has_image = false;
        }
      }
      return glyphs_.emplace(key, g).first->second;
    }
  }

  glyph g;
  const float scale = stbtt_ScaleForMappingEmToPixels(&impl_->info, static_cast<float>(px));
  int advance = 0, lsb = 0;
  stbtt_GetCodepointHMetrics(&impl_->info, static_cast<int>(codepoint), &advance, &lsb);
  g.advance = static_cast<float>(advance) * scale;

  int w = 0, h = 0, xoff = 0, yoff = 0;
  unsigned char* bitmap = nullptr;
  if (mode_ == glyph_mode::sdf) {
    bitmap = stbtt_GetCodepointSDF(&impl_->info, scale, static_cast<int>(codepoint), kSdfSpread,
        static_cast<unsigned char>(kSdfOnEdge), kSdfDistanceScale, &w, &h, &xoff, &yoff);
  } else {
    bitmap = stbtt_GetCodepointBitmap(&impl_->info, scale, scale, static_cast<int>(codepoint), &w, &h, &xoff, &yoff);
  }
  int x = 0, y = 0, page = 0;
  if (bitmap && w > 0 && h > 0 && place(w, h, x, y, page)) {
    glyph_page& p = pages_[static_cast<size_t>(page)];
    for (int row = 0; row < h; ++row)
      for (int col = 0; col < w; ++col)
        p.rgba[(static_cast<size_t>(y + row) * kPageSize + static_cast<size_t>(x + col)) * 4 + 3] =
            bitmap[row * w + col];
    p.dirty = true;
    g.has_image = true;
    g.page = page;
    g.u0 = static_cast<float>(x) / kPageSize;
    g.v0 = static_cast<float>(y) / kPageSize;
    g.u1 = static_cast<float>(x + w) / kPageSize;
    g.v1 = static_cast<float>(y + h) / kPageSize;
    g.x0 = static_cast<float>(xoff);
    g.y0 = static_cast<float>(yoff);
    g.x1 = static_cast<float>(xoff + w);
    g.y1 = static_cast<float>(yoff + h);
  }
  if (bitmap)
    stbtt_FreeBitmap(bitmap, nullptr); // also frees SDF bitmaps (same allocator)
  return glyphs_.emplace(key, g).first->second;
}

void font_face::set_fallbacks(std::vector<std::shared_ptr<font_face>> fallbacks) {
  fallbacks_ = std::move(fallbacks);
  glyphs_.clear(); // glyphs the old chain produced may change
}

bool font_face::has_glyph(uint32_t codepoint) const {
  if (codepoint == ' ' || codepoint == '\t' || codepoint == '\n')
    return true;
  return stbtt_FindGlyphIndex(&impl_->info, static_cast<int>(codepoint)) != 0;
}

std::vector<uint32_t> decode_utf8(const std::string& utf8) {
  std::vector<uint32_t> out;
  out.reserve(utf8.size());
  size_t i = 0;
  while (i < utf8.size()) {
    const auto c = static_cast<uint8_t>(utf8[i]);
    int extra = 0;
    uint32_t cp = 0;
    if (c < 0x80) {
      cp = c;
    } else if ((c & 0xE0) == 0xC0) {
      cp = c & 0x1F;
      extra = 1;
    } else if ((c & 0xF0) == 0xE0) {
      cp = c & 0x0F;
      extra = 2;
    } else if ((c & 0xF8) == 0xF0) {
      cp = c & 0x07;
      extra = 3;
    } else {
      out.push_back(0xFFFD);
      ++i;
      continue;
    }
    bool ok = true;
    for (int k = 1; ok && k <= extra; ++k) {
      if (i + static_cast<size_t>(k) >= utf8.size()) {
        ok = false;
        break;
      }
      const auto cc = static_cast<uint8_t>(utf8[i + static_cast<size_t>(k)]);
      if ((cc & 0xC0) != 0x80)
        ok = false;
      else
        cp = (cp << 6) | (cc & 0x3F);
    }
    if (!ok) {
      out.push_back(0xFFFD);
      ++i;
      continue;
    }
    out.push_back(cp);
    i += static_cast<size_t>(extra) + 1;
  }
  return out;
}

namespace {

bool is_cjk(uint32_t cp) {
  return (cp >= 0x2E80 && cp <= 0x9FFF) || (cp >= 0xAC00 && cp <= 0xD7AF) || (cp >= 0xF900 && cp <= 0xFAFF) ||
      (cp >= 0xFF00 && cp <= 0xFFEF) || (cp >= 0x20000 && cp <= 0x2FA1F);
}

/// No line may start with these (closing punctuation, small kana, ...).
bool no_break_before(uint32_t cp) {
  switch (cp) {
  case 0x3001: case 0x3002: case 0xFF0C: case 0xFF0E: case 0xFF1A: case 0xFF1B: case 0xFF01: case 0xFF1F:
  case 0x300D: case 0x300F: case 0x3011: case 0xFF09: case 0x3009: case 0x300B: case 0x30FC: case 0x30FB:
  case 0x3063: case 0x30C3: case 0x3083: case 0x3085: case 0x3087: case 0x30E3: case 0x30E5: case 0x30E7:
  case 0x3041: case 0x3043: case 0x3045: case 0x3047: case 0x3049: case 0x30A1: case 0x30A3: case 0x30A5:
  case 0x30A7: case 0x30A9: case 0x309D: case 0x309E: case 0x30FD: case 0x30FE: case 0x3005: case 0x2026:
  case '.': case ',': case '!': case '?': case ')': case ']': case ':': case ';':
    return true;
  default:
    return false;
  }
}

/// No line may end with these (opening punctuation).
bool no_break_after(uint32_t cp) {
  switch (cp) {
  case 0x300C: case 0x300E: case 0x3010: case 0xFF08: case 0x3008: case 0x300A: case '(': case '[':
    return true;
  default:
    return false;
  }
}

struct placed {
  uint32_t cp;
  float x;
};

struct line_t {
  std::vector<placed> glyphs;
  float width = 0.0f;
  bool wrapped = false; ///< Started by wrapping: leading blanks are dropped.
};

/// Splits @p cps into lines: explicit breaks, then (with @p wrap > 0) words
/// wrapped at @p wrap; a word longer than the box breaks between glyphs.
std::vector<line_t> break_lines(font_face& face, const std::vector<uint32_t>& cps, int px, float scale, float wrap) {
  std::vector<line_t> lines(1);
  auto advance_of = [&](uint32_t cp) { return face.get(cp, px).advance * scale; };
  size_t i = 0;
  while (i < cps.size()) {
    const uint32_t cp = cps[i];
    if (cp == '\n') {
      lines.emplace_back();
      ++i;
      continue;
    }
    if (cp == ' ' || cp == '\t') {
      line_t& line = lines.back();
      const float w = advance_of(' ') * (cp == '\t' ? 4.0f : 1.0f);
      if (!(line.wrapped && line.glyphs.empty()))
        line.width += w;
      ++i;
      continue;
    }
    // A word: up to the next space or break, or a break opportunity
    // between CJK characters.
    size_t end = i;
    float word_w = 0.0f;
    while (end < cps.size() && cps[end] != ' ' && cps[end] != '\t' && cps[end] != '\n') {
      if (end > i && can_break_between(cps[end - 1], cps[end]))
        break;
      word_w += advance_of(cps[end]);
      if (end > i)
        word_w += face.kerning(cps[end - 1], cps[end], px) * scale;
      ++end;
    }
    if (wrap > 0.0f && lines.back().width > 0.0f && lines.back().width + word_w > wrap) {
      lines.emplace_back();
      lines.back().wrapped = true;
    }
    for (size_t k = i; k < end; ++k) {
      line_t& line = lines.back();
      float kern = 0.0f;
      if (k > i)
        kern = face.kerning(cps[k - 1], cps[k], px) * scale;
      const float adv = advance_of(cps[k]);
      if (wrap > 0.0f && !line.glyphs.empty() && line.width + kern + adv > wrap && k > i) {
        lines.emplace_back();
        lines.back().wrapped = true;
        kern = 0.0f;
      }
      line_t& target = lines.back();
      target.width += kern;
      target.glyphs.push_back({cps[k], target.width});
      target.width += adv;
    }
    i = end;
  }
  return lines;
}

struct metrics {
  int px = 16;
  float scale = 1.0f;
  float ascent = 0.0f;
  float descent = 0.0f;
  float line_height = 0.0f;
};

metrics metrics_for(font_face& face, float font_size, int pixel_size, float line_spacing) {
  metrics m;
  m.px = face.raster_size(static_cast<float>(pixel_size));
  m.scale = font_size / static_cast<float>(m.px);
  float gap = 0.0f;
  face.vertical_metrics(m.px, m.ascent, m.descent, gap);
  m.ascent *= m.scale;
  m.descent *= m.scale;
  m.line_height = (m.ascent - m.descent + gap * m.scale) * std::max(line_spacing, 0.01f);
  return m;
}

/// Height of @p n lines (the last one without its line gap).
float lines_height(const metrics& m, size_t n) {
  if (n == 0)
    return 0.0f;
  return m.line_height * static_cast<float>(n - 1) + (m.ascent - m.descent);
}

} // namespace

bool can_break_between(uint32_t prev, uint32_t next) {
  if (!is_cjk(prev) && !is_cjk(next))
    return false;
  if (no_break_before(next) || no_break_after(prev))
    return false;
  return true;
}

namespace {
std::atomic<uint64_t> g_layouts{0};
} // namespace

uint64_t debug_layout_count() {
  return g_layouts.load(std::memory_order_relaxed);
}

layout_result measure_text(font_face& face, const std::string& utf8, const layout_options& options) {
  g_layouts.fetch_add(1, std::memory_order_relaxed);
  const metrics m = metrics_for(face, options.font_size, options.pixel_size, options.line_spacing);
  const float wrap = options.overflow == text_overflow::clip ? 0.0f : std::max(options.box_width, 0.0f);
  const std::vector<line_t> lines = break_lines(face, decode_utf8(utf8), m.px, m.scale, wrap);
  layout_result r;
  r.font_size = options.font_size;
  for (const line_t& line : lines)
    r.width = std::max(r.width, line.width);
  r.height = lines_height(m, lines.size());
  return r;
}

std::vector<laid_glyph> layout_text(
    font_face& face, const std::string& utf8, const layout_options& in, layout_result* result) {
  g_layouts.fetch_add(1, std::memory_order_relaxed);
  layout_options options = in;
  const std::vector<uint32_t> cps = decode_utf8(utf8);
  const bool has_box = options.box_height > 0.0f;
  const bool clip = options.overflow == text_overflow::clip;
  const float wrap = clip ? 0.0f : std::max(options.box_width, 0.0f);

  metrics m = metrics_for(face, options.font_size, options.pixel_size, options.line_spacing);
  std::vector<line_t> lines = break_lines(face, cps, m.px, m.scale, wrap);
  // Shrink: smaller sizes until the lines fit the box (and no word had to
  // break between glyphs, approximated by the widest line).
  if (options.overflow == text_overflow::shrink && (has_box || wrap > 0.0f)) {
    const float min_size = options.min_font_size > 0.0f ? std::min(options.min_font_size, options.font_size)
                                                         : options.font_size * 0.5f;
    auto fits = [&]() {
      if (has_box && lines_height(m, lines.size()) > options.box_height + 1e-3f)
        return false;
      return true;
    };
    while (!fits() && options.font_size > min_size) {
      options.font_size = std::max(min_size, options.font_size * 0.9f);
      options.pixel_size = std::max(1, static_cast<int>(std::lround(in.pixel_size * options.font_size / in.font_size)));
      m = metrics_for(face, options.font_size, options.pixel_size, options.line_spacing);
      lines = break_lines(face, cps, m.px, m.scale, wrap);
    }
  }

  // The lines that fit.
  size_t visible = lines.size();
  bool truncated = false;
  if (has_box && options.overflow != text_overflow::overflow) {
    size_t n = 0;
    while (n < lines.size() && lines_height(m, n + 1) <= options.box_height + 1e-3f)
      ++n;
    if (n < lines.size()) {
      truncated = true;
      // At least one line, even when the box is shorter than it (a label
      // box exactly one font size tall is shorter than ascent + descent).
      visible = std::max<size_t>(n, 1);
    }
  }
  // Ellipsis: the last visible line ends with "..." when anything was cut.
  if (options.overflow == text_overflow::ellipsis && visible > 0) {
    line_t& last = lines[visible - 1];
    const bool too_wide = wrap <= 0.0f && options.box_width > 0.0f && last.width > options.box_width;
    if (truncated || too_wide) {
      const uint32_t ell = face.has_glyph(0x2026) ? 0x2026 : '.';
      const int count = ell == '.' ? 3 : 1;
      const float ell_w = face.get(ell, m.px).advance * m.scale * static_cast<float>(count);
      const float limit = options.box_width > 0.0f ? options.box_width : last.width + ell_w;
      while (!last.glyphs.empty() && last.glyphs.back().x + face.get(last.glyphs.back().cp, m.px).advance * m.scale +
                                             ell_w > limit + 1e-3f)
        last.glyphs.pop_back();
      while (!last.glyphs.empty() && last.glyphs.back().cp == ' ')
        last.glyphs.pop_back();
      float x = last.glyphs.empty()
          ? 0.0f
          : last.glyphs.back().x + face.get(last.glyphs.back().cp, m.px).advance * m.scale;
      for (int k = 0; k < count; ++k) {
        last.glyphs.push_back({ell, x});
        x += face.get(ell, m.px).advance * m.scale;
      }
      last.width = x;
      truncated = true;
    }
  }

  const float block_h = lines_height(m, visible);
  float top = has_box ? -options.box_height * 0.5f : 0.0f;
  if (has_box && options.valign == text_valign::middle)
    top = -block_h * 0.5f;
  else if (has_box && options.valign == text_valign::bottom)
    top = options.box_height * 0.5f - block_h;
  const float frame = wrap > 0.0f ? wrap : options.box_width;
  const float box_left = frame > 0.0f ? -frame * 0.5f : 0.0f;
  const float box_right = frame > 0.0f ? frame * 0.5f : 0.0f;

  std::vector<laid_glyph> out;
  float baseline = top + m.ascent;
  layout_result r;
  r.font_size = options.font_size;
  for (size_t li = 0; li < visible; ++li) {
    const line_t& line = lines[li];
    float x0 = box_left;
    if (options.align == text_align::center)
      x0 = -line.width * 0.5f;
    else if (options.align == text_align::right)
      x0 = frame > 0.0f ? box_right - line.width : -line.width;
    r.width = std::max(r.width, line.width);
    for (const placed& p : line.glyphs) {
      const glyph& g = face.get(p.cp, m.px);
      if (!g.has_image)
        continue;
      laid_glyph lg;
      lg.page = g.page;
      lg.x0 = x0 + p.x + g.x0 * m.scale;
      lg.x1 = x0 + p.x + g.x1 * m.scale;
      if (clip && frame > 0.0f && (lg.x1 > box_right + 1e-3f || lg.x0 < box_left - 1e-3f)) {
        truncated = true;
        continue;
      }
      lg.y0 = baseline + g.y0 * m.scale;
      lg.y1 = baseline + g.y1 * m.scale;
      lg.u0 = g.u0;
      lg.v0 = g.v0;
      lg.u1 = g.u1;
      lg.v1 = g.v1;
      out.push_back(lg);
    }
    baseline += m.line_height;
  }
  r.height = block_h;
  r.truncated = truncated;
  if (result)
    *result = r;
  return out;
}

} // namespace bdg::genie::text
