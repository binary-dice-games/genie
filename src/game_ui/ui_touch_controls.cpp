// MIT License © 2026 Binary Dice Games
/// @file ui_touch_controls.cpp
#include "src/game_ui/ui_touch_controls.hpp"

#include "src/editor/editor_icons.hpp"
#include "src/game_ui/ui_component_icon.hpp"
#include "src/scene/object_ref.hpp"

#include <utility>

namespace bdg::genie {

using namespace bdg::bison;

namespace {

/// Adds what every widget of this file shares to its class.
void finish(dynamic_ptr proto, const char* display, const char* help, dynamic::factory_fn factory) {
  field& cls = (*proto)[dynamic::CLASS];
  cls.addAttribute(attr<DisplayName>(display));
  cls.addAttribute(attr<Category>("UI"));
  cls.addAttribute(attr<EditorIcon>(ui_component_icon(display), 44));
  cls.addAttribute(attr<Description>(help));
  dynamic::addClass("genie"_key, std::move(proto), "Component"_key, std::move(factory));
}

void add_action_field(dynamic& proto, const char* category) {
  proto.addField(
      "action"_rkey,
      field{
          std::string{},
          attr<DisplayName>("Action"),
          attr<Description>("Input action it stands for: \"<map>/<action>\", or an action's name in any map."),
          attr<Category>(category),
          attr<Order>(1)});
}

} // namespace

bool ui_touch_controls_component::always() const {
  return get_as<key_t>("show"_key, "Touch"_key).id == "Always"_key.id;
}

touch_axes ui_touch_stick_component::axes() const {
  const key_t k = get_as<key_t>("axes"_key, "Both"_key);
  return k.id == "Horizontal"_key.id ? touch_axes::horizontal
      : k.id == "Vertical"_key.id    ? touch_axes::vertical
                                     : touch_axes::both;
}

void register_ui_touch_controls() {
  {
    auto proto = dynamic_ptr{"UiTouchControlsComponent"_rkey, {}};
    proto->addField(
        "show"_rkey,
        field{
            "Touch"_rkey,
            attr<DisplayName>("Show"),
            attr<Description>("Touch: on touch screens, while no gamepad is in use, and while a player has the device "
                              "touch. Always: on every device. Hidden in both cases while a panel is open in front."),
            attr<Enum>(Enum::table{{"Touch", 0}, {"Always", 1}}),
            attr<Category>("Touch Controls"),
            attr<Order>(1)});
    finish(
        proto,
        "UI Touch Controls",
        "Shows the touch buttons and sticks below it only while they are of use.",
        dynamic::make_factory<ui_touch_controls_component>("genie"_key, "UiTouchControlsComponent"_key));
  }
  {
    auto proto = dynamic_ptr{"UiTouchButtonComponent"_rkey, {}};
    add_ui_interactable_fields(*proto);
    add_action_field(*proto, "Touch Button");
    proto->addField(
        "value"_rkey,
        field{
            1.0f,
            attr<DisplayName>("Value"),
            attr<Description>("What an axis action gets while it is held, e.g. -1 for left."),
            attr<Category>("Touch Button"),
            attr<Order>(2)});
    finish(
        proto,
        "UI Touch Button",
        "A button on a touch screen that holds an input action.",
        dynamic::make_factory<ui_touch_button_component>("genie"_key, "UiTouchButtonComponent"_key));
  }
  {
    auto proto = dynamic_ptr{"UiTouchStickComponent"_rkey, {}};
    add_ui_interactable_fields(*proto);
    add_action_field(*proto, "Touch Stick");
    proto->addField(
        "axes"_rkey,
        field{
            "Both"_rkey,
            attr<DisplayName>("Axes"),
            attr<Description>("The directions it answers to."),
            attr<Enum>(Enum::table{{"Both", 0}, {"Horizontal", 1}, {"Vertical", 2}}),
            attr<Category>("Touch Stick"),
            attr<Order>(2)});
    proto->addField(
        "floating"_rkey,
        field{
            false,
            attr<DisplayName>("Floating"),
            attr<Description>("The base jumps to where the finger goes down in this rect, and back."),
            attr<Category>("Touch Stick"),
            attr<Order>(3)});
    proto->addField(
        "base"_rkey,
        field{
            bison::key_t{0U},
            attr<DisplayName>("Base"),
            attr<Description>("The child the knob moves in (empty: this object)."),
            attr<Hidden>(),
            attr<ObjectRef>(),
            attr<Category>("Touch Stick"),
            attr<Order>(4)});
    proto->addField(
        "knob"_rkey,
        field{
            bison::key_t{0U},
            attr<DisplayName>("Knob"),
            attr<Description>("The child of the base that follows the finger."),
            attr<Hidden>(),
            attr<ObjectRef>(),
            attr<Category>("Touch Stick"),
            attr<Order>(5)});
    proto->addField(
        "travel"_rkey,
        field{
            0.7f,
            attr<DisplayName>("Travel"),
            attr<Description>("The knob's way to full tilt; 1 is the radius of the base."),
            attr<Range>(0.05, 4.0),
            attr<Category>("Touch Stick"),
            attr<Order>(6)});
    proto->addField(
        "dead_zone"_rkey,
        field{
            0.15f,
            attr<DisplayName>("Dead Zone"),
            attr<Description>("The tilt that counts as none."),
            attr<Range>(0.0, 1.0),
            attr<Category>("Touch Stick"),
            attr<Order>(7)});
    finish(
        proto,
        "UI Touch Stick",
        "An analog stick on a touch screen that drives an axis input action.",
        dynamic::make_factory<ui_touch_stick_component>("genie"_key, "UiTouchStickComponent"_key));
  }
}

} // namespace bdg::genie
