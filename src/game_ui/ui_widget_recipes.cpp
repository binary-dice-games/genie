// MIT License © 2026 Binary Dice Games
/// @file ui_widget_recipes.cpp
/// @brief The built-in widget hierarchies of the Create > UI submenu.
#include "src/game_ui/ui_widget_recipes.hpp"

#include <algorithm>
#include <cstdint>
#include <functional>
#include <map>

namespace bdg::genie {

using namespace bdg::bison;

namespace {

// ── Palette (a neutral dark skin; games restyle the result) ──────────────────

using rgba = std::vector<float>;
const rgba kPanel{0.11f, 0.12f, 0.15f, 0.96f};
const rgba kWidget{0.25f, 0.27f, 0.32f, 1.0f};
const rgba kTrack{0.17f, 0.18f, 0.22f, 1.0f};
const rgba kAccent{0.30f, 0.58f, 0.92f, 1.0f};
const rgba kKnob{0.92f, 0.93f, 0.95f, 1.0f};
const rgba kText{0.95f, 0.96f, 0.98f, 1.0f};
const rgba kTrail{0.85f, 0.32f, 0.28f, 1.0f};
const rgba kDim{0.0f, 0.0f, 0.0f, 0.55f};
const rgba kTouch{1.0f, 1.0f, 1.0f, 0.35f}; ///< The game shows through.

const key_t kAlignLeft{"Left"}, kAlignCenter{"Center"};

// ── Building blocks ──────────────────────────────────────────────────────────

dynamic& add_comp(object& obj, const char* cls) {
  const key_t k{cls};
  obj.set_component(k, dynamic::create_instance("genie"_key, k));
  return *obj.find_component(k);
}

std::vector<float> v2(float x, float y) {
  return {x, y};
}

dynamic& rect_of(object& obj) {
  return *obj.find_component("UiRectComponent"_key);
}

/// A new object with a pose and a rect of @p w x @p h centred on its anchor.
std::shared_ptr<object> node(const std::string& name, float w, float h) {
  auto obj = object::create(name);
  add_comp(*obj, "PoseComponent");
  dynamic& rc = add_comp(*obj, "UiRectComponent");
  rc["offset_min"_key] = v2(-w * 0.5f, -h * 0.5f);
  rc["offset_max"_key] = v2(w * 0.5f, h * 0.5f);
  return obj;
}

/// Adds @p child under @p parent, after its existing children.
object& attach(object& parent, std::shared_ptr<object> child) {
  int32_t order = 0;
  if (auto* cf = parent.findField<dynamic_ptr>("children"_key); cf && *cf)
    (*cf)->forEachChild<object>(
        [&](key_t, object& o) { order = std::max(order, o.get_as<int32_t>("sibling_order"_key, 0) + 1); });
  (*child)["sibling_order"_key] = order;
  object& ref = *child;
  parent.add_child(key_t{child->get_as<std::string>("name"_key, std::string{"Child"})},
      dynamic_ptr{std::static_pointer_cast<dynamic>(child)});
  return ref;
}

object& add(object& parent, const std::string& name, float w, float h) {
  return attach(parent, node(name, w, h));
}

void set_anchors(object& obj, float min_x, float min_y, float max_x, float max_y) {
  rect_of(obj)["anchor_min"_key] = v2(min_x, min_y);
  rect_of(obj)["anchor_max"_key] = v2(max_x, max_y);
}

void set_offsets(object& obj, float min_x, float min_y, float max_x, float max_y) {
  rect_of(obj)["offset_min"_key] = v2(min_x, min_y);
  rect_of(obj)["offset_max"_key] = v2(max_x, max_y);
}

/// Stretches @p obj over its parent, inset by left/top/right/bottom.
void stretch(object& obj, float l = 0.0f, float t = 0.0f, float r = 0.0f, float b = 0.0f) {
  set_anchors(obj, 0.0f, 0.0f, 1.0f, 1.0f);
  set_offsets(obj, l, t, -r, -b);
}

void mesh(object& obj, const rgba& color) {
  add_comp(obj, "SpriteComponent")["color"_key] = color;
}

void text(object& obj, const std::string& s, float size, key_t align = kAlignCenter) {
  dynamic& t = add_comp(obj, "TextComponent");
  t["text"_key] = s;
  t["font_size"_key] = size;
  t["align"_key] = align;
  t["vertical_align"_key] = "Middle"_key;
  t["color"_key] = kText;
}

/// A label child stretched over @p parent (inset @p inset on the sides).
object& label(object& parent, const std::string& s, float size, key_t align = kAlignCenter, float inset = 0.0f) {
  object& l = add(parent, "Label", 0.0f, 0.0f);
  stretch(l, inset, 0.0f, inset, 0.0f);
  text(l, s, size, align);
  return l;
}

dynamic& interactable(object& obj, const char* cls) {
  dynamic& w = add_comp(obj, cls);
  w["transition"_key] = "ColorTint"_key;
  return w;
}

dynamic_ptr options_list(const std::vector<std::string>& labels) {
  auto list = std::make_shared<dynamic>();
  for (std::size_t i = 0; i < labels.size(); ++i) {
    auto entry = std::make_shared<dynamic>();
    (*entry)["label"_key] = labels[i];
    (*entry)["value"_key] = std::to_string(i);
    (*list)[key_t{static_cast<std::uint32_t>(i)}] = dynamic_ptr{entry};
  }
  return dynamic_ptr{list};
}

/// A vertical (or horizontal) layout component on @p obj.
dynamic& layout(object& obj, bool vertical, float padding, float spacing) {
  dynamic& l = add_comp(obj, "UiLayoutComponent");
  l["layout"_key] = vertical ? "Vertical"_key : "Horizontal"_key;
  l["padding"_key] = std::vector<float>{padding, padding, padding, padding};
  l["spacing"_key] = v2(spacing, spacing);
  l["control_child_width"_key] = vertical;
  l["control_child_height"_key] = !vertical;
  return l;
}

// ── Recipes ──────────────────────────────────────────────────────────────────

std::shared_ptr<object> make_panel() {
  auto root = node("Panel", 400.0f, 300.0f);
  mesh(*root, kPanel);
  return root;
}

std::shared_ptr<object> make_text() {
  auto root = node("Text", 200.0f, 40.0f);
  text(*root, "Text", 24.0f);
  return root;
}

std::shared_ptr<object> make_image() {
  auto root = node("Image", 100.0f, 100.0f);
  mesh(*root, kKnob);
  return root;
}

std::shared_ptr<object> make_button(const std::string& name = "Button", const std::string& caption = "Button") {
  auto root = node(name, 160.0f, 40.0f);
  mesh(*root, kWidget);
  interactable(*root, "UiButtonComponent");
  label(*root, caption, 20.0f);
  return root;
}

/// A checkbox: a box with a checkmark and a label to its right.
std::shared_ptr<object> make_toggle(const std::string& name = "Toggle", bool on = true) {
  auto root = node(name, 200.0f, 30.0f);
  object& box = add(*root, "Box", 24.0f, 24.0f);
  set_anchors(box, 0.0f, 0.5f, 0.0f, 0.5f);
  set_offsets(box, 3.0f, -12.0f, 27.0f, 12.0f);
  mesh(box, kWidget);
  object& check = add(box, "Checkmark", 0.0f, 0.0f);
  stretch(check, 5.0f, 5.0f, 5.0f, 5.0f);
  mesh(check, kAccent);
  object& l = add(*root, "Label", 0.0f, 0.0f);
  stretch(l, 36.0f, 0.0f, 0.0f, 0.0f);
  text(l, name, 20.0f, kAlignLeft);
  dynamic& t = interactable(*root, "UiToggleComponent");
  t["target"_key] = box.id();
  t["checkmark"_key] = check.id();
  t["is_on"_key] = on;
  return root;
}

/// An on/off switch: the "On" overlay (with its knob on the right) covers
/// the off knob while on.
std::shared_ptr<object> make_switch() {
  auto root = node("Switch", 60.0f, 30.0f);
  mesh(*root, kTrack);
  object& off_knob = add(*root, "Knob", 0.0f, 0.0f);
  set_anchors(off_knob, 0.0f, 0.5f, 0.0f, 0.5f);
  set_offsets(off_knob, 4.0f, -11.0f, 26.0f, 11.0f);
  mesh(off_knob, kKnob);
  object& on = add(*root, "On", 0.0f, 0.0f);
  stretch(on);
  mesh(on, kAccent);
  object& on_knob = add(on, "Knob", 0.0f, 0.0f);
  set_anchors(on_knob, 1.0f, 0.5f, 1.0f, 0.5f);
  set_offsets(on_knob, -26.0f, -11.0f, -4.0f, 11.0f);
  mesh(on_knob, kKnob);
  dynamic& t = interactable(*root, "UiToggleComponent");
  t["checkmark"_key] = on.id();
  t["is_on"_key] = true;
  return root;
}

std::shared_ptr<object> make_radio_group() {
  auto root = node("Radio Group", 200.0f, 100.0f);
  layout(*root, true, 0.0f, 5.0f);
  add_comp(*root, "UiToggleGroupComponent");
  for (int i = 1; i <= 3; ++i) {
    object& option = attach(*root, make_toggle("Option " + std::to_string(i), i == 1));
    (*option.find_component("UiToggleComponent"_key))["group"_key] = root->id();
  }
  return root;
}

/// Tabs: a bar of toggles in one group, each showing its page.
std::shared_ptr<object> make_tabs() {
  auto root = node("Tabs", 420.0f, 280.0f);
  add_comp(*root, "UiToggleGroupComponent")["pages"_key] = true;
  object& bar = add(*root, "Tab Bar", 0.0f, 0.0f);
  set_anchors(bar, 0.0f, 0.0f, 1.0f, 0.0f);
  set_offsets(bar, 0.0f, 0.0f, 0.0f, 40.0f);
  layout(bar, false, 0.0f, 4.0f)["expand_width"_key] = true;
  object& pages = add(*root, "Pages", 0.0f, 0.0f);
  stretch(pages, 0.0f, 40.0f, 0.0f, 0.0f);
  for (int i = 1; i <= 3; ++i) {
    const std::string n = std::to_string(i);
    object& tab = add(bar, "Tab " + n, 120.0f, 40.0f);
    (*tab.find_component("UiRectComponent"_key))["flexible"_key] = v2(1.0f, 0.0f);
    mesh(tab, kWidget);
    object& underline = add(tab, "Underline", 0.0f, 0.0f);
    set_anchors(underline, 0.0f, 1.0f, 1.0f, 1.0f);
    set_offsets(underline, 0.0f, -4.0f, 0.0f, 0.0f);
    mesh(underline, kAccent);
    object& caption = label(tab, "Tab " + n, 20.0f);
    object& page = add(pages, "Page " + n, 0.0f, 0.0f);
    stretch(page);
    mesh(page, kPanel);
    label(page, "Page " + n, 24.0f);
    dynamic& t = interactable(tab, "UiToggleComponent");
    t["group"_key] = root->id();
    t["checkmark"_key] = underline.id();
    t["page"_key] = page.id();
    t["label"_key] = caption.id();
    t["is_on"_key] = i == 1;
  }
  return root;
}

std::shared_ptr<object> make_selector() {
  auto root = node("Selector", 260.0f, 40.0f);
  mesh(*root, kTrack);
  object& prev = attach(*root, make_button("Prev", "<"));
  set_anchors(prev, 0.0f, 0.0f, 0.0f, 1.0f);
  set_offsets(prev, 0.0f, 0.0f, 40.0f, 0.0f);
  object& next = attach(*root, make_button("Next", ">"));
  set_anchors(next, 1.0f, 0.0f, 1.0f, 1.0f);
  set_offsets(next, -40.0f, 0.0f, 0.0f, 0.0f);
  object& caption = label(*root, "Option A", 20.0f, kAlignCenter, 44.0f);
  dynamic& s = interactable(*root, "UiSelectorComponent");
  s["options"_key] = options_list({"Option A", "Option B", "Option C"});
  s["prev_button"_key] = prev.id();
  s["next_button"_key] = next.id();
  s["label"_key] = caption.id();
  return root;
}

/// A dropdown: the caption, an arrow and a hidden list whose content holds
/// one item template (cloned per option when it opens).
std::shared_ptr<object> make_dropdown() {
  auto root = node("Dropdown", 260.0f, 40.0f);
  mesh(*root, kWidget);
  object& caption = add(*root, "Label", 0.0f, 0.0f);
  stretch(caption, 12.0f, 0.0f, 36.0f, 0.0f);
  text(caption, "Option A", 20.0f, kAlignLeft);
  object& arrow = add(*root, "Arrow", 0.0f, 0.0f);
  set_anchors(arrow, 1.0f, 0.0f, 1.0f, 1.0f);
  set_offsets(arrow, -32.0f, 0.0f, 0.0f, 0.0f);
  text(arrow, "v", 20.0f);
  object& list = add(*root, "List", 0.0f, 0.0f);
  set_anchors(list, 0.0f, 1.0f, 1.0f, 1.0f);
  set_offsets(list, 0.0f, 2.0f, 0.0f, 152.0f);
  mesh(list, kPanel);
  add_comp(list, "UiMaskComponent");
  add_comp(list, "UiScrollViewComponent")["movement"_key] = "Clamped"_key;
  list["visible"_key] = false;
  object& content = add(list, "Content", 0.0f, 0.0f);
  set_anchors(content, 0.0f, 0.0f, 1.0f, 0.0f);
  set_offsets(content, 0.0f, 0.0f, 0.0f, 0.0f);
  rect_of(content)["pivot"_key] = v2(0.5f, 0.0f);
  rect_of(content)["size_mode_y"_key] = "Content"_key;
  layout(content, true, 4.0f, 2.0f);
  object& item = add(content, "Item", 240.0f, 32.0f);
  mesh(item, kWidget);
  object& check = add(item, "Checkmark", 0.0f, 0.0f);
  set_anchors(check, 0.0f, 0.0f, 0.0f, 1.0f);
  set_offsets(check, 0.0f, 0.0f, 4.0f, 0.0f);
  mesh(check, kAccent);
  object& item_label = add(item, "Label", 0.0f, 0.0f);
  stretch(item_label, 12.0f, 0.0f, 8.0f, 0.0f);
  text(item_label, "Item", 20.0f, kAlignLeft);
  dynamic& it = interactable(item, "UiToggleComponent");
  it["checkmark"_key] = check.id();
  it["label"_key] = item_label.id();
  dynamic& d = interactable(*root, "UiDropdownComponent");
  d["options"_key] = options_list({"Option A", "Option B", "Option C"});
  d["label"_key] = caption.id();
  d["template"_key] = list.id();
  return root;
}

std::shared_ptr<object> make_slider() {
  auto root = node("Slider", 260.0f, 30.0f);
  object& track = add(*root, "Track", 0.0f, 0.0f);
  set_anchors(track, 0.0f, 0.5f, 1.0f, 0.5f);
  set_offsets(track, 0.0f, -4.0f, 0.0f, 4.0f);
  mesh(track, kTrack);
  object& fill = add(track, "Fill", 0.0f, 0.0f);
  set_anchors(fill, 0.0f, 0.0f, 0.5f, 1.0f);
  set_offsets(fill, 0.0f, 0.0f, 0.0f, 0.0f);
  mesh(fill, kAccent);
  object& handle = add(*root, "Handle", 0.0f, 0.0f);
  set_anchors(handle, 0.5f, 0.5f, 0.5f, 0.5f);
  set_offsets(handle, -8.0f, -12.0f, 8.0f, 12.0f);
  mesh(handle, kKnob);
  dynamic& s = interactable(*root, "UiSliderComponent");
  s["target"_key] = handle.id();
  s["fill"_key] = fill.id();
  s["handle"_key] = handle.id();
  s["value"_key] = 0.5f;
  return root;
}

std::shared_ptr<object> make_touch_button(const std::string& caption = "A") {
  auto root = node("Touch Button", 110.0f, 110.0f);
  mesh(*root, kTouch);
  interactable(*root, "UiTouchButtonComponent");
  label(*root, caption, 44.0f);
  return root;
}

/// The rect that takes the finger, with the base and the knob in its middle.
std::shared_ptr<object> make_touch_stick() {
  auto root = node("Touch Stick", 260.0f, 260.0f);
  object& base = add(*root, "Base", 200.0f, 200.0f);
  set_anchors(base, 0.5f, 0.5f, 0.5f, 0.5f);
  mesh(base, kDim);
  object& knob = add(base, "Knob", 90.0f, 90.0f);
  set_anchors(knob, 0.5f, 0.5f, 0.5f, 0.5f);
  mesh(knob, kTouch);
  dynamic& s = interactable(*root, "UiTouchStickComponent");
  s["target"_key] = knob.id();
  s["base"_key] = base.id();
  s["knob"_key] = knob.id();
  return root;
}

/// Places @p obj with its centre @p x, @p y units from a bottom corner.
void at_corner(object& obj, bool right, float x, float y) {
  const auto size = [&](int axis) {
    const auto lo = rect_of(obj)["offset_min"_key].as<std::vector<float>>();
    const auto hi = rect_of(obj)["offset_max"_key].as<std::vector<float>>();
    return hi[axis] - lo[axis];
  };
  const float w = size(0) * 0.5f, h = size(1) * 0.5f, cx = right ? -x : x;
  set_anchors(obj, right ? 1.0f : 0.0f, 1.0f, right ? 1.0f : 0.0f, 1.0f);
  set_offsets(obj, cx - w, -y - h, cx + w, -y + h);
}

/// The usual set of a phone game: a stick at the left, two buttons at the
/// right.
std::shared_ptr<object> make_touch_controls() {
  auto root = node("Touch Controls", 0.0f, 0.0f);
  stretch(*root);
  add_comp(*root, "UiTouchControlsComponent");
  at_corner(attach(*root, make_touch_stick()), false, 170.0f, 170.0f);
  object& a = attach(*root, make_touch_button("A"));
  a["name"_key] = std::string{"Button A"};
  at_corner(a, true, 110.0f, 200.0f);
  object& b = attach(*root, make_touch_button("B"));
  b["name"_key] = std::string{"Button B"};
  at_corner(b, true, 240.0f, 110.0f);
  return root;
}

std::shared_ptr<object> make_scrollbar() {
  auto root = node("Scrollbar", 16.0f, 200.0f);
  mesh(*root, kTrack);
  object& handle = add(*root, "Handle", 0.0f, 0.0f);
  stretch(handle, 2.0f, 0.0f, 2.0f, 0.0f);
  mesh(handle, kWidget);
  dynamic& b = interactable(*root, "UiScrollbarComponent");
  b["target"_key] = handle.id();
  b["handle"_key] = handle.id();
  b["direction"_key] = "BottomToTop"_key;
  b["value"_key] = 1.0f;
  return root;
}

/// A scroll view over a list of text rows (vertical) or tiles (horizontal).
std::shared_ptr<object> make_scroll_view(bool vertical) {
  auto root = node(vertical ? "Scroll View" : "Scroll View (Horizontal)", 320.0f, 220.0f);
  mesh(*root, kPanel);
  add_comp(*root, "UiMaskComponent");
  dynamic& sv = add_comp(*root, "UiScrollViewComponent");
  sv["vertical"_key] = vertical;
  sv["horizontal"_key] = !vertical;
  object& content = add(*root, "Content", 0.0f, 0.0f);
  if (vertical) {
    set_anchors(content, 0.0f, 0.0f, 1.0f, 0.0f);
    set_offsets(content, 0.0f, 0.0f, -16.0f, 0.0f);
    rect_of(content)["pivot"_key] = v2(0.5f, 0.0f);
    rect_of(content)["size_mode_y"_key] = "Content"_key;
  } else {
    set_anchors(content, 0.0f, 0.0f, 0.0f, 1.0f);
    set_offsets(content, 0.0f, 0.0f, 0.0f, 0.0f);
    rect_of(content)["pivot"_key] = v2(0.0f, 0.5f);
    rect_of(content)["size_mode_x"_key] = "Content"_key;
  }
  layout(content, vertical, 10.0f, 8.0f);
  for (int i = 1; i <= 10; ++i) {
    object& row = add(content, "Item " + std::to_string(i), vertical ? 280.0f : 120.0f, vertical ? 36.0f : 180.0f);
    mesh(row, kWidget);
    label(row, "Item " + std::to_string(i), 20.0f, vertical ? kAlignLeft : kAlignCenter, 12.0f);
  }
  if (vertical) {
    object& bar = attach(*root, make_scrollbar());
    set_anchors(bar, 1.0f, 0.0f, 1.0f, 1.0f);
    set_offsets(bar, -16.0f, 0.0f, 0.0f, 0.0f);
    sv["vertical_scrollbar"_key] = bar.id();
  }
  return root;
}

std::shared_ptr<object> make_progress_bar() {
  auto root = node("Progress Bar", 260.0f, 24.0f);
  mesh(*root, kTrack);
  object& trail = add(*root, "Trail", 0.0f, 0.0f);
  stretch(trail);
  set_anchors(trail, 0.0f, 0.0f, 0.75f, 1.0f);
  mesh(trail, kTrail);
  object& fill = add(*root, "Fill", 0.0f, 0.0f);
  stretch(fill);
  set_anchors(fill, 0.0f, 0.0f, 0.75f, 1.0f);
  mesh(fill, kAccent);
  dynamic& p = add_comp(*root, "UiProgressBarComponent");
  p["fill"_key] = fill.id();
  p["delayed_fill"_key] = trail.id();
  p["value"_key] = 0.75f;
  return root;
}

std::shared_ptr<object> make_text_input() {
  auto root = node("Text Input", 280.0f, 40.0f);
  mesh(*root, kTrack);
  object& l = add(*root, "Text", 0.0f, 0.0f);
  stretch(l, 10.0f, 0.0f, 10.0f, 0.0f);
  text(l, "", 20.0f, kAlignLeft);
  dynamic& t = interactable(*root, "UiTextInputComponent");
  t["label"_key] = l.id();
  t["placeholder"_key] = std::string{"Enter text..."};
  return root;
}

std::shared_ptr<object> make_input_prompt() {
  auto root = node("Input Prompt", 120.0f, 40.0f);
  text(*root, "[Enter]", 20.0f);
  add_comp(*root, "UiInputPromptComponent")["action"_key] = std::string{"UI/ui_submit"};
  return root;
}

std::shared_ptr<object> make_tooltip() {
  auto root = node("Tooltip", 240.0f, 40.0f);
  mesh(*root, kPanel);
  label(*root, "Tooltip", 18.0f, kAlignLeft, 10.0f);
  add_comp(*root, "UiTooltipComponent");
  return root;
}

/// A modal dialog: a dimming backdrop panel over the whole canvas with a
/// window holding a title, a message and OK/Cancel buttons. The buttons only
/// raise events: a script decides what they do ("back" closes the panel).
std::shared_ptr<object> make_modal_dialog() {
  auto root = node("Modal Dialog", 0.0f, 0.0f);
  stretch(*root);
  mesh(*root, kDim);
  dynamic& panel = add_comp(*root, "UiPanelComponent");
  panel["modal"_key] = true;
  panel["open_on_start"_key] = true;
  panel["transition"_key] = "Fade"_key;
  object& window = add(*root, "Window", 440.0f, 220.0f);
  mesh(window, kPanel);
  object& title = add(window, "Title", 0.0f, 0.0f);
  set_anchors(title, 0.0f, 0.0f, 1.0f, 0.0f);
  set_offsets(title, 20.0f, 12.0f, -20.0f, 52.0f);
  text(title, "Title", 26.0f, kAlignLeft);
  object& message = add(window, "Message", 0.0f, 0.0f);
  stretch(message, 20.0f, 56.0f, 20.0f, 64.0f);
  text(message, "Message", 20.0f, kAlignLeft);
  key_t ok_id{0U};
  for (const char* name : {"Cancel", "OK"}) {
    object& b = attach(window, make_button(name, name));
    const bool ok = std::string{name} == "OK";
    set_anchors(b, 1.0f, 1.0f, 1.0f, 1.0f);
    const float right = ok ? -20.0f : -150.0f;
    set_offsets(b, right - 120.0f, -56.0f, right, -16.0f);
    if (ok)
      ok_id = b.id();
  }
  panel["default_focus"_key] = ok_id;
  return root;
}

using recipe = std::function<std::shared_ptr<object>()>;

const std::vector<std::pair<std::string, recipe>>& recipes() {
  static const std::vector<std::pair<std::string, recipe>> all{
      {"Panel", make_panel},
      {"Text", make_text},
      {"Image", make_image},
      {"Button", [] { return make_button(); }},
      {"Toggle", [] { return make_toggle(); }},
      {"Switch", make_switch},
      {"Radio Group", make_radio_group},
      {"Tabs", make_tabs},
      {"Selector", make_selector},
      {"Dropdown", make_dropdown},
      {"Slider", make_slider},
      {"Scrollbar", make_scrollbar},
      {"Scroll View", [] { return make_scroll_view(true); }},
      {"Scroll View (Horizontal)", [] { return make_scroll_view(false); }},
      {"Progress Bar", make_progress_bar},
      {"Text Input", make_text_input},
      {"Input Prompt", make_input_prompt},
      {"Tooltip", make_tooltip},
      {"Touch Controls", make_touch_controls},
      {"Touch Button", [] { return make_touch_button(); }},
      {"Touch Stick", make_touch_stick},
      {"Modal Dialog", make_modal_dialog},
  };
  return all;
}

} // namespace

const std::vector<std::string>& ui_widget_recipe_names() {
  static const std::vector<std::string> names = [] {
    std::vector<std::string> out;
    for (const auto& [name, fn] : recipes())
      out.push_back(name);
    return out;
  }();
  return names;
}

std::shared_ptr<object> build_ui_widget(const std::string& name) {
  for (const auto& [n, fn] : recipes())
    if (n == name) {
      auto root = fn();
      link_parents(*root);
      return root;
    }
  return nullptr;
}

std::shared_ptr<object> build_ui_canvas() {
  auto root = object::create("Canvas");
  add_comp(*root, "PoseComponent");
  add_comp(*root, "UiCanvasComponent");
  link_parents(*root);
  return root;
}

} // namespace bdg::genie
