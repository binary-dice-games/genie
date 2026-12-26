// MIT License © 2026 Binary Dice Games
/**
 * @file image_pivot_sync.hpp
 * @brief genie::sync_image_pivots() -- pushes each image-pivoted mesh's
 *        current atlas image pivot into its `sprite_component` once per
 *        frame (spec/27_sprite_sorting/DESIGN.md section 6.5).
 */
#pragma once

#include <cstddef>

namespace bdg::genie {

class asset_manager;
class localization_manager;
class scene;

/**
 * @brief For every `sprite_component` in @p sc's visible layers whose
 *        `"pivot_source"` is `"Image"`, resolves the atlas image the object
 *        currently shows and calls `sprite_component::set_image_pivot()` with
 *        that image's `atlas_image_entry::pivot` (which marks the object
 *        dirty for culling only when the effective pivot changes).
 *
 * The shown image is, in order:
 *  - with an `animated_sprite_component` whose frame the mesh does not show
 *    yet (not yet ticked): the first frame of the selected `"animation"`,
 *    else the base name, if it is itself an image of the atlas;
 *  - else the mesh's `current_image()` (the animation frame
 *    `animation_manager` set, or its own `"image"`; spec/42_sprite_surface).
 *
 * An image that does not resolve (atlas still loading, unknown name) leaves
 * the mesh's last pivot in place. This is the full pass; the frame loop runs
 * `sync_changed_image_pivots()`.
 */
void sync_image_pivots(scene& sc, asset_manager& am);

/**
 * @brief `sync_image_pivots()` (and `localize_mesh_image()`) for only the
 *        sprites queued on @p sc's visible layers, so an idle scene costs
 *        O(layers). Every sprite is synchronized again after an atlas loads or
 *        the language changes; one whose image does not resolve stays queued.
 *        Runs every frame in edit and play mode, before any Viewport culls.
 *
 * @param l10n  Null without localization.
 * @return The number of sprites synchronized.
 */
size_t sync_changed_image_pivots(scene& sc, asset_manager& am, const localization_manager* l10n);

} // namespace bdg::genie
