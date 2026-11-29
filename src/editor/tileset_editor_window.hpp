// MIT License © 2026 Binary Dice Games
/**
 * @file tileset_editor_window.hpp
 * @brief genie::tileset_editor_window -- the editor's Tileset panel
 *        (spec/29_tilemaps/DESIGN.md section 6.3), registered as
 *        "TilesetEditorWindow".
 */
#pragma once

#include "src/events/event.hpp"

#include <ui/forms/form.hpp>
#include <ui/ui_element.hpp>

#include "src/bison/bison_object.hpp"

#include <cstdint>
#include <functional>
#include <string>
#include <unordered_map>
#include <vector>

namespace bdg::genie {

class atlas_asset;
class context;
class tileset_asset;

/**
 * @brief Edits one tileset: create a new one from an atlas, then four tabs:
 *        Terrains (groups and their full tiles), Transitions (the corner
 *        pattern template of a pair, filled by hand or from an image-name
 *        pattern), Stamps (from sliced images, anchor, variants) and
 *        Properties (the schema, and values on the selected group or tile).
 *
 * Opens the tileset an `on_editor_edit_tileset` event names (the Tiles
 * panel's "Edit Tileset") or the `TilesetAsset` selected in the Assets
 * panel. Every change goes through `edit_tileset()` (one undoable
 * `edit_tileset_command`, which also saves the file), and the panel
 * rebuilds on `on_editor_scene_changed` so undo/redo show up.
 */
class tileset_editor_window : public wish::form {
 public:
  explicit tileset_editor_window(bison::dynamic&& base);
  ~tileset_editor_window() override;

  /// @brief Opens the tileset at sandbox path @p path (loading it).
  void open(context& gs, const std::string& path);

  /// @brief The open tileset's path, empty if none.
  const std::string& path() const {
    return path_;
  }

  /// @brief Number of corner patterns the Transitions template shows and
  ///        how many of them have no tile, for tests.
  std::pair<size_t, size_t> debug_template_slots() const {
    return {template_slots_, missing_slots_};
  }

 protected:
  void on_init() override;
  void on_event(bison::key_t widget_id, bison::key_t event_name, const bison::dynamic& payload) override;

 private:
  using handler = std::function<void(context&, const bison::dynamic&)>;

  tileset_asset* tileset(context& gs) const;
  atlas_asset* atlas(context& gs) const;
  void refresh(context& gs);
  void rebuild_terrains(context& gs, tileset_asset& ts);
  void rebuild_transitions(context& gs, tileset_asset& ts);
  void rebuild_stamps(context& gs, tileset_asset& ts);
  void rebuild_properties(context& gs, tileset_asset& ts);
  void edit(context& gs, const std::string& what, const std::function<void(tileset_asset&)>& fn);
  void create_tileset(context& gs);
  wish::ui_element_ptr stamp(context& gs, const char* klass, const std::string& path, wish::ui_element_ptr parent,
      size_t index);
  void bind(const wish::ui_element_ptr& e, handler h);
  void clear_dynamic(context& gs);
  wish::ui_element_ptr widget(const std::string& path) const;

  std::string path_;
  std::vector<bison::key_t> stamped_ids_;
  std::vector<std::string> stamped_paths_;
  std::unordered_map<bison::key_t, handler, bison::key_t, bison::key_t> static_handlers_;
  std::unordered_map<bison::key_t, handler, bison::key_t, bison::key_t> handlers_;
  bison::key_t window_id_{};

  // Panel state (input values and selections).
  int32_t selected_group_ = 0;
  int32_t selected_tile_ = 0;
  int32_t selected_slot_ = -1;
  int32_t pair_a_ = 0;
  int32_t pair_b_ = 0;
  std::string pattern_ = "edge-{a}-{b}-{bits:02}";
  std::string new_group_name_;
  int32_t image_index_ = 0;
  int32_t slice_index_ = 0;
  std::string new_property_name_;
  int32_t new_property_type_ = 0;
  std::string new_path_ = "tilesets/new.tileset";
  int32_t new_atlas_index_ = 0;
  int32_t new_grid_index_ = 0;
  int32_t new_tile_w_ = 32;
  int32_t new_tile_h_ = 32;
  std::vector<std::string> images_;   ///< Atlas image names (combo order).
  std::vector<std::string> atlases_;  ///< Sandbox .atlas files (combo order).
  std::vector<std::string> slices_;   ///< Sliced sources (combo order).
  std::vector<int32_t> terrain_ids_;  ///< Terrain group ids (combo order).
  size_t template_slots_ = 0;
  size_t missing_slots_ = 0;
  subscription_id edit_sub_{0};
  subscription_id select_sub_{0};
  subscription_id scene_sub_{0};
};

/// @brief Registers `"TilesetEditorWindow"` in the `"genie"` namespace.
void register_tileset_editor_window();

} // namespace bdg::genie
