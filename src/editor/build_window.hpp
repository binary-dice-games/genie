// MIT License © 2026 Binary Dice Games
/**
 * @file build_window.hpp
 * @brief genie::build_window -- the editor's modal Build window and its
 *        unsaved-changes prompt (spec/36_asset_packages section 6.6).
 */
#pragma once

#include "src/events/event.hpp"

#include <ui/forms/form.hpp>
#include <ui/ui_element.hpp>

#include "src/bison/bison_object.hpp"

#include <deque>
#include <functional>
#include <string>
#include <vector>

namespace bdg::genie {

class context;

/**
 * @brief Runs a package build from the editor and shows it.
 *
 * `request_build()` starts `package_manager::build()`, first asking Save /
 * Build Without Saving / Cancel when the scene has unsaved changes (the
 * build packs the files on disk). While the build runs, a modal window
 * shows a determinate progress bar with the stage's detail, one log row
 * per line the build reports (capped to the newest `kMaxRows`) and Cancel
 * (`package_manager::cancel_build()`). It follows the
 * `package_build_progress` / `package_build_finished` events. A successful
 * build closes the window; a failed one stays open with the error and a
 * Close button; a cancelled one closes.
 *
 * Modelled on wish's `ProgressBox`, which is driven by its client over RMI;
 * this window is driven by server-side events instead, so it is its own
 * form. Owned by the editor shell, like its panels.
 */
class build_window : public wish::form {
 public:
  /// Most log rows the window keeps.
  static constexpr size_t kMaxRows = 300;

  /// What to build.
  struct request {
    bool clean = false; ///< Clean Build
    bool run = false;   ///< Build and Run
  };
  /// Saves the edited scene; false when it could not (the build is not
  /// started then).
  using save_fn = std::function<bool(context&)>;

  explicit build_window(bison::dynamic&& base);
  ~build_window() override;

  /**
   * @brief Start a build, or ask first when @p unsaved.
   * @return false when it cannot start (see can_build(); a build error is
   *         logged).
   */
  bool request_build(context& gs, request r, bool unsaved, save_fn save);

  /// @brief Whether the session can build now: a source project with a
  ///        package manager, no build running, not in play mode, not wasm.
  ///        @p why names the reason when not.
  static bool can_build(context& gs, std::string* why = nullptr);

  /// @brief Top-level key of the open Build window (empty when closed).
  const std::string& window_root() const { return window_root_; }
  /// @brief Top-level key of the open unsaved-changes prompt (empty when closed).
  const std::string& prompt_root() const { return prompt_root_; }
  /// @brief Text of the log rows shown, oldest first (for tests).
  std::vector<std::string> log_lines() const;

 protected:
  void on_init() override;
  void on_event(bison::key_t widget_id, bison::key_t event_name, const bison::dynamic& payload) override;

 private:
  void start(context& gs);
  void open_window();
  void open_prompt();
  /// @brief Builds the modal tree @p json under a fresh key and registers
  ///        it; returns the key and fills @p ids (relative path -> id).
  std::string open_modal(const std::string& prefix, const std::string& json,
                         std::map<std::string, bison::key_t>& ids);
  void append_line(const std::string& text);
  void on_progress(const bison::dynamic& payload);
  void on_finished(const bison::dynamic& payload);
  wish::ui_element_ptr element(const std::string& root, const std::string& path) const;

  request pending_;
  save_fn save_;
  bool failed_ = false; ///< the window shows a failure (button: Close)

  std::string window_root_;
  std::string prompt_root_;
  std::vector<bison::key_t> window_ids_;
  std::vector<bison::key_t> prompt_ids_;
  bison::key_t button_id_;         ///< Cancel / Close
  bison::key_t prompt_save_id_;    ///< Save and Build
  bison::key_t prompt_nosave_id_;  ///< Build Without Saving
  bison::key_t prompt_cancel_id_;  ///< Cancel

  struct log_row {
    size_t child_key;
    std::string text;
    std::vector<bison::key_t> object_ids;
  };
  std::deque<log_row> rows_;
  size_t next_child_key_ = 0;

  subscription_id progress_sub_ = 0;
  subscription_id finished_sub_ = 0;
};

/// @brief Registers `"BuildWindow"` in the `"genie"` namespace.
void register_build_window();

} // namespace bdg::genie
