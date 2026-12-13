// MIT License © 2026 Binary Dice Games
/**
 * @file ui_complex_widgets.cpp
 * @brief Scroll view, dropdown, text input, input prompt and tooltip
 *        components: field registration and accessors
 *        (spec/44_game_ui/DESIGN.md sections 6.5, 6.8, 6.10, 6.12, 6.13).
 */
#include "src/game_ui/ui_complex_widgets.hpp"
#include "src/assets/asset_ref.hpp"
#include "src/scene/object_path.hpp"

#include "src/editor/editor_icons.hpp"
#include "src/math/field_vector_view.hpp"
#include "src/scripting/script_attributes.hpp"

#include <string>
#include <unordered_map>
#include <vector>

namespace bdg::genie {

using namespace bdg::bison;

namespace {

key_t named(const char* name) {
  register_key_name(hash(name), name);
  return key_t{name};
}

/// Field registration helper: one category, increasing order.
struct fields {
  dynamic& proto;
  const char* category;
  int order = 1;

  void add(const char* name, field value, const char* label, const char* help) {
    value.addAttribute(attr<DisplayName>(label));
    value.addAttribute(attr<Description>(help));
    value.addAttribute(attr<Category>(category));
    value.addAttribute(attr<Order>(order++));
    proto.addField(named(name), std::move(value));
  }
  void text(const char* name, const char* label, const char* help) { add(name, field{std::string{}}, label, help); }
  void asset(const char* name, const char* drag_class, const char* label, const char* help) {
    add(name, field{std::string{}, attr<Hidden>(), attr<AssetRef>(drag_class)}, label, help);
  }
  void object(const char* name, const char* label, const char* help, const char* component = "") {
    add(name, field{std::string{}, attr<Hidden>(), attr<ObjectPath>(component)}, label, help);
  }
  void list(const char* name, const char* label, const char* help) { add(name, field{dynamic_ptr{}}, label, help); }
  void vec(const char* name, vec2 v, const char* label, const char* help) {
    add(name, field{std::vector<float>{v.x, v.y}}, label, help);
  }
  void color(const char* name, color4 c, const char* label, const char* help) {
    field f{std::vector<float>{c.r, c.g, c.b, c.a}};
    f.addAttribute(attr<ColorField>());
    add(name, std::move(f), label, help);
  }
};

void finish(dynamic_ptr proto, const char* display, const char* help, bison::dynamic::factory_fn factory) {
  (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>(display));
  (*proto)[dynamic::CLASS].addAttribute(attr<Category>("UI"));
  (*proto)[dynamic::CLASS].addAttribute(attr<EditorIcon>(genie_icon("component"), 44));
  (*proto)[dynamic::CLASS].addAttribute(attr<Description>(help));
  dynamic::addClass("genie"_key, std::move(proto), "Component"_key, std::move(factory));
}

color4 color_of(const dynamic& d, key_t name, color4 fallback) {
  const field* f = d.findField(name);
  if (!f || !f->is<std::vector<float>>() || f->as<std::vector<float>>().size() < 4)
    return fallback;
  return static_cast<color4>(color4_field_view(const_cast<field&>(*f)));
}

method no_args(const char* name, const char* help, std::function<void(dynamic&)> fn) {
  return method{[fn](dynamic& self, const dynamic&) -> dynamic {
                  fn(self);
                  return {};
                },
      attr<DisplayName>(name), attr<Scriptable>(), attr<ScriptArgs>(std::vector<std::string>{}),
      attr<Description>(help)};
}

} // namespace

// ── Accessors ───────────────────────────────────────────────────────────────

ui::scroll_movement ui_scroll_view_component::movement() const {
  const key_t k = get_as<key_t>("movement"_key, "Elastic"_key);
  return k.id == "Unrestricted"_key.id ? ui::scroll_movement::unrestricted
      : k.id == "Clamped"_key.id       ? ui::scroll_movement::clamped
                                       : ui::scroll_movement::elastic;
}

ui_scrollbar_visibility ui_scroll_view_component::scrollbar_visibility() const {
  const key_t k = get_as<key_t>("scrollbar_visibility"_key, "AutoHide"_key);
  return k.id == "Permanent"_key.id                   ? ui_scrollbar_visibility::permanent
      : k.id == "AutoHideAndExpandViewport"_key.id ? ui_scrollbar_visibility::auto_hide_and_expand_viewport
                                                   : ui_scrollbar_visibility::auto_hide;
}

bool ui_scroll_view_component::snap_children() const {
  return get_as<key_t>("snap"_key, "None"_key).id == "Children"_key.id;
}

vec2 ui_scroll_view_component::normalized_position() const {
  return read_vec2_or(findField("normalized_position"_key), {0.0f, 1.0f});
}

ui::text_content_type ui_text_input_component::content_type() const {
  const key_t k = get_as<key_t>("content_type"_key, "Standard"_key);
  if (k.id == "Integer"_key.id)
    return ui::text_content_type::integer;
  if (k.id == "Decimal"_key.id)
    return ui::text_content_type::decimal;
  if (k.id == "Alphanumeric"_key.id)
    return ui::text_content_type::alphanumeric;
  if (k.id == "Name"_key.id)
    return ui::text_content_type::name;
  if (k.id == "Password"_key.id)
    return ui::text_content_type::password;
  return ui::text_content_type::standard;
}

std::string ui_text_input_component::mask_char() const {
  const std::string m = get_as<std::string>("mask_char"_key, std::string{"*"});
  return m.empty() ? std::string{"*"} : m;
}

color4 ui_text_input_component::caret_color() const {
  return color_of(*this, "caret_color"_key, {1.0f, 1.0f, 1.0f, 1.0f});
}

color4 ui_text_input_component::selection_color() const {
  return color_of(*this, "selection_color"_key, {0.4f, 0.6f, 1.0f, 0.4f});
}

vec2 ui_tooltip_component::offset() const {
  return read_vec2_or(findField("offset"_key), {12.0f, 20.0f});
}

std::string ui_prompt_text(const std::string& family, const std::string& control) {
  static const std::unordered_map<std::string, std::vector<const char*>> faces = {
      // south, east, west, north
      {"xbox", {"A", "B", "X", "Y"}},
      {"playstation", {"Cross", "Circle", "Square", "Triangle"}},
      {"nintendo", {"B", "A", "Y", "X"}},
      {"generic", {"South", "East", "West", "North"}}};
  static const std::unordered_map<std::string, std::string> names = {{"space", "Space"}, {"enter", "Enter"},
      {"escape", "Esc"}, {"tab", "Tab"}, {"backspace", "Backspace"}, {"up", "Up"}, {"down", "Down"},
      {"left", "Left"}, {"right", "Right"}, {"left_shift", "Shift"}, {"right_shift", "Shift"},
      {"left_ctrl", "Ctrl"}, {"right_ctrl", "Ctrl"}, {"left_alt", "Alt"}, {"right_alt", "Alt"},
      {"mouse_left", "LMB"}, {"mouse_right", "RMB"}, {"mouse_middle", "MMB"}, {"button_start", "Start"},
      {"button_back", "Select"}, {"dpad_up", "D-Pad Up"}, {"dpad_down", "D-Pad Down"},
      {"dpad_left", "D-Pad Left"}, {"dpad_right", "D-Pad Right"}, {"left_shoulder", "LB"},
      {"right_shoulder", "RB"}, {"left_trigger", "LT"}, {"right_trigger", "RT"},
      {"left_stick_button", "L3"}, {"right_stick_button", "R3"}, {"left_stick_x", "Left Stick"},
      {"left_stick_y", "Left Stick"}, {"right_stick_x", "Right Stick"}, {"right_stick_y", "Right Stick"}};
  if (control.empty())
    return {};
  static const std::vector<std::string> buttons = {"button_south", "button_east", "button_west", "button_north"};
  for (std::size_t i = 0; i < buttons.size(); ++i) {
    if (control == buttons[i]) {
      auto it = faces.find(family);
      return "[" + std::string{(it == faces.end() ? faces.at("generic") : it->second)[i]} + "]";
    }
  }
  if (family == "playstation") {
    static const std::unordered_map<std::string, std::string> ps = {{"left_shoulder", "L1"},
        {"right_shoulder", "R1"}, {"left_trigger", "L2"}, {"right_trigger", "R2"}, {"button_start", "Options"},
        {"button_back", "Share"}};
    if (auto it = ps.find(control); it != ps.end())
      return "[" + it->second + "]";
  }
  if (auto it = names.find(control); it != names.end())
    return "[" + it->second + "]";
  std::string upper = control;
  for (char& c : upper)
    if (c >= 'a' && c <= 'z')
      c = static_cast<char>(c - 'a' + 'A');
  return "[" + upper + "]";
}

// ── Registration ────────────────────────────────────────────────────────────

void register_ui_complex_widgets() {
  {
    auto proto = dynamic_ptr{"UiScrollViewComponent"_rkey, {}};
    fields f{*proto, "Scroll View"};
    f.object("viewport", "Viewport", "The visible window (a rect with a UiMaskComponent); empty: this object.");
    f.object("content", "Content", "The rect that moves (a direct child of the viewport); empty: its first rect child.");
    f.add("horizontal", field{false}, "Horizontal", "Scrolls along x.");
    f.add("vertical", field{true}, "Vertical", "Scrolls along y.");
    f.add("movement",
        field{"Elastic"_rkey, attr<Enum>(Enum::table{{"Unrestricted", 0}, {"Elastic", 1}, {"Clamped", 2}})},
        "Movement", "Elastic: overscroll springs back. Clamped: stops at the ends. Unrestricted: no limits.");
    f.add("elasticity", field{0.1f}, "Elasticity", "Seconds the elastic spring takes.");
    f.add("inertia", field{true}, "Inertia", "Keep moving after a drag.");
    f.add("deceleration_rate", field{0.135f}, "Deceleration Rate", "Velocity kept after one second of inertia.");
    f.add("scroll_sensitivity", field{30.0f}, "Scroll Sensitivity", "Units per mouse wheel notch.");
    f.object("horizontal_scrollbar", "Horizontal Scrollbar", "UiScrollbarComponent kept in sync.", "UiScrollbarComponent");
    f.object("vertical_scrollbar", "Vertical Scrollbar", "UiScrollbarComponent kept in sync.", "UiScrollbarComponent");
    f.add("scrollbar_visibility",
        field{"AutoHide"_rkey,
            attr<Enum>(Enum::table{{"Permanent", 0}, {"AutoHide", 1}, {"AutoHideAndExpandViewport", 2}})},
        "Scrollbar Visibility", "AutoHide hides a scrollbar while the content fits.");
    f.add("snap", field{"None"_rkey, attr<Enum>(Enum::table{{"None", 0}, {"Children", 1}})}, "Snap",
          "Children: after a drag, settle on the nearest child (carousels, paged lists).");
    f.add("follow_focus", field{true}, "Follow Focus", "Scroll the focused descendant into view (gamepad menus).");
    f.vec("normalized_position", {0.0f, 1.0f}, "Normalized Position", "x: 0 = left; y: 1 = top (bindable).");
    f.list("on_scrolled", "On Scrolled", "Actions when the position changes ($value: normalized y, or x).");
    proto->addMethod("scroll_to"_rkey,
        method{[](dynamic& self, const dynamic& p) -> dynamic {
                 static_cast<ui_scroll_view_component&>(self).scroll_to(
                     static_cast<std::uint32_t>(p.get_as<int32_t>("object_id"_key, 0)));
                 return {};
               },
            attr<DisplayName>("scroll_to"), attr<Scriptable>(),
            attr<ScriptArgs>(std::vector<std::string>{"object_id:int"}),
            attr<Description>("Scroll so this descendant object is fully visible.")});
    proto->addMethod("scroll_to_normalized"_rkey,
        method{[](dynamic& self, const dynamic& p) -> dynamic {
                 static_cast<ui_scroll_view_component&>(self).scroll_to_normalized(
                     {p.get_as<float>("x"_key, 0.0f), p.get_as<float>("y"_key, 1.0f)},
                     p.get_as<bool>("animate"_key, true));
                 return {};
               },
            attr<DisplayName>("scroll_to_normalized"), attr<Scriptable>(),
            attr<ScriptArgs>(std::vector<std::string>{"x:float", "y:float", "animate:bool"}),
            attr<Description>("Scroll to a normalized position (x: 0 = left, y: 1 = top).")});
    finish(proto, "UI Scroll View", "Content larger than its viewport: drag, wheel, inertia, elasticity, snapping.",
        dynamic::make_factory<ui_scroll_view_component>("genie"_key, "UiScrollViewComponent"_key));
  }
  {
    auto proto = dynamic_ptr{"UiDropdownComponent"_rkey, {}};
    add_ui_interactable_fields(*proto);
    fields f{*proto, "Dropdown"};
    f.list("options", "Options", "Entries 0..n-1 with \"label\" (text or $$KEY) and \"value\" (default: the index).");
    f.add("options_source", field{"List"_rkey, attr<Enum>(Enum::table{{"List", 0}, {"Languages", 1}, {"Resolutions", 2},
                                                       {"DisplayModes", 3}})},
          "Options Source", "List: the options above. Languages: the shipped languages, each in its own language. "
          "Resolutions / DisplayModes: the display's sizes (\"WxH\") or modes (\"WxH@R\"), for video settings.");
    f.add("index", field{int32_t{0}}, "Index", "The current option (bindable).");
    f.text("value", "Value", "The current option's value, kept in step (bind it to bind by value).");
    f.add("wrap", field{false}, "Wrap", "Left/right while focused wrap around.");
    f.object("template", "Template",
        "The hidden list (a UiScrollViewComponent whose content holds one item template).", "UiScrollViewComponent");
    f.add("max_visible", field{int32_t{6}}, "Max Visible", "Items shown before the list scrolls.");
    f.list("on_changed", "On Changed", "Actions on every change ($value, $index).");
    proto->addMethod("open"_rkey,
        no_args("open", "Open the list.", [](dynamic& self) { static_cast<ui_dropdown_component&>(self).open(); }));
    finish(proto, "UI Dropdown", "A selector that opens a list of its options.",
        dynamic::make_factory<ui_dropdown_component>("genie"_key, "UiDropdownComponent"_key));
  }
  {
    auto proto = dynamic_ptr{"UiTextInputComponent"_rkey, {}};
    add_ui_interactable_fields(*proto);
    fields f{*proto, "Text Input"};
    f.text("text", "Text", "The text (bindable).");
    f.text("placeholder", "Placeholder", "Shown at half alpha while the text is empty ($$KEY allowed).");
    f.add("max_length", field{int32_t{0}}, "Max Length", "In characters (code points); 0 = unlimited.");
    f.add("content_type",
        field{"Standard"_rkey, attr<Enum>(Enum::table{{"Standard", 0}, {"Integer", 1}, {"Decimal", 2},
                                   {"Alphanumeric", 3}, {"Name", 4}, {"Password", 5}})},
        "Content Type", "What may be typed; Name capitalizes words; Password shows the mask character.");
    f.add("mask_char", field{std::string{"*"}}, "Mask Character", "Password: shown once per character.");
    f.add("multiline", field{false}, "Multiline", "Enter inserts a newline; Ctrl+Enter submits.");
    f.object("caret", "Caret", "The caret quad (empty: created under the label).");
    f.object("selection", "Selection", "The selection quad (empty: created under the label).");
    f.color("caret_color", {1.0f, 1.0f, 1.0f, 1.0f}, "Caret Color", "Colour of the caret.");
    f.color("selection_color", {0.4f, 0.6f, 1.0f, 0.4f}, "Selection Color", "Colour of the selection.");
    f.list("on_changed", "On Changed", "Actions on every edit ($text).");
    f.list("on_submit", "On Submit", "Actions on Enter (Ctrl+Enter when multiline) ($text).");
    finish(proto, "UI Text Input", "Single- or multi-line text entry with IME, selection and clipboard.",
        dynamic::make_factory<ui_text_input_component>("genie"_key, "UiTextInputComponent"_key));
  }
  {
    auto proto = dynamic_ptr{"UiInputPromptComponent"_rkey, {}};
    fields f{*proto, "Input Prompt"};
    f.text("action", "Action", "\"<map>/<action>\" whose binding is shown.");
    f.asset("glyphs", "AtlasAsset", "Glyphs",
        "Atlas with one image per \"<family>-<control>\" (keyboard, xbox, playstation, nintendo, generic); "
        "empty: text such as [Space].");
    finish(proto, "UI Input Prompt", "Shows the glyph of the control bound to an action for the last used device.",
        dynamic::make_factory<ui_input_prompt_component>("genie"_key, "UiInputPromptComponent"_key));
  }
  {
    auto proto = dynamic_ptr{"UiTooltipComponent"_rkey, {}};
    fields f{*proto, "Tooltip"};
    f.add("delay", field{0.5f}, "Delay", "Seconds a widget is hovered or focused before its tooltip shows.");
    f.vec("offset", {12.0f, 20.0f}, "Offset", "From the pointer (or below the focused widget), canvas units.");
    f.object("label", "Label", "The tooltip text (empty: the first text child).", "TextComponent");
    finish(proto, "UI Tooltip", "The canvas tooltip: shows a widget's \"tooltip\" text near the pointer or focus.",
        dynamic::make_factory<ui_tooltip_component>("genie"_key, "UiTooltipComponent"_key));
  }
}

} // namespace bdg::genie
