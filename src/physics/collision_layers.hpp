// MIT License © 2026 Binary Dice Games
/**
 * @file collision_layers.hpp
 * @brief The project's collision layers: names of the bits physics filters
 *        contacts with (spec/11_physics/DESIGN.md's "Collision layers").
 */
#pragma once

#include <cstdint>
#include <set>
#include <string>
#include <vector>

namespace bdg::genie {

/// @brief What a shape is, and what it touches: Box2D's category and mask.
struct collision_filter {
  std::uint64_t category = 1; ///< The layer it is on.
  std::uint64_t mask = ~std::uint64_t{0};
  bool operator==(const collision_filter& o) const { return category == o.category && mask == o.mask; }
};

/**
 * @brief The layer names of the setting `"physics.layers"` and their bits.
 *
 * `Default` always exists: it holds tilemaps and everything that names no
 * layer. An unknown name is warned about once; as a body's layer it counts
 * as `Default`, in a list it is left out.
 */
class collision_layers {
 public:
  /// Layers a project may name, besides `Default`.
  static constexpr std::size_t kMaxLayers = 32;
  /// Ramp blocks, which bodies with a floor agent pass through.
  static constexpr std::uint64_t kRampBlocks = 0x2;
  /// In the mask of every shape, so that a cast meets those that touch nothing.
  static constexpr std::uint64_t kQuery = std::uint64_t{1} << 63;

  collision_layers() = default;
  /// @param names  In the order of their bits; those over `kMaxLayers` are
  ///               dropped with a warning.
  explicit collision_layers(const std::vector<std::string>& names);

  /// @brief The layers of the process-wide config (`"physics.layers"`).
  static collision_layers from_config();

  /// @brief The bit of layer @p name; that of `Default` for an empty or
  ///        unknown one.
  std::uint64_t category(const std::string& name);

  /// @brief The mask of the comma-separated layer @p names: everything when
  ///        empty, nothing (but casts) for `None`.
  std::uint64_t mask(const std::string& names);

 private:
  std::uint64_t find(const std::string& name); ///< 0, with a warning, when unknown.

  std::vector<std::string> names_;
  std::set<std::string> warned_;
};

} // namespace bdg::genie
