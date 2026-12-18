// MIT License © 2026 Binary Dice Games
/**
 * @file vision_memory.hpp
 * @brief genie::vision_memory -- the per-cell state of one vision map
 *        (spec/52_visibility/DESIGN.md section 3.5): sparse 16 x 16 chunks of
 *        visible, explored, last-seen and illuminated. Pure data.
 */
#pragma once

#include "src/math/tile_grid.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <map>
#include <utility>

namespace bdg::genie {

/// @brief One cell of a vision map.
struct vision_cell {
  uint8_t visible = 0;     ///< Fraction of the cell seen now, 0-255.
  uint8_t explored = 0;    ///< 255 once seen.
  uint8_t illuminated = 0; ///< Light level, 0-255.
  double last_seen = -1.0; ///< Vision clock; negative: never.

  bool empty() const { return visible == 0 && explored == 0 && illuminated == 0 && last_seen < 0.0; }
};

/**
 * @brief Sparse per-cell vision state.
 *
 * Recency is not stored: it follows from `last_seen` and the clock, so a
 * cell that stops being seen costs nothing afterwards.
 */
class vision_memory {
 public:
  using chunk = std::array<vision_cell, kTileChunkSize * kTileChunkSize>;
  using chunk_key = std::pair<int32_t, int32_t>;

  /// @brief Vision clock in game seconds, advanced by `vision_manager`.
  double clock = 0.0;
  /// @brief Seconds for recency to fall from 1 to 0.
  float memory_time = 30.0f;

  vision_cell get(tile_coord c) const {
    const auto it = chunks_.find(key_of(c));
    return it == chunks_.end() ? vision_cell{} : it->second[index_of(c)];
  }

  /// @brief Writes @p value, bumping `revision()` when it differs.
  void set(tile_coord c, const vision_cell& value) {
    const auto key = key_of(c);
    auto it = chunks_.find(key);
    if (it == chunks_.end()) {
      if (value.empty()) {
        return;
      }
      it = chunks_.emplace(key, chunk{}).first;
    }
    vision_cell& cell = it->second[index_of(c)];
    if (cell.visible != value.visible || cell.explored != value.explored || cell.illuminated != value.illuminated) {
      ++revision_;
    }
    cell = value;
  }

  /// @brief 1 while visible, then falling to 0 over `memory_time`; 0 for a
  ///        cell never seen.
  float recency(const vision_cell& c) const {
    if (c.visible > 0) {
      return 1.0f;
    }
    if (c.last_seen < 0.0 || memory_time <= 0.0f) {
      return 0.0f;
    }
    return std::clamp(1.0f - static_cast<float>((clock - c.last_seen) / memory_time), 0.0f, 1.0f);
  }

  const std::map<chunk_key, chunk>& chunks() const { return chunks_; }

  /// @brief Calls `fn(cell_coord, cell)` for every non-empty cell.
  template <typename Fn>
  void for_each(Fn&& fn) const {
    for (const auto& [key, cells] : chunks_) {
      for (int32_t i = 0; i < static_cast<int32_t>(cells.size()); ++i) {
        const vision_cell& c = cells[static_cast<size_t>(i)];
        if (!c.empty()) {
          fn(tile_coord{key.first * kTileChunkSize + i % kTileChunkSize,
                 key.second * kTileChunkSize + i / kTileChunkSize},
              c);
        }
      }
    }
  }

  void clear() {
    chunks_.clear();
    ++revision_;
  }

  /// @brief Changes whenever a visible/explored/illuminated byte does.
  uint64_t revision() const { return revision_; }

 private:
  static chunk_key key_of(tile_coord c) { return {floor_div(c.x, kTileChunkSize), floor_div(c.y, kTileChunkSize)}; }
  static size_t index_of(tile_coord c) {
    const int32_t x = c.x - floor_div(c.x, kTileChunkSize) * kTileChunkSize;
    const int32_t y = c.y - floor_div(c.y, kTileChunkSize) * kTileChunkSize;
    return static_cast<size_t>(y * kTileChunkSize + x);
  }

  std::map<chunk_key, chunk> chunks_;
  uint64_t revision_ = 1;
};

} // namespace bdg::genie
