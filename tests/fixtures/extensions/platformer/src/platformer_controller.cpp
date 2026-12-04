// MIT License © 2026 Binary Dice Games
/// @file platformer_controller.cpp
/// @brief Registers PlatformerPlayerController.
#include "platformer_controller.hpp"

#include "src/extensions/extension.hpp"

namespace platformer {

using namespace bdg::bison;

void register_player_controller() {
  auto proto = dynamic_ptr{"PlatformerPlayerController"_rkey, {}};
  proto->addField(
      "run_speed"_rkey,
      field{float{100.0f}, attr<DisplayName>("Run Speed"), attr<Category>("Movement")});
  proto->addField(
      "jump_speed"_rkey,
      field{float{200.0f}, attr<DisplayName>("Jump Speed"), attr<Category>("Movement")});
  (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("Platformer Player Controller"));
  (*proto)[dynamic::CLASS].addAttribute(attr<Category>("Platformer"));
  (*proto)[dynamic::CLASS].addAttribute(attr<Description>(
      "Runs and jumps the object's RigidbodyComponent from the \"move\" and \"jump\" actions."));
  bdg::genie::register_component_class(
      std::move(proto), dynamic::make_factory<player_controller>("genie"_key, "PlatformerPlayerController"_key));
}

} // namespace platformer
