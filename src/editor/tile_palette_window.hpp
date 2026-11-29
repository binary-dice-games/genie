// MIT License © 2026 Binary Dice Games
/**
 * @file tile_palette_window.hpp
 * @brief genie::tile_palette_window -- the editor's Tiles panel
 *        (spec/29_tilemaps/DESIGN.md section 6.2): tile tools, brush size,
 *        and the terrain groups, stamps and tiles of the selected tilemap's
 *        tileset, registered as "TilePaletteWindow".
 */
#pragma once

#include "src/editor/editor_manager.hpp"
#include "src/events/event.hpp"

#include <ui/forms/form.hpp>
#include <ui/ui_element.hpp>

#include "src/bison/bison_object.hpp"

#include <cstdint>
#include <map>
#include <unordered_map>
#include <string>
#include <vector>

namespace bdg::genie {

class context;
class tileset_asset;

/**
 * @brief The Tiles panel. Shows, for the selected object's tilemap, its
 *        tileset path, the five tile tools and the brush size, then one
 *        button per terrain group, per stamp group (with a variant combo)
 *        and, filtered by group, per tile. Clicking sets
 *        `editor_manager`'s tile tool/brush; "Edit Tileset" publishes
 *        `kEditTilesetChannel` with the tileset path (the EditorShell opens
 *        the Tileset panel). Rebuilds on selection and scene changes, and
 *        when the tileset's revision changes.
 *
 * Without a tilemap selection the panel shows a hint and nothing else.
 */
class tile_palette_window : public wish::form {
 public:
  /// Published with params `{"path": <tileset path>}` by "Edit Tileset".
  static constexpr bison::key_t kEditTilesetChannel{bison::hash("on_editor_edit_tileset")};

  explicit tile_palette_window(bison::dynamic&& base);
  ~tile_palette_window() override;

  /// @brief Number of brush buttons of each kind currently shown
  ///        (terrain, stamp, tile), for tests.
  std::array<size_t, 3> debug_button_counts() const;

 protected:
  void on_init() override;
  void on_event(bison::key_t widget_id, bison::key_t event_name, const bison::dynamic& payload) override;

 private:
  void refresh(context& gs);
  void update_checked(context& gs);
  wish::ui_element_ptr stamp(context& gs, const char* klass, const std::string& path);
  void clear_stamped(context& gs);

  bison::key_t window_id_{};
  bison::key_t edit_id_{};
  bison::key_t size_id_{};
  bison::key_t filter_id_{};
  bison::key_t variant_id_{};
  std::unordered_map<bison::key_t, tile_tool, bison::key_t, bison::key_t> tool_buttons_;
  std::unordered_map<bison::key_t, tile_brush, bison::key_t, bison::key_t> brush_buttons_;
  std::unordered_map<bison::key_t, wish::ui_element_ptr, bison::key_t, bison::key_t> buttons_;
  wish::ui_element_ptr target_ptr_;
  wish::ui_element_ptr body_ptr_;
  wish::ui_element_ptr terrains_ptr_;
  wish::ui_element_ptr stamps_ptr_;
  wish::ui_element_ptr tiles_ptr_;
  wish::ui_element_ptr filter_ptr_;
  wish::ui_element_ptr variant_ptr_;
  wish::ui_element_ptr size_ptr_;
  std::vector<bison::key_t> stamped_ids_;
  std::vector<std::string> stamped_paths_;
  std::vector<int32_t> filter_groups_;  ///< Combo index -> group id (0 = all).
  std::string tileset_path_;
  int32_t tileset_revision_ = -1;
  int32_t filter_group_ = 0;
  std::array<size_t, 3> counts_{0, 0, 0};
  subscription_id select_sub_{0};
  subscription_id scene_sub_{0};
};

/// @brief Registers `"TilePaletteWindow"` in the `"genie"` bison namespace.
void register_tile_palette_window();

} // namespace bdg::genie
