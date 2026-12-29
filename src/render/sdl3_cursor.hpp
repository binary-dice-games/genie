// MIT License © 2026 Binary Dice Games
/**
 * @file sdl3_cursor.hpp
 * @brief The game's mouse cursor in an SDL3 window, shared by the two SDL3
 *        renderers (spec/12_input/DESIGN.md "Mouse cursors").
 */
#pragma once

#include "src/input/cursor_manager.hpp"

#include <SDL3/SDL.h>

#include <memory>
#include <vector>

namespace bdg::genie {

/// @brief Puts a cursor_image in the window in place of the cursor Dear ImGui
///        chooses, and gives that one back. Render thread only.
class sdl3_cursor {
 public:
  sdl3_cursor() = default;
  ~sdl3_cursor() { release(); }
  sdl3_cursor(const sdl3_cursor&) = delete;
  sdl3_cursor& operator=(const sdl3_cursor&) = delete;

  /// @brief Ask for @p image in this frame. A frame without a request shows
  ///        ImGui's cursor.
  void request(const cursor_image& image) { wanted_ = image; }

  /// @brief Apply the request; once per frame, with the ImGui context current.
  void apply();

  /// @brief Give the cursor back and free the SDL cursors, before the window
  ///        and the ImGui context go away.
  void release();

 private:
  void restore();

  cursor_image wanted_;
  std::shared_ptr<const baked::cursor_data> data_; ///< whose images cursors_ are
  std::vector<SDL_Cursor*> cursors_;               ///< one per frame, made when first shown
  SDL_Cursor* shown_ = nullptr;
  SDL_Cursor* before_ = nullptr; ///< ImGui's, while ours shows
  bool active_ = false;
  bool hidden_ = false;
};

} // namespace bdg::genie
