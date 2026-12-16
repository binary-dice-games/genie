// MIT License © 2026 Binary Dice Games
/**
 * @file ui_panel.cpp
 * @brief `UiPanelComponent` registration (spec/44_game_ui/DESIGN.md 5.5).
 */
#include "src/game_ui/ui_panel.hpp"
#include "src/assets/asset_ref.hpp"
#include "src/scene/object_ref.hpp"

#include "src/editor/editor_icons.hpp"
#include "src/scripting/script_attributes.hpp"

#include <string>
#include <vector>

namespace bdg::genie {

using namespace bdg::bison;

ui_panel_transition ui_panel_component::transition() const {
  const key_t k = get_as<key_t>("transition"_key, "None"_key);
  if (k.id == "Fade"_key.id)
    return ui_panel_transition::fade;
  if (k.id == "Scale"_key.id)
    return ui_panel_transition::scale;
  if (k.id == "SlideLeft"_key.id)
    return ui_panel_transition::slide_left;
  if (k.id == "SlideRight"_key.id)
    return ui_panel_transition::slide_right;
  if (k.id == "SlideUp"_key.id)
    return ui_panel_transition::slide_up;
  if (k.id == "SlideDown"_key.id)
    return ui_panel_transition::slide_down;
  if (k.id == "Animation"_key.id)
    return ui_panel_transition::animation;
  return ui_panel_transition::none;
}

namespace {

key_t named(const char* name) {
  register_key_name(hash(name), name);
  return key_t{name};
}

} // namespace

void register_ui_panel() {
  auto proto = dynamic_ptr{"UiPanelComponent"_rkey, {}};
  int order = 1;
  auto flag = [&](const char* name, bool def, const char* label, const char* help) {
    proto->addField(named(name), field{def, attr<DisplayName>(label), attr<Description>(help),
                                           attr<Category>("Panel"), attr<Order>(order++)});
  };
  auto text = [&](const char* name, const char* label, const char* help) {
    proto->addField(named(name), field{std::string{}, attr<DisplayName>(label), attr<Description>(help),
                                           attr<Category>("Panel"), attr<Order>(order++)});
  };
  flag("open_on_start", false, "Open On Start", "Pushed when the scene starts. Panels not open are hidden.");
  flag("modal", false, "Modal",
       "Blocks pointer input below it (other UI and the world) and keeps focus inside it.");
  flag("close_on_back", true, "Close On Back", "The ui_cancel action (Escape, gamepad east) closes it.");
  flag("hide_below", true, "Hide Below",
       "Hide the panel underneath while open (screens); off for popups over the previous panel.");
  proto->addField(named("default_focus"),
      field{bison::key_t{0U}, attr<DisplayName>("Default Focus"),
          attr<Description>("Widget focused when it opens (empty: the first interactable)."), attr<Category>("Panel"),
          attr<Order>(order++), attr<Hidden>(), attr<ObjectRef>()});
  flag("remember_focus", true, "Remember Focus", "Returning to this panel restores its last focused widget.");
  proto->addField("transition"_rkey,
      field{"None"_rkey, attr<DisplayName>("Transition"),
          attr<Description>("How it opens and closes (unscaled time). Animation plays \"open\"/\"close\" on its "
                            "AnimationComponent."),
          attr<Enum>(Enum::table{{"None", 0}, {"Fade", 1}, {"Scale", 2}, {"SlideLeft", 3}, {"SlideRight", 4},
              {"SlideUp", 5}, {"SlideDown", 6}, {"Animation", 7}}),
          attr<Category>("Panel"), attr<Order>(order++)});
  proto->addField("transition_time"_rkey,
      field{0.15f, attr<DisplayName>("Transition Time"), attr<Description>("Seconds, unscaled."),
          attr<Range>(0.0, 5.0), attr<Category>("Panel"), attr<Order>(order++)});
  flag("pause_game", false, "Pause Game", "While open, the game time scale is 0 (menus keep running).");
  proto->addField(named("open_sound"),
      field{std::string{}, attr<DisplayName>("Open Sound"), attr<Description>("Sound asset played when it opens."), attr<Category>("Panel"),
          attr<Order>(order++), attr<Hidden>(), attr<AssetRef>("SoundAsset")});
  proto->addField(named("close_sound"),
      field{std::string{}, attr<DisplayName>("Close Sound"), attr<Description>("Sound asset played when it closes."), attr<Category>("Panel"),
          attr<Order>(order++), attr<Hidden>(), attr<AssetRef>("SoundAsset")});
  proto->addMethod("open"_rkey,
      method{[](dynamic& self, const dynamic&) -> dynamic {
               static_cast<ui_panel_component&>(self).request_open();
               return {};
             },
          attr<DisplayName>("open"), attr<Scriptable>(), attr<ScriptArgs>(std::vector<std::string>{}),
          attr<Description>("Open the panel (or pop back to it), on the next UI input pass.")});
  proto->addMethod("close"_rkey,
      method{[](dynamic& self, const dynamic&) -> dynamic {
               static_cast<ui_panel_component&>(self).request_close();
               return {};
             },
          attr<DisplayName>("close"), attr<Scriptable>(), attr<ScriptArgs>(std::vector<std::string>{}),
          attr<Description>("Close the panel and those above it, on the next UI input pass.")});
  proto->addMethod("is_open"_rkey,
      method{[](dynamic& self, const dynamic&) -> dynamic {
               dynamic result;
               result["value"_key] = static_cast<ui_panel_component&>(self).is_open();
               return result;
             },
          attr<DisplayName>("is_open"), attr<Scriptable>(), attr<ScriptArgs>(std::vector<std::string>{}),
          attr<Description>("Whether the panel is in its canvas's panel stack.")});
  (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("UI Panel"));
  (*proto)[dynamic::CLASS].addAttribute(attr<Category>("UI"));
  (*proto)[dynamic::CLASS].addAttribute(attr<EditorIcon>(genie_icon("ui_panel"), 44));
  (*proto)[dynamic::CLASS].addAttribute(
      attr<Description>("A menu screen or popup: opened and closed as a stack, modal, with transitions."));
  dynamic::addClass("genie"_key, std::move(proto), "Component"_key,
      dynamic::make_factory<ui_panel_component>("genie"_key, "UiPanelComponent"_key));
}

} // namespace bdg::genie
