// MIT License © 2026 Binary Dice Games
/**
 * @file injected_input.hpp
 * @brief Feeds an `input_injector`'s steps to Dear ImGui.
 */
#pragma once

#include "src/input/input_injector.hpp"

namespace bdg::genie {

/**
 * @brief Play this frame's injected steps into the current ImGui context.
 *
 * Call after the platform backend's NewFrame and before `ImGui::NewFrame()`:
 * the injected pointer position then wins over the real mouse, which takes
 * over again when the person moves it.
 */
void feed_injected_input(input_injector& injector);

} // namespace bdg::genie
