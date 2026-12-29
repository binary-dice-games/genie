// MIT License © 2026 Binary Dice Games
/**
 * @file cursor_manager.hpp
 * @brief genie::cursor_manager -- the mouse cursor the game shows, registered
 *        as "__GenieCursorManager" (spec/12_input/DESIGN.md "Mouse cursors").
 *
 * The game picks a `.cursor` asset (`genie.cursor.set()` in a script,
 * set_cursor() in C++); the renderer reads image() every frame and gives it
 * to the window while the pointer is over the game view.
 *
 * Thread-safe: every method may be called from any thread.
 */
#pragma once

#include "src/assets/cursor_asset.hpp"
#include "src/bison/bison_object.hpp"

#include <chrono>
#include <memory>
#include <mutex>
#include <string>

namespace bdg::genie {

class asset_manager;
class cursor_manager;
using cursor_manager_ptr = std::shared_ptr<cursor_manager>;

/// @brief What the pointer looks like in one frame.
struct cursor_image {
  /// The cursor's pictures; null: the system's cursor.
  std::shared_ptr<const baked::cursor_data> data;
  size_t frame = 0;    ///< Index in `data->frames`.
  bool visible = true; ///< False: no cursor at all.

  /// @brief Whether the window must differ from its usual cursor.
  bool custom() const {
    return data != nullptr || !visible;
  }
};

class cursor_manager : public bison::dynamic {
 public:
  using clock = std::chrono::steady_clock;

  static cursor_manager_ptr instantiate(std::shared_ptr<asset_manager> assets);

  explicit cursor_manager(bison::dynamic&& base);

  /**
   * @brief Show the `.cursor` asset at @p path; an empty path is reset_cursor().
   *
   * The asset loads in the background: until then the previous cursor stays.
   * Its animation starts now; setting the current cursor again changes
   * nothing.
   * If there is no such file, the error is logged and the previous cursor stays.
   * @throws std::runtime_error if @p path escapes the project.
   */
  void set_cursor(const std::string& path);

  /// @brief Back to the system's cursor.
  void reset_cursor();

  /// @brief The path given to set_cursor(), empty for the system's cursor.
  std::string cursor() const;

  /// @brief Hide or show the cursor over the game, e.g. while a gamepad
  ///        plays. Kept apart from which cursor it is.
  void set_visible(bool visible);
  bool visible() const;

  /// @brief The system's cursor, visible: what a new game starts with.
  void reset();

  /// @brief The cursor to show at @p now. Called every frame by the renderer.
  cursor_image image(clock::time_point now = clock::now());

 private:
  mutable std::mutex mtx_;
  std::shared_ptr<asset_manager> assets_;
  std::string path_;
  std::shared_ptr<cursor_asset> asset_;
  std::shared_ptr<const baked::cursor_data> shown_; ///< stays while asset_ loads
  clock::time_point started_{};
  bool waiting_ = false; ///< asset_ was not shown yet
  bool visible_ = true;
};

/// @brief Register "__GenieCursorManager" and its script methods. Safe to
///        call more than once.
void register_cursor_manager();

} // namespace bdg::genie
