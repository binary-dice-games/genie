// MIT License © 2026 Binary Dice Games
/**
 * @file tile_sprite_component.hpp
 * @brief genie::tile_sprite_component -- upright tile art that moves freely
 *        with its object, registered "TileSpriteComponent"
 *        (spec/56_scene_grid/DESIGN.md section 3.5).
 *
 * A `tilemap_component` subclass, in C++ and in bison: it keeps the tile
 * storage, tileset, pages, playback, color, emissive, mirroring and stamp
 * rules of `TilemapComponent` (fields and methods are inherited), and
 * differs in placement:
 * - Never snapped to the scene grid: its cell is the tileset's tile size,
 *   and it moves, rotates and scales smoothly with its pose. It takes its
 *   slice from its object's depth coordinate like any object (3.3).
 * - Its tiles stand upright (`flat_on_ground()` is false) and it holds no
 *   walls, ramps or upper levels. With `"sort_per_tile"` off (the default for a new one) it
 *   is one card standing on the bottom edge of its tiles, sorted as one
 *   object; on, each tile stands on its own row, as an upright map did
 *   before (an old `"ground_orientation": "Upright"` map loads as one).
 * - Its collision tiles are added to the object's rigidbody when it has one
 *   (they move with it), else to a static body at its pose in its slice's
 *   physics world (`physics_manager`).
 * - Each one animates on its own clock, like an `AnimatedSpriteComponent`,
 *   instead of the session clock maps share: a page starts at its first
 *   frame when it is shown, and `play()`, `pause()`, `resume()` and `stop()`
 *   control it (spec/45_animated_tilemap/DESIGN.md section 3.2). A page is
 *   an animation; its name is the animation's name.
 *
 * It reports `"TilemapComponent"` as its `component::alias_class()`, so the
 * renderer, tile tools, occluders and other `TilemapComponent` lookups find
 * it; code that must tell them apart checks `tilemap_component::tile_sprite()`.
 */
#pragma once

#include "src/scene/tilemap_component.hpp"

namespace bdg::genie {

class tile_sprite_component : public tilemap_component {
 public:
  explicit tile_sprite_component(bison::dynamic&& base) : tilemap_component(std::move(base)) {
    tile_sprite_ = true;
  }

  /// @brief Keeps a clone a `tile_sprite_component` (see
  ///        `bison::cloneable_dynamic`).
  bison::dynamic_ptr clone_ptr() const override {
    bison::dynamic_ptr result{std::make_shared<tile_sprite_component>(bison::dynamic{})};
    clone_into(*result);
    return result;
  }

  bison::key_t alias_class() const override { return bison::key_t{"TilemapComponent"}; }

  // ── Playback ───────────────────────────────────────────────────────────
  // Written to the "page", "loop" and "playing" fields; `animation_manager`
  // applies them on its next tick.

  /// @brief `"speed"`: multiplies every tile's own frame rate; 0 (or less)
  ///        holds the frame.
  float speed() const {
    return cached_field_or<float>(*this, speed_field_, bison::key_t{"speed"}, 1.0f);
  }
  /// @brief `"iterations"`: times a page plays before it ends when `"loop"`
  ///        is off (at least 1).
  std::int32_t iterations() const {
    return cached_field_or<std::int32_t>(*this, iterations_field_, bison::key_t{"iterations"}, 1);
  }

  /**
   * @brief Plays page @p page from its first frame, also when it is already
   *        the one playing.
   * @param page  The page (or direction set, `page_sets()`) to show;
   *        nullopt keeps the current one. An unknown
   *        page changes nothing and logs a warning.
   * @param loop  Sets `"loop"`; nullopt leaves it.
   */
  void play(const page_ref& page = std::nullopt, std::optional<bool> loop = std::nullopt);

  /// @brief Freezes the current frame.
  void pause();

  /// @brief Continues from where `pause()` or `stop()` left the page.
  void resume();

  /// @brief Stops on the page's first frame, without an end event.
  void stop();

  /// @brief False while paused or stopped, and once a page with `"loop"` off
  ///        has played through.
  bool is_playing() const { return playing() && !playback_finished(); }

 private:
  mutable bison::field* speed_field_ = nullptr;
  mutable bison::field* iterations_field_ = nullptr;
};

/// @brief Registers `"TileSpriteComponent"` (parent `"TilemapComponent"`) in
///        the `"genie"` namespace. Call after `register_tilemap_component()`.
void register_tile_sprite_component();

} // namespace bdg::genie
