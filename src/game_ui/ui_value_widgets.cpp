// MIT License © 2026 Binary Dice Games
/**
 * @file ui_value_widgets.cpp
 * @brief Game UI value widgets: field registration and value helpers
 *        (spec/44_game_ui/DESIGN.md sections 6.3, 6.4, 6.6, 6.7, 6.9).
 */
#include "src/game_ui/ui_value_widgets.hpp"
#include "src/assets/asset_ref.hpp"
#include "src/scene/object_path.hpp"

#include "src/editor/editor_icons.hpp"
#include "src/scripting/script_attributes.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

namespace bdg::genie {

using namespace bdg::bison;

namespace {

key_t named(const char* name) {
  register_key_name(hash(name), name);
  return key_t{name};
}

ui_fill_direction direction_of(const dynamic& d) {
  const key_t k = d.get_as<key_t>("direction"_key, "LeftToRight"_key);
  return k.id == "RightToLeft"_key.id   ? ui_fill_direction::right_to_left
      : k.id == "BottomToTop"_key.id ? ui_fill_direction::bottom_to_top
      : k.id == "TopToBottom"_key.id ? ui_fill_direction::top_to_bottom
                                     : ui_fill_direction::left_to_right;
}

/// The dynamic entries 0..n-1 of the list field @p name of @p d.
std::vector<const dynamic*> entries(const dynamic& d, key_t name) {
  std::vector<const dynamic*> out;
  const auto* list = d.findField<dynamic_ptr>(name);
  if (!list || !*list)
    return out;
  const std::size_t n = (*list)->size();
  for (std::size_t i = 0; i < n; ++i) {
    const field& entry = (**list)[i];
    if (entry.is<dynamic_ptr>() && entry.as<dynamic_ptr>())
      out.push_back(entry.as<dynamic_ptr>().get());
  }
  return out;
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
  void direction() {
    add("direction",
        field{"LeftToRight"_rkey, attr<Enum>(Enum::table{{"LeftToRight", 0}, {"RightToLeft", 1}, {"BottomToTop", 2},
                                       {"TopToBottom", 3}})},
        "Direction", "Where the value grows.");
  }
};

void finish(dynamic_ptr proto, const char* display, const char* help, key_t cls,
            bison::dynamic::factory_fn factory) {
  (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>(display));
  (*proto)[dynamic::CLASS].addAttribute(attr<Category>("UI"));
  (*proto)[dynamic::CLASS].addAttribute(attr<EditorIcon>(genie_icon("component"), 44));
  (*proto)[dynamic::CLASS].addAttribute(attr<Description>(help));
  dynamic::addClass("genie"_key, std::move(proto), "Component"_key, std::move(factory));
  (void)cls;
}

std::string format_number(float v) {
  if (std::fabs(v - std::round(v)) < 1e-4f)
    return std::to_string(static_cast<long long>(std::llround(v)));
  char buf[32];
  std::snprintf(buf, sizeof buf, "%.2f", static_cast<double>(v));
  std::string s = buf;
  while (!s.empty() && s.back() == '0')
    s.pop_back();
  if (!s.empty() && s.back() == '.')
    s.pop_back();
  return s;
}

void replace_all(std::string& s, const std::string& from, const std::string& to) {
  for (std::size_t pos = s.find(from); pos != std::string::npos; pos = s.find(from, pos + to.size()))
    s.replace(pos, from.size(), to);
}

} // namespace

// ── Helpers ─────────────────────────────────────────────────────────────────

std::vector<ui_option> ui_selector_component::list_options() const {
  std::vector<ui_option> out;
  for (const dynamic* e : entries(*this, "options"_key)) {
    ui_option o;
    o.label = e->get_as<std::string>("label"_key, std::string{});
    o.value = e->get_as<std::string>("value"_key, std::string{});
    if (o.value.empty())
      o.value = std::to_string(out.size());
    out.push_back(std::move(o));
  }
  return out;
}

ui_fill_direction ui_slider_component::direction() const {
  return direction_of(*this);
}

float ui_slider_component::nav_step() const {
  const float explicit_step = get_as<float>("nav_step"_key, 0.0f);
  if (explicit_step > 0.0f)
    return explicit_step;
  if (step() > 0.0f)
    return step();
  return std::fabs(max_value() - min_value()) * 0.1f;
}

float ui_slider_component::constrain(float v) const {
  const float lo = std::min(min_value(), max_value());
  const float hi = std::max(min_value(), max_value());
  v = std::clamp(v, lo, hi);
  if (step() > 0.0f) {
    v = min_value() + std::round((v - min_value()) / step()) * step();
    v = std::clamp(v, lo, hi);
  }
  return v;
}

ui_fill_direction ui_scrollbar_component::direction() const {
  return direction_of(*this);
}

float ui_scrollbar_component::constrain(float v) const {
  v = std::clamp(v, 0.0f, 1.0f);
  if (const int32_t n = steps(); n > 1)
    v = std::round(v * static_cast<float>(n - 1)) / static_cast<float>(n - 1);
  return v;
}

std::vector<ui_gradient_key> ui_progress_bar_component::gradient() const {
  std::vector<ui_gradient_key> out;
  for (const dynamic* e : entries(*this, "gradient"_key)) {
    ui_gradient_key k;
    k.at = e->get_as<float>("at"_key, 0.0f);
    if (const auto* c = e->findField<std::vector<float>>("color"_key); c && c->size() >= 4)
      k.color = {(*c)[0], (*c)[1], (*c)[2], (*c)[3]};
    out.push_back(k);
  }
  std::stable_sort(out.begin(), out.end(), [](const auto& a, const auto& b) { return a.at < b.at; });
  return out;
}

color4 ui_gradient_at(const std::vector<ui_gradient_key>& keys, float t) {
  if (keys.empty())
    return {1.0f, 1.0f, 1.0f, 1.0f};
  if (t <= keys.front().at)
    return keys.front().color;
  for (std::size_t i = 1; i < keys.size(); ++i) {
    if (t <= keys[i].at) {
      const ui_gradient_key& a = keys[i - 1];
      const ui_gradient_key& b = keys[i];
      const float span = b.at - a.at;
      const float k = span > 0.0f ? (t - a.at) / span : 1.0f;
      return {a.color.r + (b.color.r - a.color.r) * k, a.color.g + (b.color.g - a.color.g) * k,
          a.color.b + (b.color.b - a.color.b) * k, a.color.a + (b.color.a - a.color.a) * k};
    }
  }
  return keys.back().color;
}

std::string ui_format_value(const std::string& format, float value, float max, float t) {
  if (format == "percent")
    return std::to_string(static_cast<long long>(std::llround(t * 100.0f))) + "%";
  std::string out = format.empty() ? std::string{"{0}"} : format;
  replace_all(out, "{0}", format_number(value));
  replace_all(out, "{1}", format_number(max));
  return out;
}

// ── Registration ────────────────────────────────────────────────────────────

void register_ui_value_widgets() {
  {
    auto proto = dynamic_ptr{"UiToggleComponent"_rkey, {}};
    add_ui_interactable_fields(*proto);
    fields f{*proto, "Toggle"};
    f.add("is_on", field{false}, "Is On", "On or off (bindable).");
    f.object("checkmark", "Checkmark", "Object shown while on and hidden while off.");
    f.asset("on_image", "AtlasImage", "On Image", "Target image while on (switches; empty: unchanged).");
    f.asset("off_image", "AtlasImage", "Off Image", "Target image while off.");
    f.object("group", "Group", "UiToggleGroupComponent (radio buttons, tabs).", "UiToggleGroupComponent");
    f.object("page", "Page", "Tabs: object path shown while this toggle is on (group with pages).");
    f.list("on_changed", "On Changed", "Actions on every change ($value: true/false).");
    f.list("on_turned_on", "On Turned On", "Actions when it turns on.");
    f.list("on_turned_off", "On Turned Off", "Actions when it turns off.");
    proto->addMethod("toggle"_rkey,
        method{[](dynamic& self, const dynamic&) -> dynamic {
                 auto& t = static_cast<ui_toggle_component&>(self);
                 t["is_on"_key] = !t.is_on();
                 return {};
               },
            attr<DisplayName>("toggle"), attr<Scriptable>(), attr<ScriptArgs>(std::vector<std::string>{}),
            attr<Description>("Flip it (as a script write: no on_changed actions).")});
    finish(proto, "UI Toggle", "A checkbox or switch: on/off with a checkmark or image swap; radio and tabs in a group.",
        "UiToggleComponent"_key, dynamic::make_factory<ui_toggle_component>("genie"_key, "UiToggleComponent"_key));
  }
  {
    auto proto = dynamic_ptr{"UiToggleGroupComponent"_rkey, {}};
    fields f{*proto, "Toggle Group"};
    f.add("allow_none", field{false}, "Allow None", "Whether every toggle may be off.");
    f.add("pages", field{false}, "Pages",
          "Tabs: each toggle's page is shown while it is on; ui_page_prev/next switch tabs.");
    f.text("value", "Value", "Name of the active toggle's object (bindable).");
    f.list("on_changed", "On Changed", "Actions when the active toggle changes ($value: its name).");
    finish(proto, "UI Toggle Group", "Radio buttons and tabs: at most one member toggle on.",
        "UiToggleGroupComponent"_key,
        dynamic::make_factory<ui_toggle_group_component>("genie"_key, "UiToggleGroupComponent"_key));
  }
  {
    auto proto = dynamic_ptr{"UiSelectorComponent"_rkey, {}};
    add_ui_interactable_fields(*proto);
    fields f{*proto, "Selector"};
    f.list("options", "Options", "Entries 0..n-1 with \"label\" (text or $$KEY) and \"value\" (default: the index).");
    f.add("options_source", field{"List"_rkey, attr<Enum>(Enum::table{{"List", 0}, {"Languages", 1}, {"Resolutions", 2},
                                                       {"DisplayModes", 3}})},
          "Options Source", "List: the options above. Languages: the shipped languages, each in its own language. "
          "Resolutions / DisplayModes: the display's sizes (\"WxH\") or modes (\"WxH@R\"), for video settings.");
    f.add("index", field{int32_t{0}}, "Index", "The current option (bindable).");
    f.text("value", "Value", "The current option's value, kept in step (bind it to bind by value).");
    f.add("wrap", field{true}, "Wrap", "Next on the last option goes to the first.");
    f.object("prev_button", "Previous Button", "The \"<\" UiButtonComponent.", "UiButtonComponent");
    f.object("next_button", "Next Button", "The \">\" UiButtonComponent.", "UiButtonComponent");
    f.object("indicator", "Indicator", "Object whose children (pips) highlight the current index.");
    f.list("on_changed", "On Changed", "Actions on every change ($value, $index).");
    finish(proto, "UI Selector", "The \"< Option >\" settings picker: left/right or arrow buttons step the options.",
        "UiSelectorComponent"_key,
        dynamic::make_factory<ui_selector_component>("genie"_key, "UiSelectorComponent"_key));
  }
  {
    auto proto = dynamic_ptr{"UiSliderComponent"_rkey, {}};
    add_ui_interactable_fields(*proto);
    fields f{*proto, "Slider"};
    f.add("min", field{0.0f}, "Min", "Lowest value.");
    f.add("max", field{1.0f}, "Max", "Highest value.");
    f.add("value", field{0.0f}, "Value", "Clamped to the range (bindable).");
    f.add("step", field{0.0f}, "Step", "0: continuous; else values snap to min + k * step.");
    f.direction();
    f.object("fill", "Fill", "The fill image: its fill_amount (with a fill method) or its rect follows.");
    f.object("handle", "Handle", "The handle, placed along the track.");
    f.add("track_click", field{"Jump"_rkey, attr<Enum>(Enum::table{{"Jump", 0}, {"Step", 1}})}, "Track Click",
          "Pressing the track: Jump there (and drag), or Step towards it.");
    f.add("nav_step", field{0.0f}, "Navigation Step", "Change per left/right press (0: the step, else 10% of range).");
    f.object("value_label", "Value Label", "Text showing the value.", "TextComponent");
    f.add("value_format", field{std::string{"{0}"}}, "Value Format",
          "{0} = the value, {1} = max; \"percent\" shows 0-100%; a $$KEY gets the value as its argument.");
    f.list("on_changed", "On Changed", "Actions on every change while dragging ($value).");
    f.list("on_committed", "On Committed", "Actions once on release or when navigation stops ($value).");
    finish(proto, "UI Slider", "A number in a range: drag the handle, click the track or step it with left/right.",
        "UiSliderComponent"_key, dynamic::make_factory<ui_slider_component>("genie"_key, "UiSliderComponent"_key));
  }
  {
    auto proto = dynamic_ptr{"UiScrollbarComponent"_rkey, {}};
    add_ui_interactable_fields(*proto);
    fields f{*proto, "Scrollbar"};
    f.add("value", field{0.0f}, "Value", "Position, 0..1 (bindable).");
    f.add("size", field{0.2f}, "Size", "Handle length as a fraction of the track.");
    f.direction();
    f.add("steps", field{int32_t{0}}, "Steps", "0: continuous; else the number of positions.");
    f.object("handle", "Handle", "The handle.");
    f.list("on_changed", "On Changed", "Actions on every change ($value).");
    finish(proto, "UI Scrollbar", "A handle in a track: drag it, click the track to page, or step it.",
        "UiScrollbarComponent"_key,
        dynamic::make_factory<ui_scrollbar_component>("genie"_key, "UiScrollbarComponent"_key));
  }
  {
    auto proto = dynamic_ptr{"UiProgressBarComponent"_rkey, {}};
    fields f{*proto, "Progress Bar"};
    f.add("min", field{0.0f}, "Min", "Value at empty.");
    f.add("max", field{1.0f}, "Max", "Value at full.");
    f.add("value", field{0.0f}, "Value", "Current value (bindable, e.g. loading:progress).");
    f.direction();
    f.object("fill", "Fill", "The fill image (fill_amount with a fill method, else its rect).");
    f.object("delayed_fill", "Delayed Fill", "Trail fill that catches up after a drop.");
    f.add("delay", field{0.5f}, "Delay", "Seconds the trail waits after a drop.");
    f.add("catch_up_speed", field{1.0f}, "Catch Up Speed", "Trail speed, in fractions of the bar per second.");
    f.add("smoothing", field{0.0f}, "Smoothing", "Seconds the fill takes to reach a new value (0: at once).");
    f.object("value_label", "Value Label", "Text showing the value.", "TextComponent");
    f.add("value_format", field{std::string{"{0}"}}, "Value Format", "{0} = the value, {1} = max; \"percent\".");
    f.list("gradient", "Gradient", "Entries with \"at\" (0..1) and \"color\": the fill colour by fraction.");
    finish(proto, "UI Progress Bar", "A display-only fill: health, stamina, loading, with smoothing and a damage trail.",
        "UiProgressBarComponent"_key,
        dynamic::make_factory<ui_progress_bar_component>("genie"_key, "UiProgressBarComponent"_key));
  }
}

} // namespace bdg::genie
