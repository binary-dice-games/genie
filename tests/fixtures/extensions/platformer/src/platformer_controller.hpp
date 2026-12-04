// MIT License © 2026 Binary Dice Games
/**
 * @file platformer_controller.hpp
 * @brief Example extension component: a 2D platformer player controller
 *        (spec/41_project_extensions/DESIGN.md section 6).
 */
#pragma once

#include "src/scene/component.hpp"

namespace platformer {

/**
 * @brief Moves the owning object's RigidbodyComponent from the "move" axis
 *        and jumps on "jump" while there is ground below.
 *
 * Fields: "run_speed", "jump_speed" (world units per second).
 */
class player_controller : public bdg::genie::component {
 public:
  explicit player_controller(bdg::bison::dynamic&& base) : component(std::move(base)) {}

  bdg::bison::dynamic_ptr clone_ptr() const override {
    bdg::bison::dynamic_ptr result{std::make_shared<player_controller>(bdg::bison::dynamic{})};
    clone_into(*result);
    return result;
  }
};

/// @brief Register "PlatformerPlayerController".
void register_player_controller();

} // namespace platformer
