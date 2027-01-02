// MIT License © 2026 Binary Dice Games
/**
 * @file tile_palette_window.hpp
 * @brief genie::tile_palette_window -- the editor's Tiles panel
 *        (spec/30_tilemaps/DESIGN.md section 6.2): tile tools, brush size,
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
#include <map>
#include <string>
#include <vector>

namespace bdg::genie {

class context;
class tileset_asset;

/**
 * @brief The Tiles panel. Shows, for the selected object's tilemap, its
 *        page bar (choose, add, duplicate, rename, delete; all undoable --
 *        spec/45_animated_tilemap/DESIGN.md section 3.5), its tileset path, the five tile tools, the brush size and a preview
 *        size slider, then one
 *        button per terrain group, a stamp combo (with a `TileStampPicker`
 *        to select part of the stamp, and a variant combo)
 *        and, filtered by group, per tile. Clicking sets
 *        `editor_manager`'s tile tool/brush. Rebuilds on selection and scene
 *        changes, and when the tileset's revision changes. A map that takes
 *        walls also shows the painted face. Floors and slices are picked with
 *        the Scene view's grid gizmo.
 *
 * A map that takes walls also has the Tiles / Blocks switch
 * (spec/71_block_shapes/DESIGN.md section 7); Blocks needs no tileset.
 *
 * Without a tilemap selection the panel shows a hint and nothing else.
 */
class tile_palette_window : public wish::form {
 public:
  explicit tile_palette_window(bison::dynamic&& base);
  ~tile_palette_window() override;

  /// @brief Number of brush choices of each kind currently shown
  ///        (terrain, stamp, tile), for tests.
  std::array<size_t, 3> debug_button_counts() const;

 protected:
  void on_init() override;
  void on_event(bison::key_t widget_id, bison::key_t event_name, const bison::dynamic& payload) override;

 private:
  /// The widgets of the Blocks mode and its switch (spec/71_block_shapes 7).
  enum class block_widget {
    mode_row, tiles_mode, blocks_mode, block_rows, turn_left, turn_right, flip, height, on_surface, recolor,
    show_tiles, collision, palette, export_size, export_run, exported, guides, guide,
  };
  /// The widgets of the buildings' part (spec/75_buildings 6).
  enum class building_widget {
    section, list, turn_row, turn_left, turn_right, facing, export_run, add, form, name, width, depth, levels, color,
    create, note,
  };
  /// Shows the Blocks mode's state: whether the map takes blocks (@p offered),
  /// the mode is @p on, and there are @p tiles to paint.
  void update_blocks(context& gs, bool offered, bool on, bool tiles);
  void on_block_event(context& gs, block_widget which, const bison::dynamic& payload);
  /// Shows the buildings' part: whether the map can hold them (@p offered), and
  /// the brush's turn.
  void update_buildings(context& gs, bool offered);
  void on_building_event(context& gs, building_widget which, const bison::dynamic& payload);
  void refresh(context& gs);
  void on_page_event(context& gs, bison::key_t widget_id, const bison::dynamic& payload);
  void update_checked(context& gs);
  wish::ui_element_ptr stamp(context& gs, const char* klass, const std::string& path);
  void clear_stamped(context& gs);

  bison::key_t window_id_{};
  bison::key_t page_id_{};
  bison::key_t page_add_id_{};
  bison::key_t page_duplicate_id_{};
  bison::key_t page_remove_id_{};
  bison::key_t page_name_id_{};
  wish::ui_element_ptr page_ptr_;
  wish::ui_element_ptr page_remove_ptr_;
  wish::ui_element_ptr page_name_ptr_;
  std::vector<std::string> page_names_;  ///< Page combo index -> page name.
  bison::key_t size_id_{};
  /// Slice sliders of maps that take walls, by `tile_axis`.
  bison::key_t edges_id_{};
  bison::key_t preview_size_id_{};
  bison::key_t filter_id_{};
  bison::key_t stamp_id_{};
  bison::key_t variant_id_{};
  std::unordered_map<bison::key_t, tile_tool, bison::key_t, bison::key_t> tool_buttons_;
  std::unordered_map<bison::key_t, tile_brush, bison::key_t, bison::key_t> brush_buttons_;
  std::unordered_map<bison::key_t, wish::ui_element_ptr, bison::key_t, bison::key_t> buttons_;
  std::unordered_map<bison::key_t, block_widget, bison::key_t, bison::key_t> block_ids_;
  std::map<block_widget, wish::ui_element_ptr> block_widgets_;
  std::unordered_map<bison::key_t, building_widget, bison::key_t, bison::key_t> building_ids_;
  std::map<building_widget, wish::ui_element_ptr> building_widgets_;
  bool adding_building_ = false; ///< The New building form is open.
  std::vector<wish::ui_element_ptr> tile_only_; ///< Hidden in Blocks mode.
  int32_t export_scale_ = 1; ///< Reference tile pixels per tile pixel.
  wish::ui_element_ptr target_ptr_;
  wish::ui_element_ptr body_ptr_;
  wish::ui_element_ptr terrains_ptr_;
  wish::ui_element_ptr stamp_ptr_;
  wish::ui_element_ptr tiles_ptr_;
  wish::ui_element_ptr filter_ptr_;
  wish::ui_element_ptr variant_ptr_;
  bison::key_t floor_id_{}; ///< Floor / Wall / Sides / Top / Ramp buttons of maps that take walls.
  bison::key_t wall_id_{};
  bison::key_t sides_id_{};
  bison::key_t top_id_{};
  bison::key_t ramp_id_{};
  bison::key_t ramp_rise_id_{}; ///< "Rises toward" combo of the ramp face.
  wish::ui_element_ptr floor_ptr_;
  wish::ui_element_ptr wall_ptr_;
  wish::ui_element_ptr sides_ptr_;
  wish::ui_element_ptr top_ptr_;
  wish::ui_element_ptr ramp_ptr_;
  wish::ui_element_ptr ramp_rise_ptr_;
  wish::ui_element_ptr size_ptr_;
  wish::ui_element_ptr edges_ptr_;
  wish::ui_element_ptr picker_ptr_;
  wish::ui_element_ptr tiles_label_ptr_;
  std::vector<bison::key_t> stamped_ids_;
  std::vector<std::string> stamped_paths_;
  std::vector<int32_t> filter_groups_;  ///< Combo index -> group id (0 = all).
  std::vector<int32_t> stamp_groups_;   ///< Stamp combo index -> group id (0 = none).
  std::string tileset_path_;
  int32_t tileset_revision_ = -1;
  int32_t filter_group_ = 0;
  int32_t preview_size_ = 64;  ///< Brush button edge in pixels (the "Tile size" slider).
  std::array<size_t, 3> counts_{0, 0, 0};
  subscription_id select_sub_{0};
  subscription_id scene_sub_{0};
  subscription_id view_sub_{0};
};

/// @brief Registers `"TilePaletteWindow"` in the `"genie"` bison namespace.
void register_tile_palette_window();

} // namespace bdg::genie
