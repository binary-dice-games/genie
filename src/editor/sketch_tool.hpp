// MIT License © 2026 Binary Dice Games
/**
 * @file sketch_tool.hpp
 * @brief The sketch-mode tools as a pointer-driven state machine
 *        (spec/32_sketch_layer/DESIGN.md section 6.2): select, pen, line,
 *        arrow, rectangle, ellipse, polygon, cells, text, symbol, eraser.
 *
 * Input is expressed in world coordinates (the Scene view converts ImGui
 * events), so the whole tool is testable without a window. Every finished
 * gesture is one `sketch_edit_command` (one undo step). In-progress shapes are
 * exposed as preview primitives and never touch the scene, except moves and
 * cell painting, which edit live and commit a before/after command on release.
 *
 * Not thread-safe: used from the UI thread under the session lock, like the
 * rest of the editor.
 */
#pragma once

#include "src/editor/sketch_commands.hpp"
#include "src/math/color.hpp"
#include "src/math/rect.hpp"
#include "src/math/vec2.hpp"
#include "src/scene/sketch_layer.hpp"
#include "src/sketch/sketch_primitives.hpp"

#include <optional>
#include <set>
#include <string>
#include <vector>

namespace bdg::genie {

class context;
class editor_manager;

enum class sketch_tool_kind { select, hand, pen, line, arrow, rectangle, ellipse, polygon, cells, text, symbol, eraser };
enum class sketch_cell_mode { brush, rect, bucket, erase };

/// @brief Style a new element is created with (and the Style section edits
///        when nothing is selected).
struct sketch_style_defaults {
  color4 stroke_color{0.118f, 0.118f, 0.118f, 1.0f};
  color4 fill_color{0.0f, 0.0f, 0.0f, 0.0f};
  sketch_fill_style fill_style = sketch_fill_style::None;
  float stroke_width = 2.0f;
  sketch_stroke_style stroke_style = sketch_stroke_style::Solid;
  int roughness = 1;
  float opacity = 1.0f;
};

/// @brief A partial style edit: only the set fields change.
struct sketch_style_change {
  std::optional<color4> stroke_color;
  std::optional<color4> fill_color;
  std::optional<sketch_fill_style> fill_style;
  std::optional<float> stroke_width;
  std::optional<sketch_stroke_style> stroke_style;
  std::optional<int> roughness;
  std::optional<float> opacity;
  std::optional<bool> rounded_corners;
};

struct sketch_modifiers {
  bool shift = false; ///< Constrain (square/circle/straight line).
  bool ctrl = false;  ///< Snap to the grid.
  bool alt = false;   ///< Cells: erase while painting.
};

/// @brief What the Symbol tool places (from the palette).
struct sketch_symbol_choice {
  std::string id;
  vec2 size{48.0f, 48.0f};
  std::string name;
  std::string role;
  std::string tags;
  std::string description;
};

class sketch_tool {
 public:
  /// Editor grid used for ctrl-snapping and as the default cell size.
  static constexpr float kGridSize = 50.0f;

  // ── settings ───────────────────────────────────────────────────────────────
  sketch_tool_kind tool() const { return tool_; }
  /// @brief Switches tool, cancelling any gesture in progress.
  void set_tool(sketch_tool_kind t);
  sketch_style_defaults& style() { return style_; }
  const sketch_style_defaults& style() const { return style_; }
  sketch_cell_mode cell_mode() const { return cell_mode_; }
  void set_cell_mode(sketch_cell_mode m) { cell_mode_ = m; }
  int brush_size() const { return brush_size_; }
  void set_brush_size(int n) { brush_size_ = n < 1 ? 1 : (n > 5 ? 5 : n); }
  float cell_size() const { return cell_size_; }
  void set_cell_size(float s) { cell_size_ = s < 1.0f ? 1.0f : s; }
  bool rounded_corners() const { return rounded_; }
  void set_rounded_corners(bool on) { rounded_ = on; }
  bool keep_tool() const { return keep_tool_; }
  void set_keep_tool(bool on) { keep_tool_ = on; }
  sketch_symbol_choice& symbol() { return symbol_; }

  // ── pointer input (world coordinates; zoom = pixels per world unit) ────────
  void pointer_down(context& ctx, editor_manager& em, vec2 world, float zoom, sketch_modifiers mods);
  void pointer_move(context& ctx, editor_manager& em, vec2 world, float zoom, sketch_modifiers mods);
  void pointer_up(context& ctx, editor_manager& em, vec2 world, float zoom, sketch_modifiers mods);
  void double_click(context& ctx, editor_manager& em, vec2 world, float zoom);
  /// @brief Aborts the gesture, reverting live edits (Esc).
  void cancel(context& ctx, editor_manager& em);
  bool gesture_active() const { return mode_ != gesture_mode::none; }

