// MIT License © 2026 Binary Dice Games
/**
 * @file world_window.hpp
 * @brief The editor's World panel (docs/worlds.md): the map of the scenes of
 *        a `.world` asset. A window around the `WorldEditor` element
 *        (src/imgui/world_view.hpp), which does the drawing and the editing.
 */
#pragma once

#include <ui/forms/form.hpp>

namespace bdg::genie {

/// @brief The dockable World panel.
class world_window : public bdg::wish::form {
 public:
  explicit world_window(bison::dynamic&& base);

 protected:
  void on_init() override;
};

/// @brief Registers `"WorldWindow"` in the `"genie"` bison namespace.
void register_world_window();

} // namespace bdg::genie
