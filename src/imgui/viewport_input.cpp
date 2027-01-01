// MIT License © 2026 Binary Dice Games
/**
 * @file viewport_input.cpp
 * @brief Routing of pointer and text input to the game UI.
 */
#include "src/imgui/viewport_common.hpp"
#include "src/editor/editor_icons.hpp"
#include "src/game_ui/ui_manager.hpp"
#include "src/input/input_manager.hpp"
#include "src/input/touch_overlay.hpp"
#include "src/logging/genie_log.hpp"
#include "src/math/view_2d.hpp"
#include "src/render/post_chain.hpp"
#include "src/scene/scene.hpp"
#include "src/server/genie_context.hpp"

#include <SDL3/SDL_keyboard.h>
#include <imgui.h>

#include <algorithm>
#include <optional>
#include <string>

#ifdef WISH_IMGUI_ENABLED

namespace bdg::genie::viewport {

using namespace bdg::bison;
namespace wish = bdg::wish;

/// Appends code point @p c to @p out as UTF-8.
void append_utf8(std::string& out, unsigned int c) {
  if (c < 0x80) {
    out += static_cast<char>(c);
  } else if (c < 0x800) {
    out += static_cast<char>(0xC0 | (c >> 6));
    out += static_cast<char>(0x80 | (c & 0x3F));
  } else if (c < 0x10000) {
    out += static_cast<char>(0xE0 | (c >> 12));
    out += static_cast<char>(0x80 | ((c >> 6) & 0x3F));
    out += static_cast<char>(0x80 | (c & 0x3F));
  } else {
    out += static_cast<char>(0xF0 | (c >> 18));
    out += static_cast<char>(0x80 | ((c >> 12) & 0x3F));
    out += static_cast<char>(0x80 | ((c >> 6) & 0x3F));
    out += static_cast<char>(0x80 | (c & 0x3F));
  }
}

/// This frame's typed text and editing keys (spec/44_game_ui section 6.10).
/// IME composition text is not exposed by the ImGui SDL3 backend, so
/// `composition` stays empty; committed IME text arrives as typed text.
ui_text_entry read_text_entry() {
  ImGuiIO& io = ImGui::GetIO();
  ui_text_entry entry;
  for (int i = 0; i < io.InputQueueCharacters.Size; ++i) {
    unsigned int c = io.InputQueueCharacters[i];
    if (c >= 0xD800 && c <= 0xDBFF && i + 1 < io.InputQueueCharacters.Size) { // UTF-16 surrogate pair
      const unsigned int low = io.InputQueueCharacters[i + 1];
      if (low >= 0xDC00 && low <= 0xDFFF) {
        c = 0x10000 + ((c - 0xD800) << 10) + (low - 0xDC00);
        ++i;
      }
    }
    if (c >= 0x20 && c != 0x7F)
      append_utf8(entry.typed, c);
  }
  entry.shift = io.KeyShift;
  entry.ctrl = io.KeyCtrl;
  const std::pair<ImGuiKey, ui_edit_key> keys[] = {{ImGuiKey_LeftArrow, ui_edit_key::left},
      {ImGuiKey_RightArrow, ui_edit_key::right}, {ImGuiKey_UpArrow, ui_edit_key::up},
      {ImGuiKey_DownArrow, ui_edit_key::down}, {ImGuiKey_Home, ui_edit_key::home}, {ImGuiKey_End, ui_edit_key::end},
      {ImGuiKey_Backspace, ui_edit_key::backspace}, {ImGuiKey_Delete, ui_edit_key::del},
      {ImGuiKey_Enter, ui_edit_key::enter}, {ImGuiKey_KeypadEnter, ui_edit_key::enter}};
  for (const auto& [key, edit] : keys)
    if (ImGui::IsKeyPressed(key, true))
      entry.keys.push_back(edit);
  if (io.KeyCtrl) {
    const std::pair<ImGuiKey, ui_edit_key> shortcuts[] = {{ImGuiKey_A, ui_edit_key::select_all},
        {ImGuiKey_C, ui_edit_key::copy}, {ImGuiKey_X, ui_edit_key::cut}, {ImGuiKey_V, ui_edit_key::paste}};
    for (const auto& [key, edit] : shortcuts)
      if (ImGui::IsKeyPressed(key, false))
        entry.keys.push_back(edit);
    entry.typed.clear(); // Ctrl+letter is a shortcut, not text
  }
  return entry;
}

/// Starts or stops SDL text input (IME, on-screen keyboards) as the game
/// UI starts or stops editing a text field, and places the IME window.
void update_sdl_text_input(bool active, const std::optional<rect>& area) {
  static SDL_Window* started = nullptr;
  SDL_Window* window = SDL_GetKeyboardFocus();
  if (started && (!active || started != window)) {
    SDL_StopTextInput(started);
    started = nullptr;
  }
  if (!active || !window)
    return;
  if (!started) {
    SDL_StartTextInput(window);
    started = window;
  }
  if (area) {
    // The game view's screen units are ImGui coordinates; SDL wants them
    // relative to the window.
    const ImVec2 origin = ImGui::GetMainViewport()->Pos;
    SDL_Rect r{static_cast<int>(area->min.x - origin.x), static_cast<int>(area->min.y - origin.y),
        std::max(1, static_cast<int>(area->max.x - area->min.x)),
        std::max(1, static_cast<int>(area->max.y - area->min.y))};
    SDL_SetTextInputArea(window, &r, 0);
  }
}

view_pointer read_view_pointer(const context& gs) {
  const auto overlay = gs.input_manager ? gs.input_manager->get_touch_overlay() : nullptr;
  if (const auto& finger = overlay ? overlay->pointer() : std::nullopt) {
    const vec2 at = finger->at + to_vec(ImGui::GetMainViewport()->Pos);
    const rect view{to_vec(ImGui::GetItemRectMin()), to_vec(ImGui::GetItemRectMax())};
    return {at, view.contains(at), finger->down, finger->pressed, true};
  }
  view_pointer mouse{to_vec(ImGui::GetMousePos()), ImGui::IsItemHovered(), ImGui::IsMouseDown(ImGuiMouseButton_Left),
      ImGui::IsMouseClicked(ImGuiMouseButton_Left), false};
  // A finger on a touch control moves the mouse too: not over the game.
  if (overlay && overlay->owns_pointer())
    mouse.inside = mouse.down = mouse.clicked = false;
  return mouse;
}

bool route_ui_input(const wish::context& s, const view_2d& base, scene& sc) {
  const auto& gs = static_cast<const context&>(s);
  if (!gs.ui_manager || gs.simulation_now() != context::simulation_state::running || gs.scene_waiting ||
      (gs.input_manager && gs.input_manager->captured())) {
    if (gs.input_manager && gs.input_manager->text_input_active()) {
      gs.input_manager->set_text_input_active(false);
      update_sdl_text_input(false, std::nullopt);
    }
    return false;
  }
  const view_pointer from = read_view_pointer(gs);
  ui_pointer pointer;
  pointer.inside = from.inside;
  pointer.screen = from.screen;
  pointer.down = from.down;
  if (from.inside && !from.finger)
    pointer.wheel = {ImGui::GetIO().MouseWheelH, ImGui::GetIO().MouseWheel};
  // Gamepad/keyboard navigation from the "UI" action map (DESIGN 5.6).
  const ui_nav_input nav = gs.input_manager ? read_ui_nav_input(*gs.input_manager) : ui_nav_input{};
  const bool editing = gs.ui_manager->wants_text_input();
  if (editing)
    gs.ui_manager->set_clipboard(
        [] {
          const char* text = ImGui::GetClipboardText();
          return std::string{text ? text : ""};
        },
        [](const std::string& text) { ImGui::SetClipboardText(text.c_str()); });
  const ui_text_entry text = editing ? read_text_entry() : ui_text_entry{};
  const ImGuiViewport* window = ImGui::GetMainViewport();
  gs.ui_manager->set_window({to_vec(window->Pos), to_vec(window->Pos) + to_vec(window->Size)});
  const bool consumed = gs.ui_manager->process_input(sc, base, pointer, ImGui::GetIO().DeltaTime, nav, text);
  // Typing in a field must not drive gameplay actions (DESIGN 6.10).
  const bool now_editing = gs.ui_manager->wants_text_input();
  if (gs.input_manager)
    gs.input_manager->set_text_input_active(now_editing);
  update_sdl_text_input(now_editing, gs.ui_manager->text_input_area());
  return consumed;
}

} // namespace bdg::genie::viewport

#endif // WISH_IMGUI_ENABLED
