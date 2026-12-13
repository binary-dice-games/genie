// MIT License © 2026 Binary Dice Games
/**
 * @file ui_widgets.cpp
 * @brief Game UI widgets: interactable fields and `UiButtonComponent`
 *        (spec/44_game_ui/DESIGN.md sections 6.1, 6.2).
 */
#include "src/game_ui/ui_widgets.hpp"

#include "src/game_ui/ui_complex_widgets.hpp"
#include "src/game_ui/ui_panel.hpp"
#include "src/game_ui/ui_value_widgets.hpp"

#include "src/editor/editor_icons.hpp"
#include "src/math/field_vector_view.hpp"
#include "src/assets/asset_ref.hpp"
#include "src/scene/object_path.hpp"
#include "src/scripting/script_attributes.hpp"

#include <string>
#include <vector>

namespace bdg::genie {

using namespace bdg::bison;

namespace {

struct state_fields {
  ui_state state;
  const char* name;  ///< Field prefix, e.g. "hover".
  const char* label; ///< Inspector name, e.g. "Hover".
  color4 color;      ///< Default tint (DESIGN 6.1).
};

const state_fields kStates[] = {
    {ui_state::normal, "normal", "Normal", {1.0f, 1.0f, 1.0f, 1.0f}},
    {ui_state::hover, "hover", "Hover", {0.96f, 0.96f, 0.96f, 1.0f}},
    {ui_state::pressed, "pressed", "Pressed", {0.78f, 0.78f, 0.78f, 1.0f}},
    {ui_state::selected, "selected", "Selected", {0.96f, 0.96f, 0.96f, 1.0f}},
    {ui_state::disabled, "disabled", "Disabled", {0.78f, 0.78f, 0.78f, 0.5f}},
};

const state_fields& fields_of(ui_state state) {
  for (const state_fields& f : kStates)
    if (f.state == state)
      return f;
  return kStates[0];
}

key_t named(const std::string& name) {
  bison::register_key_name(bison::hash(name.c_str()), name);
  return key_t{name};
}

/// Adds the interactable fields (DESIGN 6.1) to @p proto.
} // namespace

void add_ui_interactable_fields(dynamic& proto) {
  proto.addField("interactable"_rkey,
      field{true, attr<DisplayName>("Interactable"),
          attr<Description>("Off: the Disabled state; ignores input."), attr<Category>("Interaction"),
          attr<Order>(1)});
  proto.addField("transition"_rkey,
      field{"SpriteSwap"_rkey, attr<DisplayName>("Transition"),
          attr<Description>("How the object shows its state: swap the mesh image, tint the mesh, or nothing."),
          attr<Enum>(Enum::table{{"None", 0}, {"ColorTint", 1}, {"SpriteSwap", 2}, {"Animation", 3}}),
          attr<Category>("Interaction"), attr<Order>(2)});
  proto.addField("target"_rkey,
      field{std::string{}, attr<DisplayName>("Target"),
          attr<Description>("Object whose look follows the state (empty: this object)."), attr<Hidden>(), attr<ObjectPath>(),
          attr<Category>("Interaction"), attr<Order>(4)});
  proto.addField("label"_rkey,
      field{std::string{}, attr<DisplayName>("Label"),
          attr<Description>("Label text object (empty: the first child with a TextComponent)."), attr<Hidden>(),
          attr<ObjectPath>("TextComponent"),
          attr<Category>("Interaction"), attr<Order>(5)});
  proto.addField("label_colors"_rkey,
      field{false, attr<DisplayName>("Tint Label"),
          attr<Description>("ColorTint also multiplies the label's colour."), attr<Category>("Interaction"),
          attr<Order>(6)});
  proto.addField("state_animations"_rkey,
      field{false, attr<DisplayName>("State Animations"),
          attr<Description>("Also play \"normal\", \"hover\", \"pressed\", \"selected\", \"disabled\" on the "
                            "target's AnimationComponent (always on with the Animation transition)."),
          attr<Category>("Interaction"), attr<Order>(7)});
  int order = 1;
  for (const state_fields& s : kStates) {
    proto.addField(named(std::string{s.name} + "_image"),
        field{std::string{}, attr<DisplayName>(std::string{s.label} + " Image"),
            attr<Description>("SpriteSwap: \"<atlas>#<image>\" shown in this state (empty: the Normal image)."),
            attr<Category>("States"), attr<Order>(order), attr<Hidden>(), attr<AssetRef>("AtlasImage")});
    proto.addField(named(std::string{s.name} + "_color"),
        field{std::vector<float>{s.color.r, s.color.g, s.color.b, s.color.a},
            attr<DisplayName>(std::string{s.label} + " Color"),
            attr<Description>("ColorTint: multiplied into the mesh colour in this state."), attr<Category>("States"),
            attr<Order>(order + 10), attr<ColorField>()});
    ++order;
  }
  proto.addField("fade_time"_rkey,
      field{0.1f, attr<DisplayName>("Fade Time"), attr<Description>("Seconds a ColorTint change takes."),
          attr<Range>(0.0, 5.0), attr<Category>("States"), attr<Order>(30)});
  proto.addField("hover_sound"_rkey,
      field{std::string{}, attr<DisplayName>("Hover Sound"),
          attr<Description>("Sound asset played when the pointer enters."), attr<Category>("Sounds"), attr<Hidden>(),
          attr<AssetRef>("SoundAsset"),
          attr<Order>(1)});
  proto.addField("press_sound"_rkey,
      field{std::string{}, attr<DisplayName>("Press Sound"), attr<Description>("Sound asset played on a click."),
          attr<Hidden>(), attr<AssetRef>("SoundAsset"),
          attr<Category>("Sounds"), attr<Order>(2)});
  proto.addField("disabled_sound"_rkey,
      field{std::string{}, attr<DisplayName>("Disabled Sound"),
          attr<Description>("Sound asset played when pressed while not interactable."), attr<Category>("Sounds"),
          attr<Hidden>(), attr<AssetRef>("SoundAsset"),
          attr<Order>(3)});
  proto.addField("tooltip"_rkey,
      field{std::string{}, attr<DisplayName>("Tooltip"), attr<Description>("Text or $$KEY shown on hover."),
          attr<Category>("Interaction"), attr<Order>(3)});
  proto.addField("nav_mode"_rkey,
      field{"Automatic"_rkey, attr<DisplayName>("Navigation"),
          attr<Description>("Gamepad/keyboard focus moves: Automatic (nearest in the direction; nav_* override), "
                            "Explicit (only nav_*), Horizontal/Vertical (automatic on one axis), None (not focusable)."),
          attr<Enum>(Enum::table{{"Automatic", 0}, {"Explicit", 1}, {"Horizontal", 2}, {"Vertical", 3}, {"None", 4}}),
          attr<Category>("Navigation"), attr<Order>(1)});
  int nav_order = 2;
  for (const auto& [name, label] : {std::pair{"nav_up", "Focus Up"}, std::pair{"nav_down", "Focus Down"},
           std::pair{"nav_left", "Focus Left"}, std::pair{"nav_right", "Focus Right"}}) {
    proto.addField(named(name), field{std::string{}, attr<DisplayName>(label),
                                    attr<Description>("Widget focused by this direction (overrides Automatic)."),
                                    attr<Category>("Navigation"), attr<Order>(nav_order++), attr<Hidden>(),
                                    attr<ObjectPath>()});
  }
}

const char* ui_state_name(ui_state state) {
  return fields_of(state).label;
}

// ── ui_interactable ─────────────────────────────────────────────────────────

bool ui_interactable::interactable() const {
  return get_as<bool>("interactable"_key, true);
}

ui_nav_mode ui_interactable::nav_mode() const {
  const key_t k = get_as<key_t>("nav_mode"_key, "Automatic"_key);
  return k.id == "Explicit"_key.id     ? ui_nav_mode::explicit_only
      : k.id == "Horizontal"_key.id ? ui_nav_mode::horizontal
      : k.id == "Vertical"_key.id   ? ui_nav_mode::vertical
      : k.id == "None"_key.id       ? ui_nav_mode::none
                                    : ui_nav_mode::automatic;
}

std::string ui_interactable::nav_target(ui_nav_dir dir) const {
  const key_t k = dir == ui_nav_dir::up ? "nav_up"_key
      : dir == ui_nav_dir::down        ? "nav_down"_key
      : dir == ui_nav_dir::left        ? "nav_left"_key
                                       : "nav_right"_key;
  return get_as<std::string>(k, std::string{});
}

ui_transition ui_interactable::transition() const {
  const key_t k = get_as<key_t>("transition"_key, "SpriteSwap"_key);
  return k.id == "None"_key.id    ? ui_transition::none
      : k.id == "ColorTint"_key.id ? ui_transition::color_tint
      : k.id == "Animation"_key.id ? ui_transition::animation
                                   : ui_transition::sprite_swap;
}

std::string ui_interactable::state_image(ui_state state) const {
  const std::string own = get_as<std::string>(key_t{std::string{fields_of(state).name} + "_image"}, std::string{});
  if (!own.empty() || state == ui_state::normal)
    return own;
  return get_as<std::string>("normal_image"_key, std::string{});
}

color4 ui_interactable::state_color(ui_state state) const {
  const state_fields& s = fields_of(state);
  const field* f = findField(key_t{std::string{s.name} + "_color"});
  return f ? static_cast<color4>(color4_field_view(const_cast<field&>(*f))) : s.color;
}

float ui_interactable::fade_time() const {
  return get_as<float>("fade_time"_key, 0.1f);
}

std::string ui_interactable::sound(const char* field_name) const {
  return get_as<std::string>(key_t{field_name}, std::string{});
}

// ── UiButtonComponent ───────────────────────────────────────────────────────

ui_click_on ui_button_component::click_on() const {
  return get_as<key_t>("click_on"_key, "Release"_key).id == "Press"_key.id ? ui_click_on::press
                                                                         : ui_click_on::release;
}

bool ui_button_component::repeat() const {
  return get_as<bool>("repeat"_key, false);
}

float ui_button_component::hold_time() const {
  return get_as<float>("hold_time"_key, 0.0f);
}

// ── Registration ────────────────────────────────────────────────────────────

void register_ui_widgets() {
  register_ui_panel();
  register_ui_value_widgets();
  register_ui_complex_widgets();
  auto proto = dynamic_ptr{"UiButtonComponent"_rkey, {}};
  add_ui_interactable_fields(*proto);
  proto->addField("click_on"_rkey,
      field{"Release"_rkey, attr<DisplayName>("Click On"),
          attr<Description>("Release: click when released over the button. Press: click as soon as it is pressed."),
          attr<Enum>(Enum::table{{"Release", 0}, {"Press", 1}}), attr<Category>("Button"), attr<Order>(1)});
  proto->addField("repeat"_rkey,
      field{false, attr<DisplayName>("Repeat"),
          attr<Description>("Held: click after 0.4 s, then every 0.1 s (steppers)."), attr<Category>("Button"),
          attr<Order>(2)});
  proto->addField("hold_time"_rkey,
      field{0.0f, attr<DisplayName>("Hold Time"),
          attr<Description>("> 0: seconds the button must be held to click (hold to confirm)."),
          attr<Range>(0.0, 10.0), attr<Category>("Button"), attr<Order>(3)});
  proto->addField("on_click"_rkey,
      field{dynamic_ptr{}, attr<DisplayName>("On Click"),
          attr<Description>("Actions run on each click, in order (UiAction entries 0..n-1; spec/44_game_ui 8.1)."),
          attr<Category>("Button"), attr<Order>(4)});
  proto->addMethod("click"_rkey,
      method{[](dynamic& self, const dynamic&) -> dynamic {
               static_cast<ui_button_component&>(self).click();
               return {};
             },
          attr<DisplayName>("click"), attr<Scriptable>(), attr<ScriptArgs>(std::vector<std::string>{}),
          attr<Description>("Click the button (published on the next UI input pass).")});
  proto->addMethod("progress"_rkey,
      method{[](dynamic& self, const dynamic&) -> dynamic {
               dynamic result;
               result["value"_key] = static_cast<ui_button_component&>(self).progress();
               return result;
             },
          attr<DisplayName>("progress"), attr<Scriptable>(), attr<ScriptArgs>(std::vector<std::string>{}),
          attr<Description>("Hold-to-confirm progress, 0..1.")});
  (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("UI Button"));
  (*proto)[dynamic::CLASS].addAttribute(attr<Category>("UI"));
  (*proto)[dynamic::CLASS].addAttribute(attr<EditorIcon>(genie_icon("component"), 44));
  (*proto)[dynamic::CLASS].addAttribute(
      attr<Description>("A clickable image: state images or tints, sounds, and a ui_click event."));
  dynamic::addClass("genie"_key, std::move(proto), "Component"_key,
      dynamic::make_factory<ui_button_component>("genie"_key, "UiButtonComponent"_key));
}

} // namespace bdg::genie
