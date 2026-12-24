// MIT License © 2026 Binary Dice Games
/**
 * @file scene_preview.hpp
 * @brief Scene previews: the screenshot of a whole scene saved beside it as
 *        `<path>.preview.png`, shown in the World panel and around the edited
 *        scene in the viewport (docs/worlds.md).
 *
 * The PNG carries the part of the scene it shows, in the scene's own map
 * coordinates, so it can be placed on a world's map whatever the scene's
 * bounds are. `thumbnail_generator::request_preview()` renders it.
 */
#pragma once

#include "src/baked/world_definition.hpp"
#include "src/math/rect.hpp"

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace bdg::genie {

class scene;

/// @brief Appended to a scene's path to name its preview.
inline constexpr const char* kScenePreviewSuffix = ".preview.png";

/// @brief Longest edge of a preview, in pixels.
inline constexpr int kMaxPreviewPixels = 2048;

/// @brief What a scene preview shows.
struct scene_preview_info {
  rect area{};                          ///< In the scene's map coordinates.
  world_plane plane = world_plane::floor; ///< The plane `area` is on.
};

/// @brief The map plane @p sc is played on: `side` with vertical physics.
world_plane scene_plane(const scene& sc);

/**
 * @brief Map-plane bounds of what @p sc shows in the world: sprites, texts
 *        and tilemaps of its visible layers. Screen-space layers (a HUD) and
 *        parallax layers do not count, having no fixed place.
 * @return nullopt if there is nothing. Sizes that come from an image count
 *         only once it is loaded.
 */
std::optional<rect> scene_content_bounds(scene& sc, world_plane plane);

/// @brief @p png with @p info stored in a text chunk; empty if @p png is not
///        a PNG.
std::vector<uint8_t> tag_scene_preview(const std::vector<uint8_t>& png, const scene_preview_info& info);

/// @brief The info `tag_scene_preview()` stored in the file @p png, or
///        nullopt if it is missing, unreadable or untagged.
std::optional<scene_preview_info> read_scene_preview_info(const std::filesystem::path& png);

} // namespace bdg::genie
