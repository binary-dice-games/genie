// MIT License © 2026 Binary Dice Games
/**
 * @file volume_convert.hpp
 * @brief Converts a planar side-scroller into a volume scene played in the
 *        vertical plane (spec/55_side_view/DESIGN.md section 4, "Make Volume
 *        Scene").
 */
#pragma once

#include <functional>
#include <memory>
#include <optional>
#include <vector>

namespace bdg::genie {

class asset_manager;
class scene;

/**
 * @brief One conversion of a planar scene, and how to take it back.
 *
 * An object at `(x, y)` moves to `x`, depth 0, elevation `-y / h`; a tile
 * `(cx, cy)` becomes the facing (`south`) face of block `(cx, 0, -cy - 1)`;
 * cameras look from the side, and the scene becomes a `Volume` scene with a
 * `Vertical` physics plane. `h`, the scene's `"level_height"`, is the cell
 * height of its first tilemap (the current value without one). The drawing and
 * the physics of the converted scene match the planar one.
 */
class volume_conversion {
 public:
  /// @brief Converts @p sc.
  /// @param assets  Resolves tilesets for their cell size; may be null.
  /// @param top_down  The scene is seen from above: positions and tiles stay
  ///        where they are, on the floor; only the scene and its tilemaps
  ///        become volumes. Otherwise it is a side-scroller (above).
  /// @return `std::nullopt`, changing nothing, if @p sc is already a volume
  ///         scene or holds a tilemap that is not orthogonal.
  static std::optional<volume_conversion> apply(scene& sc, asset_manager* assets, bool top_down = false);

  /// @brief Restores the planar scene. Call at most once.
  void revert();

 private:
  std::vector<std::function<void()>> undo_;
};

} // namespace bdg::genie
