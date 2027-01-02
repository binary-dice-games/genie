// MIT License © 2026 Binary Dice Games
/**
 * @file sprite_item.hpp
 * @brief genie::sprite_item -- what drawing one sprite needs, kept by its
 *        layer between frames (spec/66_performance_and_cleanup_review REN-3).
 */
#pragma once

#include "src/math/color.hpp"
#include "src/math/transform2d.hpp"
#include "src/math/vec2.hpp"
#include "src/scene/mesh_slicing.hpp"
#include "src/scene/shown_image.hpp"

#include <cstdint>
#include <string>

namespace bdg::genie {

class asset_manager;
class object;
class sprite_component;
struct view_2d;

/// @brief Where a sprite stands and how it is ordered: read from its object
///        and the object's ancestors when it is indexed, so again after every
///        `layer::mark_dirty()`.
struct item_placement {
  object* obj = nullptr;
  object* root = nullptr;      ///< `group_root()`.
  transform2d draw;            ///< `object::draw_transform()`.
  vec2 floor{0.0f, 0.0f};      ///< The pose's `"sort_offset"`.
  float height = 0.0f;         ///< `placed_height()`.
  vec2 root_point{0.0f, 0.0f}; ///< The root's `sort_point()`.
  std::int32_t root_order = 0; ///< The root pose's `"sort_order"`; see `read_order()`.
  std::uint32_t root_id = 0;
  /// The root's sort point depends on the view (a tile sprite): ask
  /// `group_key()`.
  bool root_turns = false;
  bool ordered = false; ///< `root_order` was read.
};

/// @brief What the sprite shows: read when it is drawn and something changed
///        it since (`layer::queue_sprite_sync()`).
struct item_surface {
  sprite_component* sprite = nullptr; ///< Null: the object has none (any more).
  shown_sprite_image shown;
  color4 tint{1.0f, 1.0f, 1.0f, 1.0f};
  float emissive = 0.0f;
  float width = 0.0f; ///< Of what is shown.
  int32_t cells = 0;
  /// The only cell's piece as shown; of several cells ask `cell_piece()`.
  mesh_piece piece;
  bool flat = false;
  float depth = 0.0f; ///< `sprite_component::ground_depth()`.
  bool casts = false;
  bool receives = true;
  bool custom_shader = false; ///< Names a shader: ask `resolved_shader()`.
  bool has_video = false;     ///< The image comes from its video.
  /// Names no image, and no animation or video gives it one: an area in its
  /// tint (spec/42_sprite_surface section 3.1).
  bool plain = false;
  bool has_occluder = false;
};

/// @brief One sprite to draw (`layer::surfaced_item()`): what its layer keeps
///        of it, valid until the layer changes.
struct sprite_item {
  const item_placement& at;
  const item_surface& surface;
};

/// @brief Reads @p obj's placement from its fields, all but `root_order`.
item_placement read_placement(object& obj);

/// @brief Reads `root_order`, for sprites in view only: reading a field that
///        was never set stores its default in the object, about 200 bytes.
void read_order(item_placement& at);

/// @brief Reads what the sprite of @p obj shows in @p view.
item_surface read_surface(object& obj, asset_manager& assets, const view_2d& view);

/// @brief The first thing in which @p kept differs from @p now, or empty.
std::string difference(const item_placement& kept, const item_placement& now);
std::string difference(const item_surface& kept, const item_surface& now);

/// @brief Whether drawing compares every kept item with one read anew and
///        throws `std::logic_error` when they differ: something was written
///        without telling the layer (`component::note_field_write()`). Slow;
///        on in the tests. Starts as the environment variable
///        `GENIE_CHECK_SPRITE_ITEMS` says.
bool checks_sprite_items();
void set_checks_sprite_items(bool on);

} // namespace bdg::genie
