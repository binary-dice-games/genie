// MIT License © 2026 Binary Dice Games
/// @file text_layout.cpp
/// @brief Implements genie's glyph atlas and text layout
///        (spec/34_post_processing/DESIGN.md section 3.8).
#include "src/render/text_layout.hpp"

#include <algorithm>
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

std::vector<laid_glyph> layout_text(font_face& face, const std::string& utf8, const layout_options& options) {
  std::vector<laid_glyph> out;
  const int px = face.raster_size(static_cast<float>(options.pixel_size));
  // Raster pixels -> world units.
  const float scale = options.font_size / static_cast<float>(px);
  float ascent = 0, descent = 0, gap = 0;
  face.vertical_metrics(px, ascent, descent, gap);
  const float line_height = (ascent - descent + gap) * scale;
  const float wrap = options.box_width > 0.0f ? options.box_width : 0.0f;

  // Split into lines (explicit breaks, then wrapping), each a list of
  // codepoints with its pen positions.
  struct placed {
    uint32_t cp;
    float x;
  };
  struct line_t {
    std::vector<placed> glyphs;
    float width = 0.0f;
    bool wrapped = false; ///< Started by wrapping: leading blanks are dropped.
  };
  std::vector<line_t> lines(1);
  const std::vector<uint32_t> cps = decode_utf8(utf8);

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
    // A word: up to the next space or break.
    size_t end = i;
    float word_w = 0.0f;
    while (end < cps.size() && cps[end] != ' ' && cps[end] != '\t' && cps[end] != '\n') {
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
      // A word longer than the box breaks between glyphs.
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

  const float top = options.box_height > 0.0f ? -options.box_height * 0.5f : 0.0f;
  const float bottom = options.box_height > 0.0f ? options.box_height * 0.5f : 0.0f;
  float baseline = top + ascent * scale;
  for (const line_t& line : lines) {
    if (options.box_height > 0.0f && baseline - descent * scale > bottom + 1e-3f)
      break;
    float x0 = wrap > 0.0f ? -wrap * 0.5f : 0.0f;
    if (options.align == text_align::center)
      x0 = -line.width * 0.5f;
    else if (options.align == text_align::right)
      x0 = wrap > 0.0f ? wrap * 0.5f - line.width : -line.width;
    for (const placed& p : line.glyphs) {
      const glyph& g = face.get(p.cp, px);
      if (!g.has_image)
        continue;
      laid_glyph lg;
      lg.page = g.page;
      lg.x0 = x0 + p.x + g.x0 * scale;
      lg.x1 = x0 + p.x + g.x1 * scale;
      lg.y0 = baseline + g.y0 * scale;
      lg.y1 = baseline + g.y1 * scale;
      lg.u0 = g.u0;
      lg.v0 = g.v0;
      lg.u1 = g.u1;
      lg.v1 = g.v1;
      out.push_back(lg);
    }
    baseline += line_height;
  }
  return out;
}

} // namespace bdg::genie::text
