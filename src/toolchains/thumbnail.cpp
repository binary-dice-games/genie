// MIT License © 2026 Binary Dice Games
/// @file thumbnail.cpp
#include "src/toolchains/thumbnail.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <iterator>
#include <vector>

// STBTT_STATIC keeps these symbols file-local: wish's sq_chart_render.cpp
// defines STB_TRUETYPE_IMPLEMENTATION too and may share a binary with us.
// STB_IMAGE_WRITE_STATIC likewise: referencing stb_impl.obj's extern writer
// would pull its stbi_load (also defined by wish's web_renderer) into
// genie_core's link.
#define STBTT_STATIC
#define STB_TRUETYPE_IMPLEMENTATION
#define STB_IMAGE_WRITE_STATIC
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include <stb_image_write.h>
#include <stb_truetype.h>

namespace bdg::genie::toolchains {

namespace {

constexpr unsigned char kBackground[3] = {43, 45, 49};
constexpr unsigned char kForeground[3] = {232, 234, 238};

void fill_background(thumbnail_image& out) {
  out.width = kAssetThumbnailSize;
  out.height = kAssetThumbnailSize;
  out.rgba.assign(static_cast<size_t>(out.width) * out.height * 4, 255);
  for (size_t i = 0; i < out.rgba.size(); i += 4) {
    out.rgba[i] = kBackground[0];
    out.rgba[i + 1] = kBackground[1];
    out.rgba[i + 2] = kBackground[2];
  }
}

} // namespace

std::filesystem::path thumbnail_sidecar_path(const std::filesystem::path& baked_file) {
  return std::filesystem::path(baked_file.string() + ".thumbnail.png");
}

bool render_text_thumbnail(const std::filesystem::path& font_path, const std::string& text, thumbnail_image& out) {
  std::ifstream file(font_path, std::ios::binary);
  std::vector<unsigned char> data((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
  if (!file && !file.eof())
    return false;
  if (data.empty() || text.empty())
    return false;

  stbtt_fontinfo font;
  const int offset = stbtt_GetFontOffsetForIndex(data.data(), 0);
  if (offset < 0 || !stbtt_InitFont(&font, data.data(), offset))
    return false;

  // Lay the glyphs out at a nominal size, then rescale to fit the canvas.
  constexpr float kNominalPx = 72.0f;
  constexpr float kMaxWidth = kAssetThumbnailSize * 0.88f;
  constexpr float kMaxHeight = kAssetThumbnailSize * 0.80f;
  int ascent = 0, descent = 0, line_gap = 0;
  stbtt_GetFontVMetrics(&font, &ascent, &descent, &line_gap);
  float scale = stbtt_ScaleForPixelHeight(&font, kNominalPx);

  auto text_width = [&](float s) {
    float w = 0.0f;
    for (char c : text) {
      int advance = 0, lsb = 0;
      stbtt_GetCodepointHMetrics(&font, static_cast<unsigned char>(c), &advance, &lsb);
      w += static_cast<float>(advance) * s;
    }
    return w;
  };
  const float width = text_width(scale);
  if (width <= 0.0f)
    return false;
  scale *= std::min({1.0f, kMaxWidth / width, kMaxHeight / (static_cast<float>(ascent - descent) * scale)});

  fill_background(out);
  const float total_width = text_width(scale);
  float pen_x = (static_cast<float>(out.width) - total_width) * 0.5f;
  const float baseline =
      (static_cast<float>(out.height) - static_cast<float>(ascent - descent) * scale) * 0.5f +
      static_cast<float>(ascent) * scale;

  for (char c : text) {
    const int cp = static_cast<unsigned char>(c);
    int advance = 0, lsb = 0;
    stbtt_GetCodepointHMetrics(&font, cp, &advance, &lsb);
    int x0 = 0, y0 = 0, x1 = 0, y1 = 0;
    stbtt_GetCodepointBitmapBoxSubpixel(&font, cp, scale, scale, 0.0f, 0.0f, &x0, &y0, &x1, &y1);
    const int gw = x1 - x0, gh = y1 - y0;
    if (gw > 0 && gh > 0) {
      std::vector<unsigned char> coverage(static_cast<size_t>(gw) * gh);
      stbtt_MakeCodepointBitmap(&font, coverage.data(), gw, gh, gw, scale, scale, cp);
      const int ox = static_cast<int>(std::lround(pen_x)) + x0;
      const int oy = static_cast<int>(std::lround(baseline)) + y0;
      for (int y = 0; y < gh; ++y) {
        for (int x = 0; x < gw; ++x) {
          const int px = ox + x, py = oy + y;
          if (px < 0 || py < 0 || px >= out.width || py >= out.height)
            continue;
          const int a = coverage[static_cast<size_t>(y) * gw + x];
          unsigned char* dst = &out.rgba[(static_cast<size_t>(py) * out.width + px) * 4];
          for (int ch = 0; ch < 3; ++ch)
            dst[ch] = static_cast<unsigned char>((dst[ch] * (255 - a) + kForeground[ch] * a) / 255);
        }
      }
    }
    pen_x += static_cast<float>(advance) * scale;
  }
  return true;
}

void render_color_thumbnail(const float rgba[4], thumbnail_image& out) {
  fill_background(out);
  constexpr int kCell = 16;
  const float alpha = std::clamp(rgba[3], 0.0f, 1.0f);
  for (int y = 0; y < out.height; ++y) {
    for (int x = 0; x < out.width; ++x) {
      const unsigned char checker = (((x / kCell) + (y / kCell)) & 1) ? 150 : 205;
      unsigned char* dst = &out.rgba[(static_cast<size_t>(y) * out.width + x) * 4];
      for (int ch = 0; ch < 3; ++ch) {
        const float c = std::clamp(rgba[ch], 0.0f, 1.0f) * 255.0f;
        dst[ch] = static_cast<unsigned char>(std::lround(c * alpha + static_cast<float>(checker) * (1.0f - alpha)));
      }
      dst[3] = 255;
    }
  }
}

bool write_thumbnail_png(const std::filesystem::path& path, const thumbnail_image& image) {
  if (image.width <= 0 || image.height <= 0 ||
      image.rgba.size() != static_cast<size_t>(image.width) * static_cast<size_t>(image.height) * 4)
    return false;
  return stbi_write_png(path.string().c_str(), image.width, image.height, 4, image.rgba.data(), image.width * 4) != 0;
}

} // namespace bdg::genie::toolchains
