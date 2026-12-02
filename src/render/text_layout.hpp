// MIT License © 2026 Binary Dice Games
/**
 * @file text_layout.hpp
 * @brief genie-owned text rendering data (spec/34_post_processing/DESIGN.md
 *        section 3.8): a `font_face` rasterizing glyphs with stb_truetype into
 *        RGBA atlas pages (signed-distance or coverage glyphs), and
 *        `layout_text()`, which turns a string into glyph quads in a text
 *        box's local space.
 *
 * Pure CPU code: no GPU, no ImGui, no scene graph. The renderer uploads the
 * dirty pages and draws the quads in the geometry pass. Not thread-safe; one
 * `font_face` is used by the render thread only.
 */
#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace bdg::genie::text {

/// @brief How glyphs are rasterized (`font_asset::"rendering"`).
enum class glyph_mode { sdf, bitmap };

/// @brief Horizontal alignment of each line in the box.
enum class text_align { left, center, right };

/// @brief Size of one atlas page (square, RGBA8; glyphs are in alpha).
inline constexpr int kPageSize = 1024;
/// @brief Raster size of SDF glyphs, and their distance spread in pixels.
inline constexpr int kSdfPixels = 48;
inline constexpr int kSdfSpread = 8;
/// @brief SDF encoding: alpha 128/255 is the glyph edge, one pixel of
///        distance is `kSdfDistanceScale`/255.
inline constexpr float kSdfOnEdge = 128.0f;
inline constexpr float kSdfDistanceScale = 16.0f;

/// @brief One rasterized glyph. Offsets are in raster pixels relative to the
///        pen on the baseline, y down.
struct glyph {
  bool has_image = false; ///< False for blanks (space).
  int page = 0;
  float u0 = 0, v0 = 0, u1 = 0, v1 = 0;
  float x0 = 0, y0 = 0, x1 = 0, y1 = 0;
  float advance = 0;
};

/// @brief One atlas page.
struct glyph_page {
  std::vector<uint8_t> rgba; ///< kPageSize^2 * 4; rgb white, glyph in alpha.
  bool dirty = true;         ///< Changed since the renderer last uploaded it.
};

/**
 * @brief A loaded TTF/OTF font in one rendering mode, with its glyph atlas.
 *
 * Glyphs are rasterized on first use. `sdf` glyphs are rasterized once at
 * `kSdfPixels`; `bitmap` glyphs once per requested pixel size.
 */
class font_face {
 public:
  /// @brief Parses @p ttf_bytes; null if they are not a usable font.
  static std::shared_ptr<font_face> load(std::vector<uint8_t> ttf_bytes, glyph_mode mode);
  ~font_face();

  glyph_mode mode() const { return mode_; }

  /// @brief Glyph @p codepoint at @p pixel_size (`bitmap`; ignored for
  ///        `sdf`). A codepoint the font lacks yields its missing glyph.
  const glyph& get(uint32_t codepoint, int pixel_size);

  /// @brief Ascent, descent (negative) and line gap at @p pixel_size.
  void vertical_metrics(int pixel_size, float& ascent, float& descent, float& line_gap) const;

  /// @brief Kerning between @p a and @p b at @p pixel_size, in pixels.
  float kerning(uint32_t a, uint32_t b, int pixel_size) const;

  /// @brief The raster size glyphs of @p font_px are taken from.
  int raster_size(float font_px) const;

  std::vector<glyph_page>& pages() { return pages_; }

 private:
  font_face() = default;
  bool place(int w, int h, int& x, int& y, int& page);

  struct impl;
  std::unique_ptr<impl> impl_;
  glyph_mode mode_ = glyph_mode::sdf;
  std::vector<glyph_page> pages_;
  std::unordered_map<uint64_t, glyph> glyphs_;
  // Shelf packer state of the last page.
  int shelf_x_ = 0, shelf_y_ = 0, shelf_h_ = 0;
};

/// @brief One glyph quad of laid-out text, in the box's local space
///        (box-centred, y down, world units).
struct laid_glyph {
  int page = 0;
  float x0 = 0, y0 = 0, x1 = 0, y1 = 0;
  float u0 = 0, v0 = 0, u1 = 0, v1 = 0;
};

/// @brief Layout parameters.
struct layout_options {
  float font_size = 16.0f; ///< Glyph size (em) in world units.
  float box_width = 0.0f;  ///< Wrap width; 0 = no wrapping.
  float box_height = 0.0f; ///< Lines whose bottom leaves the box are dropped; 0 = keep all.
  text_align align = text_align::left;
  int pixel_size = 16;     ///< On-screen em size in pixels (`bitmap` raster size).
};

/**
 * @brief Lays out UTF-8 @p utf8 in a box centred on the origin: lines start
 *        at its top edge, `'\n'` breaks, words wrap at the box width (a word
 *        longer than the box breaks between glyphs), kerning applied, each
 *        line aligned in the box. Invalid UTF-8 bytes become U+FFFD.
 */
std::vector<laid_glyph> layout_text(font_face& face, const std::string& utf8, const layout_options& options);

/// @brief Decodes UTF-8 (exposed for tests).
std::vector<uint32_t> decode_utf8(const std::string& utf8);

} // namespace bdg::genie::text
