// MIT License © 2026 Binary Dice Games
/// @file game_shell.cpp
/// @brief Implementation of the GameShell form (game_shell.hpp).
#include "src/editor/game_shell.hpp"

#include "src/editor/editor_ui_util.hpp"
#include "src/editor/performance_window.hpp"
#include "src/config/config.hpp"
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
/// ImGuiWindowFlags_NoDocking: the performance overlay floats over the game.
constexpr int32_t kOverlayWindowFlags = 1 << 19;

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
  static_cast<context&>(sess()).owns_window = true; // spec/44_game_ui section 8.2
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

  if (!config::get_as<bool>("perf.allow", true))
    return;
  auto shortcut = wish::ui_element_ptr::create("wish"_key, "Shortcut"_key);
  shortcut_id_ = rmi::shared::generate_id();
  c.put_object(shortcut_id_, shortcut);
  shortcut["__wish_id"_key] = shortcut_id_;
  (*shortcut)["keys"_key] = config::get_as<std::string>("perf.key", "F3");
  (*shortcut)["scope"_key] = std::string{"app"};
  (*shortcut)["order"_key] = int32_t{1};
  // A child of the game window, so it is drawn (and so polled) every frame.
  auto& objects = sess().ui_objects;
  if (auto it = objects.find(internal_root_key_ + ".game"); it != objects.end() && it->second) {
    objects[internal_root_key_ + ".game.perf_key"] = shortcut;
    if (auto* children = it->second->findField<dynamic_ptr>("children"_key); children && *children)
      (**children)["perf_key"_key] = dynamic_ptr{shortcut};
    it->second->refresh_children_order();
  }
}

void game_shell::on_event(key_t widget_id, key_t event_name, const dynamic&) {
  if (!shortcut_id_.id || widget_id != shortcut_id_ || event_name != "pressed"_key)
    return;
  auto lock = wish::context_wlock{*sync_ctx_};
  dispatch_scope scope{*lock};
  show_performance(static_cast<perf_view>((static_cast<int>(perf_view_) + 1) % 3));
}

void game_shell::show_performance(perf_view view) {
  if (!shortcut_id_.id) // perf.allow: false
    return;
  perf_view_ = view;
  auto& objects = sess().ui_objects;
  if (!performance_) {
    if (view == perf_view::hidden)
      return;
    performance_ = dynamic::instantiate<performance_window>("genie"_key, "PerformanceWindow"_key);
    performance_->init(ctx(), sync_ctx_);
    for (auto& [path, elem] : objects) {
      if (!elem || path.find('.') != std::string::npos)
        continue;
      auto h = sess().top_level_handlers.find(key_t{path});
      if (h == sess().top_level_handlers.end() || h->second != performance_.get())
        continue;
      performance_path_ = path;
      (*elem)["closable"_key] = false;
      (*elem)["flags"_key] = kOverlayWindowFlags;
      (*elem)["pos_x"_key] = int32_t{8};
      (*elem)["pos_y"_key] = int32_t{8};
      break;
    }
  }
  auto it = objects.find(performance_path_);
  if (it == objects.end() || !it->second)
    return;
  (*it->second)["visible"_key] = view != perf_view::hidden;
  performance_->set_compact(view == perf_view::compact);
  performance_->set_collecting(view != perf_view::hidden);
}

dynamic game_shell::on_set(const dynamic& patch) {
  if (auto* v = patch.findField<std::string>("scene"_key); v && !v->empty()) {
    register_key_name(hash(v->c_str()), *v);
    auto& gs = static_cast<context&>(sess());
    if (gs.scene_manager && gs.scene_manager->find(key_t{*v}))
      gs.scene_manager->set_active(key_t{*v});
  }
  if (auto* v = patch.findField<std::string>("perf"_key); v)
    show_performance(*v == "full" ? perf_view::full : *v == "compact" ? perf_view::compact : perf_view::hidden);
  return patch;
}

void register_game_shell() {
  auto proto = dynamic_ptr{"GameShell"_rkey, {}};
  proto->addField(
      "scene"_rkey,
      field{std::string{}, attr<DisplayName>("Scene"), attr<Description>("Name of the loaded scene to play."),
          attr<Category>("Content")});
  proto->addField(
      "perf"_rkey,
      field{std::string{"hidden"}, attr<DisplayName>("Performance"),
          attr<Description>("Performance overlay: \"hidden\", \"compact\" or \"full\"."),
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
