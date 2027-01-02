// MIT License © 2026 Binary Dice Games
/**
 * @file slice_grid.hpp
 * @brief The cells a `.meta` `"slices"` entry cuts an image into, shared by
 *        the atlas and tileset toolchains.
 */
#pragma once

namespace bdg::genie::toolchains {

/// @brief A grid of equal cells over an image, in pixels.
struct slice_grid {
  int w = 0, h = 0;               ///< Size of a cell (`"tile_size"`).
  int offset_x = 0, offset_y = 0; ///< Corner of the first cell (`"offset"`).
  int gap_x = 0, gap_y = 0;       ///< Pixels left out between cells (`"spacing"`).

  int cols(int image_w) const { return count(image_w, w, offset_x, gap_x); }
  int rows(int image_h) const { return count(image_h, h, offset_y, gap_y); }
  int x_of(int col) const { return offset_x + col * (w + gap_x); }
  int y_of(int row) const { return offset_y + row * (h + gap_y); }

  /// @brief Can an image of this size be cut? Without an offset and spacing
  ///        the cells must cover it exactly, which catches a wrong tile size;
  ///        with one, at least one cell must fit.
  bool fits(int image_w, int image_h) const {
    if (!offset_x && !offset_y && !gap_x && !gap_y)
      return image_w % w == 0 && image_h % h == 0;
    return cols(image_w) > 0 && rows(image_h) > 0;
  }

 private:
  static int count(int size, int cell, int offset, int gap) {
    return size < offset + cell ? 0 : (size - offset + gap) / (cell + gap);
  }
};

} // namespace bdg::genie::toolchains
