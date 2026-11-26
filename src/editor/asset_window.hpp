// MIT License © 2026 Binary Dice Games
/**
 * @file asset_window.hpp
 * @brief genie::asset_window -- Unity-Project-Window-style asset browser,
 *        registered as "AssetWindow" in the "genie" bison namespace.
 */
#pragma once

#include "src/events/event.hpp"

#include <ui/forms/form.hpp>
#include <ui/ui_element.hpp>

#include "src/bison/bison_object.hpp"

#include <string>
#include <unordered_map>
#include <vector>

namespace bdg::genie {

class context;

/**
 * @brief Browses every file under the session's sandboxed `resource_dir` as
 * a thumbnailed tile, draggable onto a compatible Inspector field to set it
 * -- the fourth component of genie's editor (see `spec/09_editor/DESIGN.md`),
 * built on the generic drag-and-drop primitive added to wish's `Element`
 * base class for this iteration.
 *
 * Built the same way `hierarchy_window`/`inspector_window` are (`wish::form`,
 * a hardcoded JSON layout imported in `on_init()`, reading `genie::context`
 * directly in-process). Unlike them, it has no `editor_manager` event
 * subscriptions -- what's on disk isn't scene state, so nothing in the
 * enqueue-then-dispatch event flow (spec/09_editor/DESIGN.md's "Event delivery
 * is enqueue-only" section) is relevant here. A "Refresh" button re-scans
 * `resource_dir` on demand (there is no filesystem-watch mechanism), mirroring
 * `hierarchy_window`'s own manual-trigger Create/Remove buttons.
 *
 * ## Thumbnail resolution
 *
 * For each on-disk file `xxx` (excluding `*.thumbnail.png` sidecars, which
 * are never listed as their own row): (1) if `xxx` is itself an image file,
 * it is its own thumbnail; else (2) if a sibling `xxx.thumbnail.png` exists,
 * that is the thumbnail; else (3) a generic placeholder showing the file's
 * extension is shown instead (no icon-image pipeline exists in genie).
 *
 * ## Drag payload and the Inspector's scope cut
 *
 * Image files carry `"TextureAsset|<path>"`. A `"*.atlas"` texture-atlas
 * manifest (`src/toolchains/texture_atlas_toolchain.hpp`) is never shown as
 * a row of its own -- instead, `refresh_from_disk()` parses it and shows
 * one tile per contained logical image, captioned `"<image name>
 * (<atlas name>)"`, carrying `"AtlasImage|<atlas path>#<image name>"`
 * (`atlas_asset.hpp`'s `split_atlas_reference()` reference form) -- dropped
 * onto a `MaterialComponent`'s material's `"image"` field
 * (`inspector_window::on_material_image_dropped()`). The atlas's own packed
 * pages (`<stem>.albedo.<n>.png`/...) and per-image thumbnail crops
 * (`<stem>.thumbnails/*.png`) are excluded from the flat listing -- they're
 * atlas-internal data, not their own browsable assets. Other, non-image,
 * non-atlas files still browse/thumbnail but carry an empty drag class,
 * which `inspector_window::on_asset_dropped()` treats as a no-op drop.
 */
class asset_window : public wish::form {
 public:
  explicit asset_window(bison::dynamic&& base);
  ~asset_window() override = default;

 protected:
  void on_init() override;
  void on_event(bison::key_t widget_id, bison::key_t event_name, const bison::dynamic& payload) override;

 private:
  /// @brief One on-disk file discovered by `refresh_from_disk()`.
  struct asset_entry {
    /// Sandbox-relative path (forward slashes), e.g. `"textures/x.png"`.
    std::string relative_path;
    /// Just the filename, e.g. `"x.png"` -- used as the tile's caption.
    std::string filename;
    /// Sandbox-relative path of the image to show as this tile's thumbnail
    /// (either @ref relative_path itself, or a `.thumbnail.png` sidecar);
    /// empty means "no thumbnail available -- show a generic icon".
    std::string thumbnail_src;
    /// Drag payload's asset class (e.g. `"TextureAsset"`), or empty if this
    /// file has no assignable asset kind yet -- see the class doc comment's
    /// "Drag payload" section.
    std::string drag_class;
  };

  void refresh_from_disk(context& gs);
  /// @brief Rebuilds the folder tree, breadcrumb and tile view from
  ///        `entries_`, `current_folder_`, `filter_` and `tile_size_`.
  void rebuild_view(context& gs);
  /// @brief Folder an entry is listed in: its parent directory, or for an
  ///        atlas image (`"<atlas>#<name>"`) the atlas itself, shown as a
  ///        virtual folder.
  static std::string folder_of(const std::string& relative_path);
  /// @brief Instantiate @p klass in the `"wish"` namespace, stamp it with a
  ///        fresh `__wish_id` (registered in both `ctx().objects` and
  ///        `context::ui_objects`, tracked in `dynamic_widget_ids_`/
  ///        `dynamic_widget_paths_`), and return it. Same helper shape as
  ///        `inspector_window::stamp_widget()`.
  wish::ui_element_ptr stamp_widget(context& gs, bison::key_t klass, const std::string& path);
  /// @brief Resize the existing tiles to `tile_size_` in place. The size
  ///        slider fires `changed` on every drag step; rebuilding every
  ///        widget per step made the thumbnails flicker.
  void resize_tiles();

  /// One tile of the grid, kept so `resize_tiles()` can restyle it.
  struct tile_widgets {
    wish::ui_element_ptr box;
    wish::ui_element_ptr thumb;
    wish::ui_element_ptr caption;
    std::string caption_text; ///< Untruncated caption.
  };
  std::vector<tile_widgets> tiles_;

  wish::ui_element_ptr grid_ptr_; ///< WrapLayout of tiles
  wish::ui_element_ptr folders_ptr_; ///< folder tree pane
  wish::ui_element_ptr crumbs_ptr_; ///< breadcrumb HorizontalLayout
  bison::key_t window_id_;
  bison::key_t btn_refresh_id_;
  bison::key_t search_id_;
  bison::key_t size_id_;

  std::vector<asset_entry> entries_;
  /// Sandbox-relative folder shown in the tile view ("" = the root).
  std::string current_folder_;
  /// Search text: non-empty lists matching files from every folder.
  std::string filter_;
  /// Thumbnail edge in pixels (the size slider).
  int32_t tile_size_ = 64;
  /// Navigation targets (tree node, breadcrumb, folder tile) -> folder.
  std::unordered_map<bison::key_t, std::string, bison::key_t, bison::key_t> folder_targets_;

  /// See `inspector_window::dynamic_widget_ids_`/`dynamic_widget_paths_`'s
  /// doc comment -- same erase-then-repopulate lifecycle, every refresh.
  std::vector<bison::key_t> dynamic_widget_ids_;
  std::vector<std::string> dynamic_widget_paths_;
};

/**
 * @brief Register `asset_window` as `"AssetWindow"` in the `"genie"` bison
 *        namespace.
 *
 * Safe to call more than once (see `register_asset()`).
 */
void register_asset_window();

} // namespace bdg::genie
