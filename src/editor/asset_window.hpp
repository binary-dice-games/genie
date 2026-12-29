// MIT License © 2026 Binary Dice Games
/**
 * @file asset_window.hpp
 * @brief genie::asset_window -- Unity-Project-Window-style asset browser,
 *        registered as "AssetWindow" in the "genie" bison namespace.
 */
#pragma once

#include "src/source_tree/source_tree.hpp"
#include "src/editor/editor_ui_util.hpp"
#include "src/events/event.hpp"

#include <ui/forms/form.hpp>
#include <ui/ui_element.hpp>

#include "src/bison/bison_object.hpp"

#include <atomic>
#include <filesystem>
#include <memory>
#include <optional>
#include <map>
#include <string>
#include <unordered_map>
#include <utility>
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
 * `resource_dir` on demand (there is no filesystem-watch mechanism) and bakes
 * the source assets added or changed outside the editor, which then appear. The scan
 * runs on a worker thread without the session lock; only the first one, in
 * `on_init()`, is waited for. A rebuild of the view keeps the widgets of the
 * files and folders that are still listed.
 *
 * ## Thumbnail resolution
 *
 * For each on-disk file `xxx` (excluding `*.thumbnail.png` sidecars, which
 * are never listed as their own row): (1) if `xxx` is itself an image file,
 * it is its own thumbnail; else (2) if a sibling `xxx.thumbnail.png` exists,
 * that is the thumbnail (written by `asset_processor` for fonts,
 * rendered lazily by `thumbnail_generator` for scenes (all of the scene) and
 * prefabs, or hand-made; spec/13_asset_toolchains/DESIGN.md "Thumbnails"); else (3) a
 * generic placeholder showing the file's type icon.
 *
 * ## Drag payload and the Inspector's scope cut
 *
 * Image files carry `"TextureAsset|<path>"`. A `"*.atlas"` texture-atlas
 * manifest (`src/toolchains/texture_atlas_toolchain.hpp`) is never shown as
 * a row of its own -- instead, `refresh_from_disk()` parses it and shows
 * one tile per contained logical image, captioned `"<image name>
 * (<atlas name>)"`, carrying `"AtlasImage|<atlas path>#<image name>"`
 * (`atlas_asset.hpp`'s `split_atlas_reference()` reference form) -- dropped
 * onto a `SpriteComponent`'s `"image"` slot (spec/42_sprite_surface). A
 * direction set (spec/64_directional_sprites) is one folder tile with its
 * images inside; dragging the tile assigns the set. The atlas's own packed
 * pages (`<stem>.albedo.<n>.png`/...) and per-image thumbnail crops
 * (`<stem>.thumbnails/*.png`) are excluded from the flat listing -- they're
 * atlas-internal data, not their own browsable assets. Other, non-image,
 * non-atlas files still browse/thumbnail but carry an empty drag class,
 * which `inspector_window::on_asset_dropped()` treats as a no-op drop.
 */
class asset_window : public wish::form {
 public:
  /// @brief Queues an offscreen render of scene/prefab @p rel_path when it has
  ///        no up-to-date thumbnail and its `.meta` does not opt out (see
  ///        `thumbnail_wanted()`). No-op without a renderer to draw it.
  static void request_thumbnail(context& gs, const std::string& rel_path);

  /**
   * @brief Run the import in @p owner (a `.meta` relative to the source
   *        directory) again as a background rebuild of the open Assets panel
   *        (spec/65_import_pipeline section 8).
   * @param discard_edits Drop hand edits of the files it generates.
   * @return false when no Assets panel is open to run it.
   */
  static bool reimport(context& gs, const std::string& owner, bool discard_edits);

  /// @brief Whether the disk is being scanned in the background (tests).
  bool scanning() const;

  explicit asset_window(bison::dynamic&& base);
  ~asset_window() override;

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
    /// The folder listing it, when that is not `folder_of(relative_path)`:
    /// the direction set of an atlas image (`image_sets_`).
    std::string folder{};
    /// Tooltip lines with the description and tags of its `.info` (spec/31).
    std::string info_tip{};
    /// Its description and tags in lower case, for the search.
    std::string info_search{};
  };
  struct disk_state;
  struct background_scan;

  /// @brief Lists the assets under @p resource_dir, with their `.info` from
  ///        @p sources (may be empty). Takes time, but no lock.
  /// @return nullopt if the file system failed (logged).
  static std::optional<disk_state> scan_disk(
      const std::filesystem::path& resource_dir, const source_tree& sources);
  /// @brief Show what scan_disk() found, and request its missing thumbnails.
  void show_disk(context& gs, disk_state&& found);
  /// @brief Scan the disk on a worker thread, then show it. During a scan,
  ///        another one follows it.
  void refresh_from_disk(context& gs);
  /// What a "Rebuild" menu entry reruns the asset toolchains on; `modified`
  /// is the "Bake Changes" button (`editor_manager::unbaked_assets()`).
  /// `reimport` forces the import behind the selected asset, `owner` and
  /// `owner_discard` the one in `pending_meta_`; `stale_imports` bakes only
  /// what is stale, if any import is. `stale` (the Refresh button) bakes what
  /// is new or changed, and reloads the assets only if that was anything.
  enum class rebuild_scope {
    selected, folder, type, all, modified, meta, reimport, owner, owner_discard, stale_imports, stale
  };
  /// @brief Reruns the asset toolchains (`genie_asset_processor`, forced unless @p scope is a stale one) on
  ///        the chosen part of the source-asset tree, writing into the
  ///        sandbox, then reloads the loaded assets and rescans the disk --
  ///        resyncing with source files changed outside the editor. Logs a
  ///        warning and does nothing when the session has no source
  ///        directory or processor.
  ///
  /// The processor runs on a worker thread so the UI never blocks; the
  /// toolbar's progress bar tracks it and the reload happens when it ends.
  /// Only one rebuild runs at a time (a second request logs and is ignored).
  void rebuild(context& gs, rebuild_scope scope);
  /// @brief Assets awaiting a bake, as one string: the view is rebuilt when
  ///        it changes.
  std::string unbaked_signature(context& gs) const;
  /// @brief Whether a rebuild is currently running.
  bool rebuild_running() const;
  /// @brief Reveals `asset_source_location()` of the selected asset (or the current
  ///        folder when none is selected) in the OS file manager.
  void show_in_explorer(context& gs);
  /// @brief Updates the folder tree, breadcrumb and tile view to `entries_`,
  ///        `current_folder_`, `filter_` and `tile_size_`. What is still
  ///        listed keeps its widgets.
  void rebuild_view(context& gs);
  /// @brief Folder an entry is listed in: its parent directory, or for an
  ///        atlas image (`"<atlas>#<name>"`) the atlas itself, shown as a
  ///        virtual folder.
  /// @brief Save the Hierarchy object a drop @p payload names as a new
  ///        prefab in @p folder (spec/24_prefabs).
  void create_prefab_from_drop(context& gs, const std::string& folder, const bison::dynamic& payload);
  /// @brief Fill the right-click Rename/Delete menu of file @p path's tile,
  ///        which is opening.
  void fill_tile_menu(context& gs, const std::string& path);
  /// @brief The "+" menu and the tile menu's actions (asset_files.hpp).
  void create_new_asset(context& gs, const std::string& type);
  void rename_file(context& gs, std::string path, const std::string& name);
  void delete_file(context& gs, std::string path);
  /// @brief Rescan, then bake the asset of @p meta (source-relative).
  void bake_new_meta(context& gs, const std::string& meta);
  static std::string folder_of(const std::string& relative_path);
  /// @brief The folder @p entry is listed in.
  static std::string folder_of(const asset_entry& entry) {
    return entry.folder.empty() ? folder_of(entry.relative_path) : entry.folder;
  }

  /// @brief A direction set (spec/64_directional_sprites), listed as a folder
  ///        `<atlas path>/<name>` with its members inside.
  struct image_set {
    std::string reference;     ///< `"<atlas path>#<name>"`; empty for animations.
    std::string thumbnail_src; ///< Its first image's.
    size_t members = 0;        ///< Images in it.
  };
  std::map<std::string, image_set> image_sets_; ///< By folder.
  /// @brief Instantiate @p klass in the `"wish"` namespace with a fresh
  ///        `__wish_id` registered in `ctx().objects`. The caller registers
  ///        its path in `context::ui_objects`.
  wish::ui_element_ptr make_widget(bison::key_t klass);
  /// @brief Undo make_widget() for @p widget (may be null), and drop what its
  ///        events act on.
  void forget_widget(const wish::ui_element_ptr& widget);
  /// @brief Resize the existing tiles to `tile_size_` in place. The size
  ///        slider fires `changed` on every drag step; rebuilding every
  ///        widget per step made the thumbnails flicker.
  void resize_tiles();
  // ── Packages (spec/36_asset_packages section 6.6) ─────────────────────────
  /// @brief Edited scene and its visible set, as one string: the view is
  ///        rebuilt when it changes (a link, another scene).
  std::string package_signature(context& gs) const;
  /// @brief Shows or hides the Packages dropdown and Link Package for the
  ///        current selection.
  void update_package_controls(context& gs);

  /// @brief Whether @p entry matches the lower-case search @p needle by file
  ///        name, description or tag.
  static bool matches_search(const asset_entry& entry, const std::string& needle);

  /// Shared state of the running rebuild worker (see rebuild()).
  struct rebuild_job;
  std::shared_ptr<rebuild_job> job_;
  wish::ui_element_ptr progress_ptr_;

  std::shared_ptr<background_scan> scan_;

  /// One tile of the grid: of the subfolder or the file @ref target.
  struct tile_widgets {
    std::string target;
    bool is_folder = false;
    std::string path; ///< Where the widgets are in `context::ui_objects`.
    wish::ui_element_ptr box;
    wish::ui_element_ptr thumb;
    wish::ui_element_ptr caption;
    wish::ui_element_ptr menu;   ///< Null if the file cannot be renamed or deleted.
    std::string caption_text;    ///< The whole caption; the renderer ellipsizes it.
  };
  std::vector<tile_widgets> tiles_;
  tile_widgets make_tile(const std::string& target, bool is_folder);
  void forget_tile(context& gs, const tile_widgets& tile);
  /// @brief Apply @p tile_px (ui pixels) to @p tile and its caption's width.
  static void size_tile(const tile_widgets& tile, int32_t tile_px);
  int32_t tile_pixels() const;

  /// One node of the folder tree.
  struct folder_node {
    std::string path; ///< Where it is in `context::ui_objects`.
    wish::ui_element_ptr node;
  };
  std::map<std::string, folder_node> folder_nodes_; ///< By folder.

  wish::ui_element_ptr grid_ptr_; ///< WrapLayout of tiles
  wish::ui_element_ptr folders_ptr_; ///< folder tree pane
  wish::ui_element_ptr crumbs_ptr_; ///< breadcrumb HorizontalLayout
  /// The breadcrumb's widgets, rebuilt only when the folder changes.
  std::optional<std::string> crumb_folder_;
  std::vector<std::pair<std::string, wish::ui_element_ptr>> crumbs_; ///< Path in `context::ui_objects`, widget.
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
  int32_t tile_size_ = 128;
  /// Navigation targets (tree node, breadcrumb, folder tile) -> folder.
  std::unordered_map<bison::key_t, std::string, bison::key_t, bison::key_t> folder_targets_;
  /// Clickable asset tile (e.g. a ".anim") -> `{drag class, path}`; a click
  /// selects it for the Inspector (`editor_manager::select_asset()`).
  std::unordered_map<bison::key_t, std::pair<std::string, std::string>, bison::key_t, bison::key_t> asset_targets_;
  /// Tile caption (a Selectable) -> the file's sandbox-relative path.
  std::unordered_map<bison::key_t, std::string, bison::key_t, bison::key_t> caption_targets_;
  /// Last file tile picked; the "Selected Asset"/"Same Type" rebuilds act on it.
  std::string selected_path_;
  /// "on_asset_thumbnails_ready" subscription (a lazily rendered scene/prefab
  /// thumbnail was written): rescans so the tile shows it.
  subscription_id thumbnails_sub_{0};
  /// `set_asset_info_command::kInfoChannel`: a description or tags changed.
  subscription_id info_sub_{0};
  /// "Show in Explorer" toolbar button.
  bison::key_t btn_explorer_id_;
  /// Packages: "Linked Packages" / "All Packages" dropdown, buttons.
  bison::key_t packages_combo_id_;
  bison::key_t btn_link_package_id_;
  wish::ui_element_ptr packages_combo_ptr_;
  wish::ui_element_ptr btn_link_package_ptr_;
  /// Show files of unlinked packages too (dimmed).
  bool all_packages_ = false;
  /// Package the Link Package button links (the selected file's).
  std::string link_package_;
  /// package_signature() at the last rebuild_view().
  std::string package_signature_;
  /// unbaked_signature() at the last rebuild_view().
  std::string unbaked_signature_;
  /// "Bake Changes" toolbar button, shown while assets await a bake.
  wish::ui_element_ptr btn_bake_ptr_;
  /// "on_editor_scene_changed": rebuilds when package_signature() changed.
  subscription_id scene_changed_sub_{0};
  /// "+" menu entries -> new_asset_type id.
  std::unordered_map<bison::key_t, std::string, bison::key_t, bison::key_t> create_items_;
  /// Tile menu -> its file.
  std::unordered_map<bison::key_t, std::string, bison::key_t, bison::key_t> menu_targets_;
  /// The items of the tile menu last opened, and the file they act on.
  stamped_elements menu_items_;
  wish::ui_element_ptr filled_menu_;
  std::string menu_file_;
  bison::key_t rename_id_;
  bison::key_t delete_id_;
  std::string pending_meta_; ///< What rebuild_scope::meta bakes and rebuild_scope::owner imports.
  /// "Rebuild" menu entries -> scope.
  std::unordered_map<bison::key_t, rebuild_scope, bison::key_t, bison::key_t> rebuild_items_;
};

/// @brief The file "Show in Explorer" reveals for @p relative_path: the
///        asset's first source file (named by its `.meta` under the session's
///        source directory) when it has one, else the baked file under the
///        resource directory, else @p folder. Empty if nothing exists on disk.
std::filesystem::path asset_source_location(context& gs, const std::string& relative_path, const std::string& folder);

/**
 * @brief Register `asset_window` as `"AssetWindow"` in the `"genie"` bison
 *        namespace.
 *
 * Safe to call more than once (see `register_asset()`).
 */
void register_asset_window();

} // namespace bdg::genie
