// MIT License © 2026 Binary Dice Games
/**
 * @file shown_image.hpp
 * @brief genie::shown_image() -- the only code that turns a sprite into an
 *        atlas image (spec/64_directional_sprites/DESIGN.md section 3).
 */
#pragma once

#include "src/assets/atlas_asset.hpp"
#include "src/math/rect.hpp"
#include "src/math/vec2.hpp"
#include "src/scene/mesh_slicing.hpp"

#include <optional>
#include <string>

namespace bdg::genie {

class asset_manager;
class object;
class sprite_component;
struct view_2d;

/// @brief The image a sprite shows and the quad it shows it on. Pointers are
///        valid for the frame.
struct shown_sprite_image {
  const atlas_image_entry* entry = nullptr; ///< Null: nothing to show (yet).
  atlas_asset* atlas = nullptr;             ///< Null without a usable reference.
  const std::string* atlas_path = nullptr;
  /// The direction set, or null for one image: then it is the same in every
  /// view.
  const baked::atlas_set_record* set = nullptr;
  bool mirrored = false;  ///< Drawn mirrored left to right.
  vec2 size{0.0f, 0.0f};  ///< Local size: the image's, or the sprite's `"Manual"` one.
  vec2 pivot{0.5f, 0.5f}; ///< Normalized, as drawn, by `"pivot_source"`.
  /// The quad the sprite's own cells and pieces are laid out on: the
  /// simulation's (`sprite_component::width()`, `height()`, `pivot()`).
  vec2 own_size{0.0f, 0.0f};
  vec2 own_pivot{0.5f, 0.5f};

  explicit operator bool() const { return entry != nullptr; }

  /// @brief @p local, a rectangle of the sprite's own layout
  ///        (`sprite_component::local_cell_rect()`), on this image's quad.
  rect place(const rect& local) const;
  /// @brief @p piece of the sprite's own layout, on this image's quad. Its
  ///        corners keep their order; mirrored, its uvs run the other way.
  mesh_piece place(mesh_piece piece) const;
};

/**
 * @brief What @p sprite of @p owner shows now: the playing animation frame,
 *        else its own image. No string is built, hashed or searched while the
 *        names stay the same.
 *
 * Of a direction set, it is the image for the side that is seen
 * (`object::world_facing()`): by @p view, an unturned `layer_view()`, or
 * without one by the simulation, which looks north whatever any camera does
 * (section 4). `"Flat"` sprites turn with the ground, so every view shows
 * them like the simulation.
 * @param assets  Null: names written since the last call with a manager are
 *                not looked up.
 */
shown_sprite_image shown_image(
    const object& owner, sprite_component& sprite, asset_manager* assets, const view_2d* view = nullptr);

/// @brief The bounds, in @p sprite's local space, of everything it may show
///        in any view, or `std::nullopt` when that is its own quad.
std::optional<rect> shown_bounds(sprite_component& sprite);

/// @brief How many facings tell the directional art of @p obj, or of a child
///        that turns with it, apart: 8 or 16, or 0 without any. An atlas not
///        loaded yet does not count.
int directions_shown(const object& obj);

} // namespace bdg::genie
