// MIT License © 2026 Binary Dice Games
/**
 * @file history_window.hpp
 * @brief genie::history_window -- the editor's History panel, registered as
 *        "HistoryWindow" in the "genie" bison namespace
 *        (spec/29_undo_history/DESIGN.md section 4).
 */
#pragma once

#include "src/events/event.hpp"

#include <ui/forms/form.hpp>
#include <ui/ui_element.hpp>

#include "src/bison/bison_object.hpp"

#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace bdg::genie {

class context;

/**
 * The undo/redo history as one newest-first list: the last applied command
 * highlighted (selected), redoable commands above it grayed, save points as
 * tinted rows (`TableRow.background_color`), and an "Initial state" (or
 * `Opened "<file>"`) row at the bottom. Clicking a row jumps there
 * (`editor_manager::jump_to()`); a row's context menu and the toolbar's
 * Collapse discard older history after an inline confirmation.
 *
 * Built like the other editor panels (`wish::form`, JSON layout, rows
 * stamped at runtime). Rebuilds on `editor_manager::kHistoryChannel` when
 * `history_serial()` changed. Every jump/collapse passes the serial its rows
 * were built from, so a click on a stale row does nothing.
 */
class history_window : public wish::form {
 public:
  /// Most history entries the list shows (older ones collapse into a
  /// non-clickable "... N older steps" row).
  static constexpr std::size_t kMaxRows = 500;
  /// Row fill of a save point (theme accent, low alpha), and of one above
  /// the current position.
  static constexpr const char* kSaveRowTint = "#478CBF40";
  static constexpr const char* kSaveRowTintRedo = "#478CBF1C";
  /// Fill of the current row: a neutral band, clearly stronger than the
  /// theme's faint selection color and distinct from the blue save bands.
  static constexpr const char* kCurrentRowColor = "#4E5768";
  /// Save-row text and icon tint (theme accent, light).
  static constexpr const char* kSaveTextColor = "#60A3D6";
  /// Text and icon tint of rows above the current position.
  static constexpr const char* kRedoTextColor = "#787E88";

  explicit history_window(bison::dynamic&& base);
  ~history_window() override;

 protected:
  void on_init() override;
  void on_event(bison::key_t widget_id, bison::key_t event_name, const bison::dynamic& payload) override;

 private:
  /// What a list row stands for.
  struct row_action {
    enum class kind { command, save, initial, older } what = kind::command;
    size_t target_position = 0;           ///< Position a click jumps to.
    std::optional<size_t> collapse_index; ///< collapse_before() argument, if allowed.
  };
  /// A pending confirmation (Collapse or Clear).
  struct pending_confirm {
    bool clear = false;
    size_t collapse_index = 0;
  };

  /// Rebuilds rows and toolbar state from the history (skipped when the
  /// serial is unchanged, unless @p force).
  void refresh(context& gs, bool force);
  void clear_rows(context& gs);
  void on_row_clicked(context& gs, int32_t index);
  void ask_confirm(context& gs, pending_confirm what, const std::string& text);
  void hide_confirm();

  std::vector<bison::key_t> row_ids_;
  std::vector<std::string> row_paths_;
  std::vector<row_action> rows_;
  /// Context-menu item -> row index.
  std::map<uint64_t, size_t> collapse_items_;

  bison::key_t window_id_{};
  bison::key_t table_id_{};
  bison::key_t undo_id_{};
  bison::key_t redo_id_{};
  bison::key_t collapse_id_{};
  bison::key_t clear_id_{};
  bison::key_t confirm_ok_id_{};
  bison::key_t confirm_cancel_id_{};
  wish::ui_element_ptr table_ptr_;
  wish::ui_element_ptr status_ptr_;
  wish::ui_element_ptr undo_ptr_;
  wish::ui_element_ptr redo_ptr_;
  wish::ui_element_ptr collapse_ptr_;
  wish::ui_element_ptr clear_ptr_;
  wish::ui_element_ptr confirm_ptr_;
  wish::ui_element_ptr confirm_text_ptr_;

  std::optional<pending_confirm> confirm_;
  uint64_t shown_serial_ = 0;
  bool built_ = false;
  subscription_id history_sub_{0};
};

/// @brief Registers `"HistoryWindow"` in the `"genie"` bison namespace.
void register_history_window();

} // namespace bdg::genie
