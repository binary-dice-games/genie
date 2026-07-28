// MIT License © 2026 Binary Dice Games
/**
 * @file animated_mesh_component.hpp
 * @brief genie::animated_mesh_component -- plays back a texture-atlas
 *        animation over an object's mesh, registered as
 *        "AnimatedMeshComponent" in the "genie" bison namespace.
 */
#pragma once

#include "src/assets/asset_manager.hpp"
#include "src/assets/atlas_asset.hpp"
#include "src/scene/component.hpp"

#include <memory>
#include <string>

namespace bdg::genie {

/**
 * @brief Selects and tints one texture-atlas animation, played back by
 * `animation_manager` (DESIGN.md §19) over an object's own `MeshComponent`
 * geometry.
 *
 * Attaches alongside a plain `mesh_component` (which still supplies the
 * quad/grid geometry -- `"grid_cols"`/`"grid_rows"`/`"width"`/`"height"`)
 * the same way `material_component` does, but is otherwise self-contained:
 * it resolves its own `atlas_asset` and carries its own tint, rather than
 * going through a shared `material_asset` (DESIGN.md §19.2 explains why --
 * in short, per-object animation playback state can't be a property of an
 * `asset_manager`-cached, name-shared asset).
 *
 * Fields (registered by `register_animated_mesh_component()`):
 *  - `"image"` (`std::string`, default `""`) -- a `"<atlas path>#<base
 *    name>"` reference (`atlas_asset.hpp`'s `split_atlas_reference()`), e.g.
 *    `"textures/demo.atlas#enemy"` -- naming the atlas and the base image
 *    name whose animation frames (`enemy_<anim>_<NN>` source files) this
 *    component plays back.
 *  - `"animation"` (`std::string`, default `""`) -- the selected animation's
 *    name (e.g. `"attack"`, from source files named `enemy_color_attack_01`
 *    etc.), a subset of `atlas_asset::animation_names(base_name())`. Empty
 *    means nothing plays. The Inspector shows this as a dropdown populated
 *    from the resolved atlas (DESIGN.md §19.4). Changing it restarts
 *    playback from frame 0 and re-fires `on_animation_start`/
 *    `"animation_start"`.
 *  - `"frame_rate"` (`float`, default `5.0`) -- playback speed, in frames
 *    per second. Values `<= 0` are treated as the default.
 *  - `"loop"` (`bool`, default `true`) -- `true` repeats the animation
 *    indefinitely; `false` plays it `"iterations"` times then holds the
 *    last frame and fires `on_animation_end`/`"animation_end"`.
 *  - `"iterations"` (`int32_t`, default `1`) -- number of full play-throughs
 *    before stopping, when `"loop"` is `false`. Ignored when looping.
 *  - `"playing"` (`bool`, default `true`) -- whether playback is actively
 *    advancing. Set to `false` to pause on the current frame.
 *  - `"color"` (`color4`, a single vector field -- see `src/math/DESIGN.md`,
 *    default `{1, 1, 1, 1}`) -- tint applied over the current frame's
 *    texture, mirroring `material_asset`'s own tint field.
 *
 * **Holds zero live playback state** -- no current frame index or elapsed
 * time is stored here, the same principle `trigger_component`/
 * `rigidbody_component` follow for their own live engine state.
 * `animation_manager` owns the id-keyed map from owning object to live
 * playback progress (DESIGN.md §19.3).
 */
class animated_mesh_component : public component {
 public:
  explicit animated_mesh_component(bison::dynamic&& base) : component(std::move(base)) {}

  /// @brief Manual `clone_ptr()` override so an `animated_mesh_component`
  ///        clone stays an `animated_mesh_component` (see `component`'s doc
  ///        comment). `resolved_atlas_` is intentionally not copied: it's a
  ///        lazy cache, not part of the component's data.
  bison::dynamic_ptr clone_ptr() const override {
    bison::dynamic_ptr result{std::make_shared<animated_mesh_component>(bison::dynamic{})};
    clone_into(*result);
    return result;
  }

  /// @brief Set the `"image"` reference and invalidate the cached
  ///        `atlas_asset` pointer -- mirrors `material_asset::set_image()`.
  void set_image(const std::string& reference, asset_manager& manager);

  /**
   * @brief The `atlas_asset` named by the part of `"image"` before `#`,
   *        resolving and caching it via @p manager on first access (or
   *        after `set_image()` changes `"image"`) -- mirrors
   *        `material_asset::resolved_atlas()` exactly, including its use of
   *        `asset_manager::load()` rather than `find()` (a freshly-set
   *        `"image"` reference has nothing else priming the cache).
   * @return The resolved asset, or `nullptr` if `"image"` is empty, has no
   *         `#`, or the atlas path doesn't resolve.
   */
  atlas_asset* resolved_atlas(asset_manager& manager);

  /// @brief The base image name (the part of `"image"` after `#`), e.g.
  ///        `"enemy"`. Empty if `"image"` is unset or malformed.
  std::string base_name() const;

  /// @brief The atlas path (the part of `"image"` before `#`). Empty if
  ///        `"image"` is unset or malformed.
  std::string atlas_path() const;

 private:
  std::shared_ptr<atlas_asset> resolved_atlas_;
};

/**
 * @brief Register `animated_mesh_component` as `"AnimatedMeshComponent"` in
 *        the `"genie"` bison namespace, with parent `"Component"_key`.
 *
 * Safe to call more than once (see `register_asset()`).
 */
void register_animated_mesh_component();

} // namespace bdg::genie
