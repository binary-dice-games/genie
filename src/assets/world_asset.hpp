// MIT License © 2026 Binary Dice Games
/**
 * @file world_asset.hpp
 * @brief genie::world_asset -- a baked `.world` file: the scenes of a world
 *        and where they lie (docs/worlds.md), registered as "WorldAsset".
 */
#pragma once

#include "src/assets/asset.hpp"
#include "src/baked/world_definition.hpp"

#include <filesystem>
#include <memory>
#include <mutex>

namespace bdg::genie {

/**
 * @brief A loaded world.
 *
 * Fields: `"path"` and `"revision"` (read-only, bumped on every content
 * change). The engine reads the immutable snapshot returned by `data()`;
 * every edit replaces it, so readers never see a half-edited world.
 *
 * Bison methods, for scripts and RMI clients, convert between a scene's own
 * coordinates and the world's: `scene_to_world`, `world_to_scene`,
 * `scene_at`, `world_bounds`, `scene_bounds`, `scenes_json`. Methods taking a
 * scene throw `std::runtime_error` if it is not in the world.
 */
class world_asset : public asset {
 public:
  explicit world_asset(bison::dynamic&& base) : asset(std::move(base)) {}

  bison::dynamic_ptr clone_ptr() const override {
    bison::dynamic_ptr result{std::make_shared<world_asset>(bison::dynamic{})};
    clone_into(*result);
    return result;
  }

  /// @brief Read a baked `.world`. @return false (keeping any previous
  ///        content) if unreadable or malformed.
  bool load_contents(const std::filesystem::path& resolved_path) override;

  /// @brief The current content; never null (empty until loaded).
  std::shared_ptr<const world_definition> data() const;

  /// @brief Replace the content and bump `"revision"`.
  void set_data(world_definition data);

  /// @brief Current `"revision"`; 0 until there is content.
  int32_t revision() const;

 private:
  void publish(world_definition data); ///< set_data() without the asset lock.

  mutable std::mutex data_mutex_;
  std::shared_ptr<const world_definition> data_ = std::make_shared<world_definition>();
};

void register_world_asset();

} // namespace bdg::genie
