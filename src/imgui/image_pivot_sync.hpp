// MIT License © 2026 Binary Dice Games
/**
 * @file image_pivot_sync.hpp
 * @brief genie::sync_image_pivots() -- pushes each image-pivoted mesh's
 *        current atlas image pivot into its `mesh_component` once per
 *        frame (spec/27_sprite_sorting/DESIGN.md section 6.5).
 */
#pragma once

namespace bdg::genie {

class animation_manager;
class asset_manager;
class scene;

/**
 * @brief For every `mesh_component` in @p sc's visible layers whose
 *        `"pivot_source"` is `"Image"`, resolves the atlas image the object
 *        currently shows and calls `mesh_component::set_image_pivot()` with
 *        that image's `atlas_image_entry::pivot` (which marks the object
 *        dirty for culling only when the effective pivot changes).
 *
 * The shown image is, in order:
 *  - with an `animated_mesh_component`: @p anim_mgr's current frame for the
 *    object; when it has none (edit mode, not yet ticked) the first frame
 *    of the selected `"animation"`; else the base name, if it is itself an
 *    image of the atlas;
 *  - else with a `material_component`: its material's `"image"`.
 *
 * An image that does not resolve (atlas still loading, unknown name) leaves
 * the mesh's last pivot in place. Runs every frame in edit and play mode,
 * before any Viewport culls the scene.
 *
 * @param anim_mgr  May be null (no animation support): animated meshes then
 *                  use the first frame / base name.
 */
void sync_image_pivots(scene& sc, asset_manager& am, const animation_manager* anim_mgr);

} // namespace bdg::genie
