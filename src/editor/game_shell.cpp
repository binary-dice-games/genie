// MIT License © 2026 Binary Dice Games
/// @file game_shell.cpp
/// @brief Implementation of the GameShell form (game_shell.hpp).
#include "src/editor/game_shell.hpp"

#include "src/editor/editor_ui_util.hpp"
#include "src/server/genie_context.hpp"

#include "src/rmi/shared/ids.hpp"

#include <ui/ui_importer.hpp>

namespace bdg::genie {

using namespace bdg::bison;

namespace {

/// Imgui window flags: NoTitleBar | NoScrollbar | NoScrollWithMouse | NoBackground.
constexpr int32_t kPlayerWindowFlags = 1 | 8 | 16 | 128;
/// ImGuiDockNodeFlags_NoWindowMenuButton | ImGuiDockNodeFlags_NoTabBar: the
/// player is chrome-free -- no tab or menu arrow over the game, and the
/// whole window height goes to it (so a pixel-snapped camera gets whole
/// zoom steps: 720 px / 360 units = 2x).
constexpr int32_t kDockspaceFlags = 16384 | 4096;

std::string layout_json(const std::string& scene, const std::string& window_path) {
  return "{\"type\":\"DockSpaceViewport\",\"id\":\"genie_game\",\"flags\":" + std::to_string(kDockspaceFlags) +
      ",\"children\":{"
      "\"game\":{\"type\":\"Window\",\"title\":\"Game\",\"width\":800,\"height\":600,\"flags\":" +
      std::to_string(kPlayerWindowFlags) +
      ",\"children\":{\"view\":{\"type\":\"Viewport\",\"scene\":\"" + scene +
      "\",\"width\":-1,\"height\":-1,\"game_view\":true,\"order\":0}}},"
      "\"layout\":{\"type\":\"DockLayout\",\"version\":1,\"children\":{"
      "\"root\":{\"type\":\"DockArea\",\"windows\":\"" + window_path + "\",\"focused\":\"" + window_path +
      "\"}}}}}";
}

} // namespace

void game_shell::on_init() {
  internal_root_key_ = next_available_key("__genie_game_shell_");
  window_path_ = internal_root_key_ + "_game";
  // The player always shows the active scene (spec/35_async_loading section
  // 4); "scene" only names the one it starts with.
  auto tree = wish::import_json(layout_json("*", window_path_));
  auto& c = ctx();
  for (auto& [key, elem] : tree) {
    key_t id = rmi::shared::generate_id();
    c.put_object(id, elem);
    elem["__wish_id"_key] = id;
  }
  tree.with("game", [&](const auto& e) { (*e)["__path__"_key] = window_path_; });
  tree.with("game.view", [&](const auto& e) { view_ = e; });
  sess().ui_objects.merge(std::move(tree), internal_root_key_);
}

dynamic game_shell::on_set(const dynamic& patch) {
  if (auto* v = patch.findField<std::string>("scene"_key); v && !v->empty()) {
    register_key_name(hash(v->c_str()), *v);
    auto& gs = static_cast<context&>(sess());
    if (gs.scene_manager && gs.scene_manager->find(key_t{*v}))
      gs.scene_manager->set_active(key_t{*v});
  }
  return patch;
}

void register_game_shell() {
  auto proto = dynamic_ptr{"GameShell"_rkey, {}};
  proto->addField(
      "scene"_rkey,
      field{std::string{}, attr<DisplayName>("Scene"), attr<Description>("Name of the loaded scene to play."),
          attr<Category>("Content")});
  proto->addMethod(
      "__setter"_rkey,
      method{[](dynamic& s, const dynamic& p) -> dynamic { return static_cast<game_shell&>(s).on_set(p); }});
  (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("GameShell"));
  (*proto)[dynamic::CLASS].addAttribute(attr<Description>(
      "The player: a full-window in-game view with no editor panels. See "
      "spec/21_editor_ux/DESIGN.md."));
  dynamic::addClass(
      "genie"_key,
      std::move(proto),
      key_t{0U},
      dynamic::make_factory<game_shell>("genie"_key, "GameShell"_key));
}

} // namespace bdg::genie
