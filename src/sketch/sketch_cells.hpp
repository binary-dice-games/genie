// MIT License © 2026 Binary Dice Games
/**
 * @file sketch_cells.hpp
 * @brief Sparse cell mask behind the sketch `CellShape` element
 *        (spec/32_sketch_layer/DESIGN.md section 3.2a): painted cells on an
 *        unbounded integer grid, stored in 16 x 16 chunks, with boundary
 *        tracing into outer rings and holes, row runs and a guarded flood fill.
 *
 * Pure C++ (no bison/wish dependency) so it is unit-testable on its own.
 */
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <unordered_map>
#include <vector>

namespace bdg::genie {

/// @brief Integer cell (or lattice point) coordinate.
struct cell_coord {
  int x = 0;
  int y = 0;

  friend bool operator==(const cell_coord& a, const cell_coord& b) { return a.x == b.x && a.y == b.y; }
};

/// @brief Horizontal run of painted cells `[x0, x1]` (inclusive) on row `y`.
struct cell_run {
  int y = 0;
  int x0 = 0;
  int x1 = 0;
};

/// @brief One closed boundary ring of a cell set, on the integer lattice.
///
/// Vertices are corners only (collinear points removed), in order. Outer rings
/// have positive `signed_area()` (the interior is on the left of each edge),
/// holes negative.
struct cell_contour {
  std::vector<cell_coord> vertices;
  bool hole = false;
};

/// @brief Raw chunk payload for serialization: 16 rows of 16 bits, row `r`
///        in `rows[r]`, bit `c` = column `c`.
struct cell_chunk_data {
  int cx = 0;
  int cy = 0;
  std::uint16_t rows[16] = {};
};

/**
 * @brief Sparse set of painted cells.
 *
 * Cell coordinates are `int16`-range (`+-32767`); out-of-range writes are
 * ignored and reported by `set()` returning false. Empty chunks are erased.
 */
class cell_set {
 public:
  static constexpr int kChunkSize = 16;
  static constexpr int kMaxCoord = 32767;

  /// @brief True if cell (x, y) is painted.
  bool get(int x, int y) const;

  /// @brief Paints (`on`) or erases cell (x, y).
  /// @return True if the cell's state changed; false if unchanged or out of range.
  bool set(int x, int y, bool on);

  /// @brief Number of painted cells.
  std::size_t count() const { return count_; }
  bool empty() const { return count_ == 0; }
  void clear();

  /// @brief Inclusive bounding box of painted cells; nullopt when empty.
  struct cell_bounds {
    int x0 = 0;
    int y0 = 0;
    int x1 = 0;
    int y1 = 0;
  };
  std::optional<cell_bounds> bounds() const;

  /// @brief Painted cells as horizontal runs, sorted by `y` then `x0`.
  std::vector<cell_run> runs() const;

  /// @brief Boundary rings (outer and holes) of the union of painted cells.
  ///
  /// Cells connect through edges only: cells touching at a corner give
  /// separate rings.
  std::vector<cell_contour> contours() const;

  /// @brief Flood fills the empty region containing (x, y).
  /// @param limit Maximum number of cells to return.
  /// @return The cells of the enclosed empty region (empty vector if (x, y)
  ///         is itself painted); nullopt if the region is not enclosed by
  ///         painted cells or exceeds @p limit.
  std::optional<std::vector<cell_coord>> flood_fill(int x, int y, std::size_t limit) const;

  /// @brief Chunks for serialization, sorted by (cy, cx).
  std::vector<cell_chunk_data> chunks() const;

  /// @brief Replaces one chunk (an all-zero chunk erases it).
  void set_chunk(const cell_chunk_data& chunk);

  friend bool operator==(const cell_set& a, const cell_set& b) { return a.chunks_equal(b); }

 private:
  struct chunk {
    std::uint16_t rows[16] = {};
    std::uint16_t count = 0;
  };

  static std::uint64_t key(int cx, int cy) {
    return (static_cast<std::uint64_t>(static_cast<std::uint32_t>(cx)) << 32) | static_cast<std::uint32_t>(cy);
  }

  bool chunks_equal(const cell_set& o) const;

  std::unordered_map<std::uint64_t, chunk> chunks_;
  std::size_t count_ = 0;
};

/// @brief Twice the signed area of a lattice ring (shoelace; positive for the
///        winding `cell_set::contours()` gives outer rings).
long long contour_signed_area2(const std::vector<cell_coord>& ring);

} // namespace bdg::genie
