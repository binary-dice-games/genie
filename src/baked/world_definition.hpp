// MIT License © 2026 Binary Dice Games
/**
 * @file world_definition.hpp
 * @brief A world: which scenes make it up and where each one lies
 *        (docs/worlds.md). The JSON `.world` source, the binary baked
 *        `.world` and the conversions between world and scene coordinates.
 *        Shared by the "world" toolchain, the engine and the editor.
 */
#pragma once

#include "src/math/rect.hpp"
#include "src/math/vec2.hpp"
#include "src/math/vec3.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace bdg::genie {

/// @brief Version of the baked `.world` format.
inline constexpr uint32_t kWorldFormatVersion = 1;

/// @brief Smallest width and height of a scene's bounds.
inline constexpr float kMinWorldSceneSize = 1.0f;

/// @brief The plane a world's map shows.
enum class world_plane {
  floor, ///< Map (x, y) is the ground's (x, y): top-down games.
  side,  ///< Map (x, y) is (x, -z): side-scrollers with height along z.
};

/**
 * @brief One rectangle of a world's map: a scene's bounds.
 *
 * `position` and `size` are in world map units, y down. `origin` is the
 * scene's own map point lying at the rectangle's top-left corner, so a scene
 * keeps its local coordinates wherever its rectangle is.
 */
struct world_scene {
  std::string scene; ///< Resource path of the `.scene`; empty: none assigned yet.
  std::string name;  ///< Optional label; label() falls back to the scene's file name.
  vec2 position{};
  vec2 size{};
  vec2 origin{};

  bool operator==(const world_scene&) const = default;

  /// @brief The rectangle on the world's map.
  rect world_bounds() const { return {position, position + size}; }
  /// @brief The same rectangle in the scene's own map coordinates.
  rect local_bounds() const { return {origin, origin + size}; }
  /// @brief World map point of the scene map point @p local.
  vec2 to_world(vec2 local) const { return local - origin + position; }
  /// @brief Inverse of `to_world()`.
  vec2 to_local(vec2 world) const { return world - position + origin; }
  /// @brief `name`, else the scene's file name, else "(no scene)".
  std::string label() const;
};

/// @brief The content of a `.world`.
struct world_definition {
  world_plane plane = world_plane::floor;
  /// Editor snapping step of positions and sizes, in world units; 0: none.
  float grid = 32.0f;
  std::vector<world_scene> scenes; ///< Later ones are drawn, and picked, on top.

  bool operator==(const world_definition&) const = default;

  /// @brief Index of the entry showing @p scene, or nullopt.
  std::optional<size_t> find(const std::string& scene) const;
  /// @brief Topmost entry containing the map point @p map. Rectangles own
  ///        their left and top edges, not their right and bottom ones, so
  ///        scenes sharing an edge never both match.
  std::optional<size_t> at(vec2 map) const;

  /// @brief The map point of the 3D point @p p (`world_plane`), in either
  ///        space.
  vec2 map_point(const vec3& p) const;
  /// @brief @p p with its map coordinates replaced by @p map; the axis off
  ///        the map is kept.
  vec3 with_map_point(const vec3& p, vec2 map) const;

  /// @brief World position of @p local, a point in @p scene's coordinates;
  ///        nullopt if the scene is not in this world.
  std::optional<vec3> scene_to_world(const std::string& scene, const vec3& local) const;
  /// @brief Inverse of `scene_to_world()`.
  std::optional<vec3> world_to_scene(const std::string& scene, const vec3& world) const;
};

/**
 * @brief Parse and validate a `.world` JSON document: `{"plane": "Floor" |
 *        "Side", "grid": 32, "scenes": [{"scene", "name", "position": [x, y],
 *        "size": [w, h], "origin": [x, y]}]}`.
 * @throws std::runtime_error naming the offending entry: a bad type, a size
 *         below `kMinWorldSceneSize`, or a scene listed twice.
 */
world_definition world_from_json(const std::string& text);

/// @brief The JSON source of @p world, with stable field order.
std::string world_to_json(const world_definition& world);

/// @brief The baked `.world` bytes of @p world.
std::vector<uint8_t> encode_world(const world_definition& world);

/// @brief Inverse of `encode_world()`.
/// @throws baked::baked_error on a bad or stale file.
world_definition decode_world(const uint8_t* bytes, size_t size);

} // namespace bdg::genie
