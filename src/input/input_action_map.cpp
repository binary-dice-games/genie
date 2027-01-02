// MIT License © 2026 Binary Dice Games
/// @file input_action_map.cpp
/// @brief Implements input_action/input_action_map's collection helpers and
///        registers InputBinding/InputAction/InputActionMap.
#include "src/input/input_action_map.hpp"

#include "src/scene/object.hpp" // set_collection_entry() -- generic over any bison::dynamic

namespace bdg::genie {

using namespace bdg::bison;

void input_action::add_binding(key_t key, dynamic_ptr binding) {
  set_collection_entry(*this, "bindings"_key, key, std::move(binding));
}

void input_action::add_channel(key_t channel) {
  for (key_t existing : channels())
    if (existing.id == channel.id)
      return;

  // Numeric-index-only access (dynamic::size()/operator[](size_t)), not
  // forEach()+is<key_t>() filtering: every dynamic auto-carries a CLASS
  // field (a named, MSB-set key) whose *value* also happens to be a
  // key_t, so a type-only filter would wrongly count it as a channel
  // entry. size()/operator[](size_t) is scoped to the numeric-index
  // subset of fields_ (bison_object.hpp's own documented contract),
  // which a named key -- CLASS included -- is never part of.
  auto* channels_field = findField<dynamic_ptr>("channels"_key);
  dynamic_ptr fresh{key_t{0U}, {}};
  std::size_t next_index = 0;
  if (channels_field && *channels_field) {
    const dynamic& existing_coll = **channels_field;
    for (std::size_t i = 0; i < existing_coll.size(); ++i)
      fresh[next_index++] = existing_coll[i].as<key_t>();
  }
  fresh[next_index] = channel;
  (*this)["channels"_key] = fresh;
}

std::vector<key_t> input_action::channels() const {
  std::vector<key_t> out;
  auto* channels_field = findField<dynamic_ptr>("channels"_key);
  if (!channels_field || !*channels_field)
    return out;
  const dynamic& coll = **channels_field;
  out.reserve(coll.size());
  for (std::size_t i = 0; i < coll.size(); ++i)
    out.push_back(coll[i].as<key_t>());
  return out;
}

void input_action::for_each_binding(const std::function<void(key_t, input_binding&)>& fn) const {
  auto* bindings = findField<dynamic_ptr>("bindings"_key);
  if (!bindings || !*bindings)
    return;
  (*bindings)->forEachChild<input_binding>(fn);
}

void input_action_map::add_action(dynamic_ptr action) {
  if (!action)
    return;
  key_t name{action->get_as<std::string>("name"_key)};
  set_collection_entry(*this, "actions"_key, name, std::move(action));
}

input_action* input_action_map::find_action(key_t name) const {
  auto* actions = findField<dynamic_ptr>("actions"_key);
  if (!actions || !*actions)
    return nullptr;
  auto* action_field = (*actions)->findField<dynamic_ptr>(name);
  if (!action_field || !*action_field)
    return nullptr;
  return dynamic_cast<input_action*>(action_field->get());
}

void input_action_map::for_each_action(const std::function<void(key_t, input_action&)>& fn) const {
  auto* actions = findField<dynamic_ptr>("actions"_key);
  if (!actions || !*actions)
    return;
  (*actions)->forEachChild<input_action>(fn);
}

// ── registration ─────────────────────────────────────────────────────────

void register_input_binding() {
  auto proto = dynamic_ptr{"InputBinding"_rkey, {}};
  proto->addField(
      "device"_rkey,
      field{
          "keyboard"_key,
          attr<DisplayName>("Device"),
          attr<Description>("Which device family \"control\" resolves against: keyboard, mouse, or gamepad."),
          attr<Category>("Binding")});
  proto->addField(
      "control"_rkey,
      field{
          key_t{0U},
          attr<DisplayName>("Control"),
          attr<Description>(
              "The specific control on the device, e.g. \"w\", \"space\", \"mouse_left\", "
              "\"left_stick_x\", \"button_south\"."),
          attr<Category>("Binding")});
  proto->addField(
      "axis_role"_rkey,
      field{
          "none"_key,
          attr<DisplayName>("Axis Role"),
          attr<Description>(
              "How this binding combines into its action's resolved value: \"none\" (button, or a whole "
              "analog axis), \"positive\"/\"negative\" (Axis1D composite half), \"positive_x\"/"
              "\"negative_x\"/\"positive_y\"/\"negative_y\" (Axis2D 4-way composite half), or \"x\"/\"y\" "
              "(a whole analog axis feeding one Axis2D component)."),
          attr<Category>("Binding")});
  proto->addField(
      "scheme"_rkey,
      field{
          std::string{},
          attr<DisplayName>("Scheme"),
          attr<Description>(
              "Keyboard and mouse: the part of the keyboard this binding belongs to, e.g. \"left\", so that two "
              "players can share one keyboard."),
          attr<Category>("Binding")});
  proto->addField(
      "scale"_rkey,
      field{
          1.0f,
          attr<DisplayName>("Scale"),
          attr<Description>("Multiplier applied to this binding's sampled contribution before combining."),
          attr<Category>("Binding")});
  (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("Input Binding"));
  (*proto)[dynamic::CLASS].addAttribute(attr<Description>("One device control feeding an input_action."));
  dynamic::addClass(
      "genie"_key, std::move(proto), key_t{0U}, dynamic::make_factory<input_binding>("genie"_key, "InputBinding"_key));
}

void register_input_action() {
  auto proto = dynamic_ptr{"InputAction"_rkey, {}};
  proto->addField(
      "name"_rkey,
      field{
          std::string{""},
          attr<DisplayName>("Name"),
          attr<Description>("Action name, looked up by input_manager and input_action_map::find_action()."),
          attr<Category>("Identity")});
  proto->addField(
      "kind"_rkey,
      field{
          "button"_key,
          attr<DisplayName>("Kind"),
          attr<Description>(
              "\"button\" (discrete pressed/released), \"axis1d\" (continuous scalar), or \"axis2d\" "
              "(continuous 2D vector)."),
          attr<Category>("Identity")});
  proto->addField(
      "bindings"_rkey,
      field{
          dynamic_ptr{key_t{0U}, {}},
          attr<DisplayName>("Bindings"),
          attr<Description>("Device controls driving this action; any number may combine (a composite axis)."),
          attr<Category>("Content")});
  proto->addField(
      "channels"_rkey,
      field{
          dynamic_ptr{key_t{0U}, {}},
          attr<DisplayName>("Channels"),
          attr<Description>("event_manager channel names this action's resolved state changes are sent to."),
          attr<Category>("Content")});
  proto->addField(
      "deadzone"_rkey,
      field{
          0.15f,
          attr<DisplayName>("Deadzone"),
          attr<Description>(
              "Below this resolved value (Axis1D) or vector length (Axis2D), the action reports zero. "
              "Unused for \"button\"."),
          attr<Category>("Behavior")});
  (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("Input Action"));
  (*proto)[dynamic::CLASS].addAttribute(
      attr<Description>("A named, semantic input action: a Button or Axis1D/Axis2D resolved from one or more "
                        "bindings."));
  dynamic::addClass(
      "genie"_key, std::move(proto), key_t{0U}, dynamic::make_factory<input_action>("genie"_key, "InputAction"_key));
}

void register_input_action_map() {
  auto proto = dynamic_ptr{"InputActionMap"_rkey, {}};
  proto->addField(
      "name"_rkey,
      field{
          std::string{""},
          attr<DisplayName>("Name"),
          attr<Description>("Map name, used by input_manager::enable_action_map()/disable_action_map()."),
          attr<Category>("Identity")});
  proto->addField(
      "actions"_rkey,
      field{
          dynamic_ptr{key_t{0U}, {}},
          attr<DisplayName>("Actions"),
          attr<Description>("Actions belonging to this map, keyed by their own name."),
          attr<Category>("Content")});
  (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("Input Action Map"));
  (*proto)[dynamic::CLASS].addAttribute(
      attr<Description>("A named group of input_actions that can be enabled/disabled as a unit."));
  dynamic::addClass(
      "genie"_key, std::move(proto), key_t{0U},
      dynamic::make_factory<input_action_map>("genie"_key, "InputActionMap"_key));
}

} // namespace bdg::genie
