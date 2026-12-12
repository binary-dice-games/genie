// MIT License © 2026 Binary Dice Games
/// @file player_shell.cpp
/// @brief Implementation of the player-only GameShell (player_shell.hpp).
#include "src/player/player_shell.hpp"

#include "src/config/config.hpp"
#include "src/server/genie_context.hpp"
#include "src/server/scene_manager.hpp"

#include "src/rmi/shared/ids.hpp"

#include <ui/ui_importer.hpp>

#include <string>

namespace bdg::genie {

using namespace bdg::bison;

namespace {

/// NoTitleBar | NoResize | NoMove | NoScrollbar | NoScrollWithMouse |
/// NoBackground | NoBringToFrontOnFocus | NoDocking: a plain window covering
/// the whole player (the renderer sizes it).
constexpr int32_t kPlayerWindowFlags = 1 | 2 | 4 | 8 | 16 | 128 | 8192 | (1 << 19);

std::string layout_json() {
  return "{\"type\":\"Window\",\"title\":\"Game\",\"width\":800,\"height\":600,\"pos_x\":0,\"pos_y\":0,"
         "\"flags\":" +
      std::to_string(kPlayerWindowFlags) +
      ",\"children\":{\"view\":{\"type\":\"Viewport\",\"scene\":\"*\",\"width\":-1,\"height\":-1,"
      "\"game_view\":true,\"edge_to_edge\":true,\"order\":0}}}";
}

} // namespace

void player_shell::on_init() {
  internal_root_key_ = next_available_key("__genie_game_shell_");
  auto& gs = static_cast<context&>(sess());
  gs.owns_window = true; // spec/44_game_ui section 8.2
  auto tree = wish::import_json(layout_json());
  auto& c = ctx();
  for (auto& [key, elem] : tree) {
    key_t id = rmi::shared::generate_id();
    c.put_object(id, elem);
    elem["__wish_id"_key] = id;
  }
  sess().ui_objects.merge(std::move(tree), internal_root_key_);
  if (auto it = sess().ui_objects.find(internal_root_key_); it != sess().ui_objects.end())
    gs.player_window = it->second; // sized by the renderer
  // The game keeps the framing and ratio of its configured resolution.
  const auto width = config::get_as<int32_t>("video.width", 1280);
  const auto height = config::get_as<int32_t>("video.height", 720);
  if (auto it = sess().ui_objects.find(internal_root_key_ + ".view");
      it != sess().ui_objects.end() && width > 0 && height > 0)
    (*it->second)["reference_size"_key] = std::vector<float>{static_cast<float>(width), static_cast<float>(height)};
}

dynamic player_shell::on_set(const dynamic& patch) {
  if (auto* v = patch.findField<std::string>("scene"_key); v && !v->empty()) {
    register_key_name(hash(v->c_str()), *v);
    auto& gs = static_cast<context&>(sess());
    if (gs.scene_manager && gs.scene_manager->find(key_t{*v}))
      gs.scene_manager->set_active(key_t{*v});
  }
  return patch;
}

void register_player_shell() {
  auto proto = dynamic_ptr{"GameShell"_rkey, {}};
  proto->addField(
      "scene"_rkey,
      field{std::string{}, attr<DisplayName>("Scene"), attr<Description>("Name of the loaded scene to play."),
          attr<Category>("Content")});
  proto->addMethod(
      "__setter"_rkey,
      method{[](dynamic& s, const dynamic& p) -> dynamic { return static_cast<player_shell&>(s).on_set(p); }});
  (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("GameShell"));
  (*proto)[dynamic::CLASS].addAttribute(attr<Description>("The player: a full-window in-game view."));
  dynamic::addClass(
      "genie"_key,
      std::move(proto),
      key_t{0U},
      dynamic::make_factory<player_shell>("genie"_key, "GameShell"_key));
}

} // namespace bdg::genie