  // ── previews for the overlay (world space) ────────────────────────────────
  std::vector<sketch_prim> preview() const;
  /// @brief Why the last gesture did nothing ("sketch is locked", ...); empty if fine.
  const std::string& status() const { return status_; }

  // ── actions on the selection ───────────────────────────────────────────────
  bool delete_selection(context& ctx, editor_manager& em);
  bool duplicate_selection(context& ctx, editor_manager& em);
  bool nudge_selection(context& ctx, editor_manager& em, vec2 delta);
  enum class reorder { to_front, to_back, forward, backward };
  bool reorder_selection(context& ctx, editor_manager& em, reorder how);
  bool group_selection(context& ctx, editor_manager& em, bool group);
  /// @brief Applies @p change to the selected elements, or to the defaults
  ///        when nothing is selected. A fill color on an area whose fill
  ///        style is None switches it to Solid.
  bool apply_style(context& ctx, editor_manager& em, const sketch_style_change& change, uint64_t merge_id = 0);
  /// @brief Sets a text/meaning field (`name`, `description`, `tags`, `role`,
  ///        `notes`, `text`) or `show_label` ("true"/"false") on the selection.
  /// @brief Live style edit for a slider/picker drag: changes the selected
  ///        elements in place (and the defaults) with no command, history entry
  ///        or event, so each tick is cheap. Finish with `commit_style_live()`.
  bool apply_style_live(context& ctx, editor_manager& em, const sketch_style_change& change);
  /// @brief Ends a live edit: records one undo step from before the drag to now.
  bool commit_style_live(context& ctx, editor_manager& em);
  bool set_text_field(context& ctx, editor_manager& em, const std::string& field, const std::string& value);
  bool select_all(context& ctx, editor_manager& em);

 private:
  enum class gesture_mode { none, drag_shape, poly, pen, move, rubber, erase, cells };

  struct target {
    scene* sc = nullptr;
    sketch_layer* layer = nullptr;
    bison::key_t layer_key{0U};
    bison::key_t scene_name{0U};
  };

  std::optional<target> resolve(context& ctx, editor_manager& em);
  std::vector<sketch_element*> selected(context& ctx, editor_manager& em, const target& t);
  void select_ids(editor_manager& em, const target& t, std::vector<int32_t> ids);
  std::shared_ptr<sketch_element> make_element(const target& t, sketch_kind kind);
  void apply_style_to(sketch_element& e) const;
  void mutate_style(sketch_element* e, const sketch_style_change& c);
  bool commit_new(context& ctx, editor_manager& em, const target& t, std::shared_ptr<sketch_element> e,
      const std::string& label);
  void finish_use(editor_manager& em);
  vec2 snap(vec2 p, const sketch_modifiers& mods) const;
  sketch_element* hit_test(const target& t, vec2 p, float tol) const;
  bool paint_cells(sketch_element& e, vec2 world, bool erase);
  void start_cells(context& ctx, editor_manager& em, const target& t, vec2 world, sketch_modifiers mods);
  void end_cells(context& ctx, editor_manager& em, const target& t);
  std::vector<sketch_prim> shape_preview(sketch_kind kind, const std::vector<vec2>& pts, vec2 a, vec2 b) const;

  sketch_tool_kind tool_ = sketch_tool_kind::select;
  sketch_style_defaults style_;
  sketch_cell_mode cell_mode_ = sketch_cell_mode::brush;
  int brush_size_ = 1;
  float cell_size_ = kGridSize;
  bool rounded_ = false;
  bool keep_tool_ = true; ///< The drawing tool stays armed after each shape (Esc / V to leave).
  sketch_symbol_choice symbol_;
  std::string status_;

  // gesture state
  gesture_mode mode_ = gesture_mode::none;
  vec2 start_{};
  vec2 current_{};
  vec2 hover_{};
  bool has_hover_ = false;
  float zoom_ = 1.0f;
  std::vector<vec2> points_;                ///< Pen stroke / polygon vertices.
  std::set<int32_t> erase_ids_;
  std::vector<std::shared_ptr<sketch_element>> before_; ///< Snapshots for move/cells.
  std::vector<int32_t> moving_ids_;
  vec2 moved_total_{};
  bool cells_created_ = false;
  int32_t cells_id_ = 0;
  cell_coord cells_last_{};
  cell_coord cells_rect_start_{};
  bool cells_erasing_ = false;
  bool drag_moved_ = false;
  bool live_active_ = false;                       ///< A live style edit is in progress.
  std::vector<std::shared_ptr<sketch_element>> live_before_;
  bison::key_t live_scene_{0U};
  bison::key_t live_layer_{0U};
  bool shift_select_ = false;
  std::optional<target> gesture_target_;
};

} // namespace bdg::genie
