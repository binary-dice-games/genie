// MIT License © 2026 Binary Dice Games
/// @file injected_input.cpp
/// @brief See injected_input.hpp.
#include "src/imgui/injected_input.hpp"

#ifdef WISH_IMGUI_ENABLED

#include <SDL3/SDL_mouse.h>
#include <imgui.h>

#include <unordered_map>

namespace bdg::genie {

namespace {

ImGuiKey imgui_key(const std::string& name) {
  static const auto table = [] {
    std::unordered_map<std::string, ImGuiKey> t = {{"space", ImGuiKey_Space}, {"enter", ImGuiKey_Enter},
        {"escape", ImGuiKey_Escape}, {"tab", ImGuiKey_Tab}, {"backspace", ImGuiKey_Backspace},
        {"up", ImGuiKey_UpArrow}, {"down", ImGuiKey_DownArrow}, {"left", ImGuiKey_LeftArrow},
        {"right", ImGuiKey_RightArrow}, {"left_shift", ImGuiKey_LeftShift}, {"right_shift", ImGuiKey_RightShift},
        {"left_ctrl", ImGuiKey_LeftCtrl}, {"right_ctrl", ImGuiKey_RightCtrl}, {"left_alt", ImGuiKey_LeftAlt},
        {"right_alt", ImGuiKey_RightAlt}, {"delete", ImGuiKey_Delete}, {"insert", ImGuiKey_Insert},
        {"home", ImGuiKey_Home}, {"end", ImGuiKey_End}, {"page_up", ImGuiKey_PageUp},
        {"page_down", ImGuiKey_PageDown}, {"minus", ImGuiKey_Minus}, {"equal", ImGuiKey_Equal},
        {"comma", ImGuiKey_Comma}, {"period", ImGuiKey_Period}, {"slash", ImGuiKey_Slash},
        {"backslash", ImGuiKey_Backslash}, {"semicolon", ImGuiKey_Semicolon}, {"apostrophe", ImGuiKey_Apostrophe},
        {"left_bracket", ImGuiKey_LeftBracket}, {"right_bracket", ImGuiKey_RightBracket},
        {"grave", ImGuiKey_GraveAccent}};
    for (int i = 0; i < 26; ++i)
      t[std::string(1, static_cast<char>('a' + i))] = static_cast<ImGuiKey>(ImGuiKey_A + i);
    for (int i = 0; i < 10; ++i)
      t[std::string(1, static_cast<char>('0' + i))] = static_cast<ImGuiKey>(ImGuiKey_0 + i);
    for (int i = 0; i < 12; ++i)
      t["f" + std::to_string(i + 1)] = static_cast<ImGuiKey>(ImGuiKey_F1 + i);
    return t;
  }();
  const auto it = table.find(name);
  return it == table.end() ? ImGuiKey_None : it->second;
}

/// The modifier a key counts as, besides itself.
ImGuiKey modifier_of(const std::string& name) {
  if (name == "left_ctrl" || name == "right_ctrl")
    return ImGuiMod_Ctrl;
  if (name == "left_shift" || name == "right_shift")
    return ImGuiMod_Shift;
  if (name == "left_alt" || name == "right_alt")
    return ImGuiMod_Alt;
  return ImGuiKey_None;
}

int mouse_button(const std::string& name) {
  return name == "mouse_right" ? ImGuiMouseButton_Right
      : name == "mouse_middle" ? ImGuiMouseButton_Middle
                               : ImGuiMouseButton_Left;
}

/// Sends a key or mouse button up or down.
void send_control(ImGuiIO& io, const std::string& name, bool down) {
  if (name.rfind("mouse_", 0) == 0) {
    io.AddMouseButtonEvent(mouse_button(name), down);
  } else if (const ImGuiKey key = imgui_key(name); key != ImGuiKey_None) {
    if (const ImGuiKey mod = modifier_of(name); mod != ImGuiKey_None)
      io.AddKeyEvent(mod, down);
    io.AddKeyEvent(key, down);
  }
}

} // namespace

void feed_injected_input(input_injector& injector) {
  using kind = injected_step::kind;
  ImGuiIO& io = ImGui::GetIO();
  const injected_state before = injector.state();
  const auto steps = injector.next_frame();

  // The person's own mouse takes over as soon as it moves.
  static thread_local ImVec2 last_real{0.0f, 0.0f};
  ImVec2 real{0.0f, 0.0f};
  SDL_GetMouseState(&real.x, &real.y);
  if (real.x != last_real.x || real.y != last_real.y)
    injector.yield_mouse();
  last_real = real;

  const auto pointer = [&] {
    if (const auto mouse = injector.state().mouse)
      io.AddMousePosEvent((*mouse)[0] * io.DisplaySize.x, (*mouse)[1] * io.DisplaySize.y);
  };
  pointer();
  for (const injected_step& step : steps) {
    switch (step.what) {
    case kind::mouse_button:
    case kind::key:
      send_control(io, step.name, step.down);
      break;
    case kind::wheel:
      io.AddMouseWheelEvent(step.x, step.y);
      break;
    case kind::text:
      io.AddInputCharactersUTF8(step.name.c_str());
      break;
    case kind::release_all:
      for (const auto& [name, value] : before.controls)
        send_control(io, name, false);
      break;
    default:
      break; // positions are sent above; controls and actions only concern input_manager
    }
  }
}

} // namespace bdg::genie

#endif // WISH_IMGUI_ENABLED
