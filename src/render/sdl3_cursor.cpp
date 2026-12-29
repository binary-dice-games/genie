// MIT License © 2026 Binary Dice Games
/// @file sdl3_cursor.cpp
#include "src/render/sdl3_cursor.hpp"

#include "src/logging/genie_log.hpp"

#include <imgui.h>

#include <string>
#include <utility>

namespace bdg::genie {

namespace {

SDL_Cursor* make_cursor(const baked::cursor_data& data, size_t frame) {
  // SDL only reads the pixels.
  void* pixels = const_cast<char*>(data.frames[frame].data());
  SDL_Surface* surface =
      SDL_CreateSurfaceFrom(data.width, data.height, SDL_PIXELFORMAT_RGBA32, pixels, data.width * 4);
  SDL_Cursor* cursor = surface ? SDL_CreateColorCursor(surface, data.hotspot_x, data.hotspot_y) : nullptr;
  SDL_DestroySurface(surface);
  if (!cursor)
    log_warning(kLogRendering, std::string{"mouse cursor: "} + SDL_GetError());
  return cursor;
}

void free_cursors(std::vector<SDL_Cursor*>& cursors) {
  for (SDL_Cursor* cursor : cursors)
    SDL_DestroyCursor(cursor);
  cursors.clear();
}

} // namespace

void sdl3_cursor::apply() {
  const cursor_image image = std::exchange(wanted_, {});
  if (!image.custom()) {
    restore();
    return;
  }
  if (!active_) {
    // ImGui's backend sets the cursor when its own choice changes; it must
    // not while ours shows.
    active_ = true;
    before_ = SDL_GetCursor();
    ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_NoMouseCursorChange;
  }
  // A cursor in the picture replaces the window's.
  if (const bool hide = image.mode == cursor_mode::none || image.in_picture(); hide != hidden_) {
    hidden_ = hide;
    if (hidden_)
      SDL_HideCursor();
    else
      SDL_ShowCursor();
  }
  if (hidden_)
    return;
  std::vector<SDL_Cursor*> old;
  if (image.data != data_) {
    old.swap(cursors_);
    data_ = image.data;
    if (data_)
      cursors_.resize(data_->frames.size(), nullptr);
  }
  SDL_Cursor* next = before_;
  if (data_) {
    SDL_Cursor*& slot = cursors_[image.frame];
    if (!slot)
      slot = make_cursor(*data_, image.frame);
    if (slot)
      next = slot;
  }
  if (next != shown_ && next)
    SDL_SetCursor(next);
  shown_ = next;
  free_cursors(old); // after another one took its place
}

void sdl3_cursor::restore() {
  if (!active_)
    return;
  active_ = false;
  if (hidden_)
    SDL_ShowCursor();
  hidden_ = false;
  if (before_)
    SDL_SetCursor(before_);
  shown_ = before_ = nullptr;
  if (ImGui::GetCurrentContext())
    ImGui::GetIO().ConfigFlags &= ~ImGuiConfigFlags_NoMouseCursorChange;
}

void sdl3_cursor::release() {
  wanted_ = {};
  restore();
  free_cursors(cursors_);
  data_.reset();
}

} // namespace bdg::genie
