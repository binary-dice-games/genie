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

/// @brief Resolutions a preview is stored at: full, half, quarter and eighth
///        size (`scene_preview_level_file()`).
inline constexpr int kScenePreviewLevels = 4;

/// @brief What a scene preview shows.
struct scene_preview_info {
  rect area{};                          ///< In the scene's map coordinates.
  world_plane plane = world_plane::floor; ///< The plane `area` is on.
  /// Size in pixels of the file it was read from; not stored with the info.
  int width = 0;
  int height = 0;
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

// ── Smaller versions ─────────────────────────────────────────────────────────

/// @brief File of the preview @p file at 1 / 2^@p level of its size:
///        `<scene>.preview.png`, `<scene>.preview.2.png`, `.4.png`, `.8.png`.
std::string scene_preview_level_file(const std::string& file, int level);

/// @brief Whether @p path is a scene preview, of any size.
bool is_scene_preview_file(const std::string& path);

/// @brief A side of @p full pixels at 1 / 2^@p level of its size, rounded up.
constexpr int scene_preview_level_size(int full, int level) {
  return (full + (1 << level) - 1) >> level;
}

/// @brief The smallest version stored of a @p width x @p height preview: a
///        small one is not worth splitting up.
int scene_preview_max_level(int width, int height);

/// @brief Half-size copy of an RGBA8 image, for the next level; @p width and
///        @p height (at least 1) become its size, rounded up.
std::vector<uint8_t> halve_scene_preview(const std::vector<uint8_t>& rgba, int& width, int& height);

} // namespace bdg::genie
