// MIT License © 2026 Binary Dice Games
/**
 * @file performance_window.hpp
 * @brief genie::performance_window -- the performance panel, registered as
 *        "PerformanceWindow" in the "genie" bison namespace
 *        (spec/38_performance_panel/DESIGN.md section 6).
 */
#pragma once

#include "src/editor/atlas_coverage.hpp"
#include "src/events/event.hpp"
#include "src/perf/memory_report.hpp"
#include "src/perf/perf_stats.hpp"

#include <ui/forms/form.hpp>
#include <ui/ui_element.hpp>

#include "src/bison/bison_object.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace bdg::genie {

class context;

/**
 * Stacked frame-time graph by system group, a percentile table, counter
 * sections and advice over the newest frames of `perf::monitor`, and system
 * and GPU memory usage bars with a per-category breakdown (section 8), and the
 * project's atlases by unused space (section 9).
 *
 * The window holds one collection reference from creation until it is closed
 * or destroyed. The server's pump sends `kPerfEventChannel` at most 4 times a
 * second, and only after new frames were drawn; a refresh changes widgets
 * without requesting a frame, so an idle editor stays idle.
 */
class performance_window : public wish::form {
 public:
  /// Event channel the server pump sends when new frames were sampled.
  static constexpr bison::key_t kPerfEventChannel{bison::hash("on_editor_perf")};

  explicit performance_window(bison::dynamic&& base);
  ~performance_window() override;

  /// @brief Hold (default) or release the collection reference, e.g. while
  ///        the panel is hidden.
  void set_collecting(bool collecting);

  /// @brief Compact: only the headline and a small graph (the player's
  ///        overlay).
  void set_compact(bool compact);

 protected:
  void on_init() override;
  void on_event(bison::key_t widget_id, bison::key_t event_name, const bison::dynamic& payload) override;

 private:
  /// Redraws from the newest frames; skipped while paused or, unless
  /// @p force, when no new frame was sampled.
  void refresh(bool force);
  void fill_graph(const perf::snapshot& snap, uint64_t view);
  void fill_table(const perf::summary& s);
  /// @brief Writes the text sections that are open.
  void fill_sections(const perf::summary& s);
  bool section_open(const std::string& name);
  void set_text(const std::string& path, const std::string& text);
  /// @brief Read the project's atlases and list them (on open and "Rescan").
  void fill_atlases();
  /// @brief Gather what holds memory now.
  void collect_memory();
  /// @brief Redraw the bars and the selected category's table.
  void fill_memory();

  bison::key_t window_id_{};
  bison::key_t pause_id_{};
  bison::key_t window_size_id_{};
  bison::key_t view_id_{};
  bison::key_t budget_id_{};
  bison::key_t capture_id_{};

  std::vector<wish::ui_element_ptr> series_; ///< Per group, then the budget.
  std::vector<std::vector<wish::ui_element_ptr>> cells_; ///< Table rows.
  wish::ui_element_ptr capture_ptr_;
  wish::ui_element_ptr root_ptr_;
  wish::ui_element_ptr graph_ptr_;

  /// Largest consumers listed in the breakdown table.
  static constexpr size_t kMemoryRows = 15;
  bison::key_t system_bar_id_{};
  bison::key_t gpu_bar_id_{};
  wish::ui_element_ptr system_bar_;
  wish::ui_element_ptr gpu_bar_;
  wish::ui_element_ptr memory_table_;
  std::vector<wish::ui_element_ptr> memory_columns_;
  std::vector<wish::ui_element_ptr> memory_rows_; ///< kMemoryRows, plus "more".
  std::vector<std::vector<wish::ui_element_ptr>> memory_cells_;
  std::vector<perf::memory_item> memory_items_;
  uint64_t process_bytes_ = 0;
  perf::memory_domain memory_domain_ = perf::memory_domain::gpu;
  perf::memory_category memory_category_ = perf::memory_category::textures;

  static constexpr size_t kAtlasColumns = 4;
  static constexpr size_t kAtlasRows = 30;
  bison::key_t rescan_id_{};
  wish::ui_element_ptr atlas_table_;
  std::vector<wish::ui_element_ptr> atlas_columns_;
  std::vector<wish::ui_element_ptr> atlas_rows_;
  std::vector<std::vector<wish::ui_element_ptr>> atlas_cells_;
  std::vector<bison::key_t> atlas_ids_; ///< Each row's Selectable.
  std::vector<atlas_report> atlases_;   ///< As listed.

  bool collecting_ = false;
  bool paused_ = false;
  bool capturing_ = false;
  std::string status_;
  size_t window_ = 600;
  uint64_t view_ = 0;
  double budget_ms_ = 16.7;
  perf::summary shown_summary_; ///< What the panel shows, for a section opened later.
  uint64_t shown_seq_ = 0;
  subscription_id perf_sub_{0};
};

/// @brief Registers `"PerformanceWindow"` in the `"genie"` bison namespace.
void register_performance_window();

} // namespace bdg::genie
