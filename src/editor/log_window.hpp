// MIT License © 2026 Binary Dice Games
/**
 * @file log_window.hpp
 * @brief genie::log_window -- the editor's Log panel, registered as
 *        "LogWindow" in the "genie" bison namespace.
 */
#pragma once

#include "src/events/event.hpp"
#include "src/logging/genie_log.hpp"

#include <ui/forms/form.hpp>
#include <ui/ui_element.hpp>

#include "src/bison/bison_object.hpp"

#include <cstdint>
#include <filesystem>
#include <string>
#include <deque>
#include <vector>

namespace bdg::genie {

class context;

/**
 * @brief Write every kept log entry, whatever the panel filters, to a new
 *        time-stamped file in @p dir (created if missing).
 * @return The file written, or an empty path with @p error set.
 */
std::filesystem::path save_log_file(const std::filesystem::path& dir, std::string& error);

/**
 * Shows the engine log (`genie_log.hpp`) as a scrolling table: time, level,
 * component and message, colored by level. A toolbar filters by minimum
 * level, component and message text, clears the log, and toggles
 * follow-the-newest scrolling.
 *
 * Built like the other editor panels (`wish::form`, JSON layout, rows
 * stamped at runtime). The log lives outside any session, so the panel
 * polls it: the server's editor pump sends `"on_editor_log"` when the log
 * sequence advanced (`kLogEventChannel`), and a filter change refreshes
 * directly. Only the newest `kMaxRows` matching entries are shown.
 *
 * New entries are appended and the oldest rows removed; the rows are built
 * anew only for another filter. A hidden panel is left alone: the shell sends
 * `kLogEventChannel` when it shows it again.
 */
class log_window : public wish::form {
 public:
  /// Event channel the server pump sends when new entries were logged.
  static constexpr bison::key_t kLogEventChannel{bison::hash("on_editor_log")};
  /// Most rows the table holds; older matches are cut off.
  static constexpr std::size_t kMaxRows = 500;

  explicit log_window(bison::dynamic&& base);
  ~log_window() override;

 protected:
  void on_init() override;
  void on_event(bison::key_t widget_id, bison::key_t event_name,
                const bison::dynamic& payload) override;

 private:
  /// The table row of one log entry.
  struct log_row {
    std::uint64_t seq = 0;
    std::vector<bison::key_t> ids;  ///< Row and cells, in the object table.
    std::vector<std::string> paths; ///< The same in `ui_objects`.
  };

  /// Brings the table rows (and component list) up to date with the log.
  /// Skipped when neither the log nor the filter changed since the last
  /// time, or while the panel is hidden.
  void refresh(context& gs, bool force);
  void rebuild_component_items();
  void append_row(context& gs, const bison::dynamic_ptr& children, const log_entry& e);
  /// Removes the oldest row.
  void remove_front_row(context& gs, const bison::dynamic_ptr& children);

  std::deque<log_row> rows_; ///< Oldest first, like the table.

  bison::key_t window_id_{};
  bison::key_t btn_clear_id_{};
  bison::key_t btn_save_id_{};
  bison::key_t level_id_{};
  bison::key_t component_id_{};
  bison::key_t search_id_{};
  bison::key_t follow_id_{};
  wish::ui_element_ptr window_ptr_;
  wish::ui_element_ptr table_ptr_;
  wish::ui_element_ptr component_ptr_;

  log_filter filter_;
  std::vector<std::string> component_items_; ///< Combo items after "All".
  std::uint64_t shown_seq_ = 0;
  bool dirty_filter_ = true;
  subscription_id log_sub_{0};
};

/// @brief Registers `"LogWindow"` in the `"genie"` bison namespace.
void register_log_window();

} // namespace bdg::genie
