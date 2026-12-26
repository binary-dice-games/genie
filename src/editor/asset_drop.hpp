// MIT License © 2026 Binary Dice Games
/**
 * @file asset_drop.hpp
 * @brief Dropping an asset from the Assets panel onto the Scene view, the
 *        Hierarchy or the Layers panel's scene row creates an object for it.
 *
 * A `.prefab` becomes a linked instance (spec/24_prefabs). Every other asset
 * kind is described by an asset template: one JSON document per drag class,
 * an object_templates.hpp entry in which `{path}` is replaced by the asset's
 * reference and `{name}` by its image name or file stem. The built-in ones
 * are compiled in; a project's `editor/asset_templates/<drag class>.json`
 * replaces the built-in one, or adds a kind that has none
 * (spec/21_editor_ux/DESIGN.md section 16).
 */
#pragma once

#include "src/editor/object_templates.hpp"
#include "src/math/view_2d.hpp"

#include <array>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

namespace bdg::genie {

class context;

/// @brief What an Assets-panel tile's drag payload names.
struct dropped_asset {
  std::string asset_class; ///< Drag class, e.g. `"SoundAsset"`.
  std::string path;        ///< Resource path; `"<atlas>#<image>"` for an atlas image.
};

/// @brief Splits a `"GenieAsset"` payload, `"<drag class>|<path>"`.
/// @return nullopt when either half is empty or there is no `|`.
std::optional<dropped_asset> parse_asset_payload(std::string_view payload);

/// @brief The compiled-in template document of @p asset_class, or empty.
std::string builtin_asset_template_json(const std::string& asset_class);

/// @brief Whether dropping an @p asset_class tile creates something: a prefab,
///        or a kind with a built-in or project template. Cheap enough to call
///        each frame of a drag.
bool accepts_asset_drop(const std::filesystem::path& project_dir, const std::string& asset_class);

/**
 * @brief The template of @p asset, its placeholders filled in.
 *
 * The project's file is preferred; a malformed one is logged and the built-in
 * template used instead.
 * @return nullopt when the kind has no template.
 */
std::optional<object_template> load_asset_template(
    const std::filesystem::path& project_dir, const dropped_asset& asset);

/// @brief Where a dropped asset's object goes.
struct asset_drop_target {
  bison::key_t layer_key;          ///< The layer (the parent's, with one).
  std::optional<object_ref> parent; ///< Unset: the layer's top level.
  /// Position local to the parent; unset keeps the template's or prefab's.
  std::optional<std::array<float, 3>> position;
};

/**
 * @brief Creates the object of @p asset at @p target, as one undo step
 *        (with the package link it may need, `drop_link_scope`). The
 *        selection is left unchanged.
 *
 * An object given a position gets a `PoseComponent` if its template has none.
 *
 * @return The new object, or nullopt if the kind has no template, the target
 *         is a sketch or locked layer, or creating it failed.
 */
std::optional<object_ref> create_from_asset(
    context& ctx, bison::key_t scene_name, const dropped_asset& asset, const asset_drop_target& target);

/**
 * @brief Creates the object of @p asset where it is dropped onto the Scene
 *        view of @p scene_name.
 *
 * It becomes a child of the primary selected object when one of @p scene_name
 * is selected, else a top-level object of the editor's active layer, placed
 * under @p screen_point: the point is mapped to world space with the target
 * layer's view of @p base, then into the parent's local space. The selection
 * is left unchanged, so several assets can be dropped under one parent.
 *
 * @param base          The Scene view's on-screen base view.
 * @param screen_point  Drop point in screen pixels.
 * @return As create_from_asset().
 */
std::optional<object_ref> drop_asset_at(context& ctx, bison::key_t scene_name, const dropped_asset& asset,
    const view_2d& base, vec2 screen_point);

} // namespace bdg::genie
