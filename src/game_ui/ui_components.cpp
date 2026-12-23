// MIT License © 2026 Binary Dice Games
/// @file ui_components.cpp
/// @brief Registers the game UI foundation components
///        (spec/44_game_ui/DESIGN.md sections 5.1-5.3).
#include "src/game_ui/ui_components.hpp"

#include "src/scene/object.hpp"
#include "src/editor/editor_icons.hpp"
#include "src/math/field_vector_view.hpp"
#include "src/scripting/script_attributes.hpp"

#include <algorithm>
#include <vector>

namespace bdg::genie {

using namespace bdg::bison;

namespace {

vec2 vec2_of(const dynamic& d, key_t k, vec2 fallback) {
  return read_vec2_or(d.findField(k), fallback);
}

ui::edges4 edges_of(const dynamic& d, key_t k) {
  ui::edges4 out{};
  if (const field* f = d.findField(k); f && f->is<std::vector<float>>()) {
    const auto& v = f->as<std::vector<float>>();
    for (size_t i = 0; i < std::min<size_t>(4, v.size()); ++i)
      out[i] = v[i];
  }
  return out;
}

field vec2_field(vec2 v, const char* name, const char* description, const char* category, int order) {
  return field{std::vector<float>{v.x, v.y}, attr<DisplayName>(name), attr<Description>(description),
      attr<Category>(category), attr<Order>(order)};
}

field edges_field(const char* name, const char* description, const char* category, int order) {
  return field{std::vector<float>{0.0f, 0.0f, 0.0f, 0.0f}, attr<DisplayName>(name), attr<Description>(description),
      attr<Category>(category), attr<Order>(order)};
}

} // namespace

// ── UiCanvasComponent ───────────────────────────────────────────────────────

bool ui_canvas_component::world_mode() const {
  return get_as<key_t>("render_mode"_key, "Screen"_key).id == "World"_key.id;
}

ui::scale_mode ui_canvas_component::scale_mode() const {
  const key_t k = get_as<key_t>("scale_mode"_key, "ReferenceResolution"_key);
  return k.id == "ConstantLayerUnits"_key.id ? ui::scale_mode::constant_layer_units
      : k.id == "ConstantPixels"_key.id      ? ui::scale_mode::constant_pixels
                                             : ui::scale_mode::reference_resolution;
}

vec2 ui_canvas_component::reference_resolution() const {
  return vec2_of(*this, "reference_resolution"_key, {1280.0f, 720.0f});
}

float ui_canvas_component::match() const {
  return get_as<float>("match"_key, 0.5f);
}

float ui_canvas_component::scale() const {
  return get_as<float>("scale"_key, 1.0f);
}

vec2 ui_canvas_component::world_size() const {
  return vec2_of(*this, "size"_key, {0.0f, 0.0f});
}

// ── UiRectComponent ─────────────────────────────────────────────────────────

ui::rect_spec ui_rect_component::spec() const {
  ui::rect_spec s;
  s.anchor_min = vec2_of(*this, "anchor_min"_key, s.anchor_min);
  s.anchor_max = vec2_of(*this, "anchor_max"_key, s.anchor_max);
  s.offset_min = vec2_of(*this, "offset_min"_key, s.offset_min);
  s.offset_max = vec2_of(*this, "offset_max"_key, s.offset_max);
  s.pivot = pivot();
  return s;
}

vec2 ui_rect_component::pivot() const {
  return vec2_of(*this, "pivot"_key, {0.5f, 0.5f});
}

ui_size_mode ui_rect_component::size_mode(int axis) const {
  const key_t k = get_as<key_t>(axis == 0 ? "size_mode_x"_key : "size_mode_y"_key, "Fixed"_key);
  return k.id == "Content"_key.id ? ui_size_mode::content
      : k.id == "Parent"_key.id   ? ui_size_mode::parent
                                  : ui_size_mode::fixed;
}

vec2 ui_rect_component::min_size() const {
  return vec2_of(*this, "min_size"_key, {0.0f, 0.0f});
}

vec2 ui_rect_component::preferred_size() const {
  return vec2_of(*this, "preferred_size"_key, {-1.0f, -1.0f});
}

vec2 ui_rect_component::flexible() const {
  return vec2_of(*this, "flexible"_key, {0.0f, 0.0f});
}

ui::edges4 ui_rect_component::margin() const {
  return edges_of(*this, "margin"_key);
}

bool ui_rect_component::ignore_layout() const {
  return get_as<bool>("ignore_layout"_key, false);
}

bool ui_rect_component::blocks_input() const {
  return get_as<bool>("blocks_input"_key, false);
}

void ui_rect_component::set_anchors(vec2 anchor_min, vec2 anchor_max) {
  (*this)["anchor_min"_key] = std::vector<float>{anchor_min.x, anchor_min.y};
  (*this)["anchor_max"_key] = std::vector<float>{anchor_max.x, anchor_max.y};
}

void ui_rect_component::set_offsets(vec2 offset_min, vec2 offset_max) {
  (*this)["offset_min"_key] = std::vector<float>{offset_min.x, offset_min.y};
  (*this)["offset_max"_key] = std::vector<float>{offset_max.x, offset_max.y};
}

void ui_rect_component::set_size_mode(int axis, ui_size_mode mode) {
  (*this)[axis == 0 ? "size_mode_x"_key : "size_mode_y"_key] = mode == ui_size_mode::content ? "Content"_key
      : mode == ui_size_mode::parent                                                         ? "Parent"_key
                                                                                             : "Fixed"_key;
}

// ── UiLayoutComponent ───────────────────────────────────────────────────────

ui::layout_spec ui_layout_component::spec() const {
  ui::layout_spec s;
  const key_t kind = get_as<key_t>("layout"_key, "Vertical"_key);
  s.kind = kind.id == "Horizontal"_key.id ? ui::layout_kind::horizontal
      : kind.id == "Grid"_key.id          ? ui::layout_kind::grid
                                          : ui::layout_kind::vertical;
  s.padding = edges_of(*this, "padding"_key);
  s.spacing = vec2_of(*this, "spacing"_key, {0.0f, 0.0f});
  const key_t a = get_as<key_t>("child_alignment"_key, "TopLeft"_key);
  struct named {
    key_t key;
    vec2 align;
  };
  const named table[] = {{"TopLeft"_key, {0.0f, 0.0f}}, {"Top"_key, {0.5f, 0.0f}}, {"TopRight"_key, {1.0f, 0.0f}},
      {"Left"_key, {0.0f, 0.5f}}, {"Center"_key, {0.5f, 0.5f}}, {"Right"_key, {1.0f, 0.5f}},
      {"BottomLeft"_key, {0.0f, 1.0f}}, {"Bottom"_key, {0.5f, 1.0f}}, {"BottomRight"_key, {1.0f, 1.0f}}};
  for (const named& n : table)
    if (n.key.id == a.id)
      s.align = n.align;
  s.control_width = get_as<bool>("control_child_width"_key, true);
  s.control_height = get_as<bool>("control_child_height"_key, false);
  s.expand_width = get_as<bool>("expand_width"_key, false);
  s.expand_height = get_as<bool>("expand_height"_key, false);
  s.reverse = get_as<bool>("reverse"_key, false);
  s.cell = vec2_of(*this, "grid_cell_size"_key, {100.0f, 100.0f});
  const key_t c = get_as<key_t>("grid_constraint"_key, "Flexible"_key);
  s.constraint = c.id == "FixedColumns"_key.id ? ui::grid_constraint::fixed_columns
      : c.id == "FixedRows"_key.id             ? ui::grid_constraint::fixed_rows
                                               : ui::grid_constraint::flexible;
  s.count = get_as<int32_t>("grid_count"_key, 2);
  return s;
}

// ── UiMaskComponent ─────────────────────────────────────────────────────────

bool ui_mask_component::enabled() const {
  return get_as<bool>("enabled"_key, true);
}

ui::edges4 ui_mask_component::padding() const {
  return edges_of(*this, "padding"_key);
}

// ── Registration ────────────────────────────────────────────────────────────

std::optional<rect> ui_parent_rect(const object& obj) {
  auto ud = std::dynamic_pointer_cast<object_parent>(obj.getUserdata());
  object* parent = ud ? ud->parent : nullptr;
  if (!parent)
    return std::nullopt;
  if (auto* rc = dynamic_cast<ui_rect_component*>(parent->find_component("UiRectComponent"_key)))
    return rc->laid_out_rect();
  if (auto* canvas = dynamic_cast<ui_canvas_component*>(parent->find_component("UiCanvasComponent"_key)))
    return canvas->laid_out_rect();
  return std::nullopt;
}

void register_ui_components() {
  {
    auto proto = dynamic_ptr{"UiCanvasComponent"_rkey, {}};
    proto->addField("render_mode"_rkey,
        field{"Screen"_rkey, attr<DisplayName>("Render Mode"),
            attr<Description>("Screen: the canvas is the visible view and follows the window. World: a fixed "
                              "size in world units (health bars, signs)."),
            attr<Enum>(Enum::table{{"Screen", 0}, {"World", 1}}), attr<Category>("Canvas"), attr<Order>(1)});
    proto->addField("scale_mode"_rkey,
        field{"ReferenceResolution"_rkey, attr<DisplayName>("Scale Mode"),
            attr<Description>("ReferenceResolution: children are authored at the reference resolution and "
                              "scaled to the window. ConstantPixels: one unit is one window pixel. "
                              "ConstantLayerUnits: layer units as they are."),
            attr<Enum>(Enum::table{{"ConstantLayerUnits", 0}, {"ReferenceResolution", 1}, {"ConstantPixels", 2}}),
            attr<Category>("Canvas"), attr<Order>(2)});
    proto->addField("reference_resolution"_rkey,
        vec2_field({1280.0f, 720.0f}, "Reference Resolution", "Design size in pixels for ReferenceResolution.",
            "Canvas", 3));
    proto->addField("match"_rkey,
        field{0.5f, attr<DisplayName>("Match"),
            attr<Description>("0: scale with the width, 1: with the height, between: a blend."),
            attr<Range>(0.0, 1.0), attr<Step>(0.05), attr<Category>("Canvas"), attr<Order>(4)});
    proto->addField("scale"_rkey,
        field{1.0f, attr<DisplayName>("Scale"),
            attr<Description>("Extra factor, multiplied by the player's ui.scale setting."), attr<Range>(0.05, 20.0),
            attr<Step>(0.05), attr<Category>("Canvas"), attr<Order>(5)});
    proto->addField("size"_rkey,
        vec2_field({0.0f, 0.0f}, "Size", "World mode: the canvas size in world units.", "Canvas", 6));
    proto->addField("respect_safe_area"_rkey,
        field{true, attr<DisplayName>("Respect Safe Area"),
            attr<Description>("Shrink the canvas to the window's safe area (notches, TV overscan)."),
            attr<Category>("Canvas"), attr<Order>(7)});
    proto->addField("sort_offset"_rkey,
        field{int32_t{0}, attr<DisplayName>("Sort Offset"),
            attr<Description>("Orders canvases on one layer for input (higher first)."), attr<Category>("Canvas"),
            attr<Order>(8)});
    proto->addField("navigation"_rkey,
        field{true, attr<DisplayName>("Navigation"),
            attr<Description>("Whether this canvas takes gamepad/keyboard focus."), attr<Category>("Canvas"),
            attr<Order>(9)});
    (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("UI Canvas"));
    (*proto)[dynamic::CLASS].addAttribute(attr<Category>("UI"));
    (*proto)[dynamic::CLASS].addAttribute(attr<EditorIcon>(genie_icon("ui_canvas"), 40));
    (*proto)[dynamic::CLASS].addAttribute(
        attr<Description>("The root of a game UI tree: sizes and scales it to the window (or a world size)."));
    dynamic::addClass("genie"_key, std::move(proto), "Component"_key,
        dynamic::make_factory<ui_canvas_component>("genie"_key, "UiCanvasComponent"_key));
  }
  {
    auto proto = dynamic_ptr{"UiRectComponent"_rkey, {}};
    proto->addField("anchor_min"_rkey,
        vec2_field({0.5f, 0.5f}, "Anchor Min", "Normalized point of the parent rect for the min edges.", "Rect", 1));
    proto->addField("anchor_max"_rkey,
        vec2_field({0.5f, 0.5f}, "Anchor Max",
            "Normalized point of the parent rect for the max edges; different from Anchor Min on an axis: "
            "the element stretches on it.",
            "Rect", 2));
    proto->addField("offset_min"_rkey,
        vec2_field({-50.0f, -15.0f}, "Offset Min", "Min edges relative to Anchor Min.", "Rect", 3));
    proto->addField("offset_max"_rkey,
        vec2_field({50.0f, 15.0f}, "Offset Max", "Max edges relative to Anchor Max.", "Rect", 4));
    proto->addField("pivot"_rkey,
        vec2_field({0.5f, 0.5f}, "Pivot", "The point at the object's position; rotation and scale pivot.", "Rect", 5));
    const Enum::table size_modes{{"Fixed", 0}, {"Content", 1}, {"Parent", 2}};
    proto->addField("size_mode_x"_rkey,
        field{"Fixed"_rkey, attr<DisplayName>("Size Mode X"),
            attr<Description>("Fixed: from the offsets. Content: the text, image or layout size. Parent: set by "
                              "the parent's layout."),
            attr<Enum>(size_modes), attr<Category>("Size"), attr<Order>(1)});
    proto->addField("size_mode_y"_rkey,
        field{"Fixed"_rkey, attr<DisplayName>("Size Mode Y"), attr<Description>("As Size Mode X, vertically."),
            attr<Enum>(size_modes), attr<Category>("Size"), attr<Order>(2)});
    proto->addField("min_size"_rkey,
        vec2_field({0.0f, 0.0f}, "Min Size", "Smallest size a parent layout gives it.", "Size", 3));
    proto->addField("preferred_size"_rkey,
        vec2_field({-1.0f, -1.0f}, "Preferred Size", "Size a parent layout prefers; -1: from the content.", "Size",
            4));
    proto->addField("flexible"_rkey,
        vec2_field({0.0f, 0.0f}, "Flexible", "Share of a parent layout's extra space.", "Size", 5));
    proto->addField("margin"_rkey,
        edges_field("Margin", "Space a parent layout leaves around it: left, top, right, bottom.", "Size", 6));
    proto->addField("ignore_layout"_rkey,
        field{false, attr<DisplayName>("Ignore Layout"),
            attr<Description>("A parent layout skips it (badges, overlays); it is placed by its anchors."),
            attr<Category>("Size"), attr<Order>(7)});
    proto->addField("blocks_input"_rkey,
        field{false, attr<DisplayName>("Blocks Input"),
            attr<Description>("Consumes pointer input over its rect (backgrounds, modal shades)."),
            attr<Category>("Rect"), attr<Order>(6)});
    (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("UI Rect"));
    (*proto)[dynamic::CLASS].addAttribute(attr<Category>("UI"));
    (*proto)[dynamic::CLASS].addAttribute(attr<EditorIcon>(genie_icon("frame"), 41));
    (*proto)[dynamic::CLASS].addAttribute(attr<Description>(
        "Anchored rect of a UI element: the layout pass writes its pose position and its mesh/text box."));
    dynamic::addClass("genie"_key, std::move(proto), "Component"_key,
        dynamic::make_factory<ui_rect_component>("genie"_key, "UiRectComponent"_key));
  }
  {
    auto proto = dynamic_ptr{"UiLayoutComponent"_rkey, {}};
    proto->addField("layout"_rkey,
        field{"Vertical"_rkey, attr<DisplayName>("Layout"), attr<Description>("How the children are arranged."),
            attr<Enum>(Enum::table{{"Horizontal", 0}, {"Vertical", 1}, {"Grid", 2}}), attr<Category>("Layout"),
            attr<Order>(1)});
    proto->addField("padding"_rkey, edges_field("Padding", "Left, top, right, bottom.", "Layout", 2));
    proto->addField("spacing"_rkey, vec2_field({0.0f, 0.0f}, "Spacing", "Between children.", "Layout", 3));
    proto->addField("child_alignment"_rkey,
        field{"TopLeft"_rkey, attr<DisplayName>("Child Alignment"),
            attr<Description>("Where the children sit when they do not fill the space."),
            attr<Enum>(Enum::table{{"TopLeft", 0}, {"Top", 1}, {"TopRight", 2}, {"Left", 3}, {"Center", 4},
                {"Right", 5}, {"BottomLeft", 6}, {"Bottom", 7}, {"BottomRight", 8}}),
            attr<Category>("Layout"), attr<Order>(4)});
    auto flag = [&](const char* key, bool value, const char* name, const char* description, int order) {
      proto->addField(key_t{key},
          field{value, attr<DisplayName>(name), attr<Description>(description), attr<Category>("Layout"),
              attr<Order>(order)});
    };
    bison::register_key_name(bison::hash("control_child_width"), "control_child_width");
    bison::register_key_name(bison::hash("control_child_height"), "control_child_height");
    bison::register_key_name(bison::hash("expand_width"), "expand_width");
    bison::register_key_name(bison::hash("expand_height"), "expand_height");
    bison::register_key_name(bison::hash("reverse"), "reverse");
    flag("control_child_width", true, "Control Child Width", "Set child widths from their sizes.", 5);
    flag("control_child_height", false, "Control Child Height", "Set child heights from their sizes.", 6);
    flag("expand_width", false, "Expand Width", "Give extra width to the children (by Flexible).", 7);
    flag("expand_height", false, "Expand Height", "Give extra height to the children (by Flexible).", 8);
    flag("reverse", false, "Reverse", "Right-to-left or bottom-to-top order.", 9);
    proto->addField("grid_cell_size"_rkey,
        vec2_field({100.0f, 100.0f}, "Grid Cell Size", "Grid: the size of every cell.", "Grid", 1));
    proto->addField("grid_constraint"_rkey,
        field{"Flexible"_rkey, attr<DisplayName>("Grid Constraint"),
            attr<Description>("Flexible: as many columns as fit. FixedColumns / FixedRows: Grid Count of them."),
            attr<Enum>(Enum::table{{"Flexible", 0}, {"FixedColumns", 1}, {"FixedRows", 2}}), attr<Category>("Grid"),
            attr<Order>(2)});
    proto->addField("grid_count"_rkey,
        field{int32_t{2}, attr<DisplayName>("Grid Count"), attr<Description>("Columns or rows."),
            attr<Range>(1.0, 1000.0), attr<Category>("Grid"), attr<Order>(3)});
    (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("UI Layout"));
    (*proto)[dynamic::CLASS].addAttribute(attr<Category>("UI"));
    (*proto)[dynamic::CLASS].addAttribute(attr<EditorIcon>(genie_icon("grid"), 42));
    (*proto)[dynamic::CLASS].addAttribute(
        attr<Description>("Arranges the children's UI rects horizontally, vertically or in a grid."));
    dynamic::addClass("genie"_key, std::move(proto), "Component"_key,
        dynamic::make_factory<ui_layout_component>("genie"_key, "UiLayoutComponent"_key));
  }
  {
    auto proto = dynamic_ptr{"UiMaskComponent"_rkey, {}};
    proto->addField("enabled"_rkey,
        field{true, attr<DisplayName>("Enabled"), attr<Description>("Clip the children to this rect."),
            attr<Category>("Mask"), attr<Order>(1)});
    proto->addField("padding"_rkey,
        edges_field("Padding", "Shrinks the clip rect: left, top, right, bottom.", "Mask", 2));
    (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("UI Mask"));
    (*proto)[dynamic::CLASS].addAttribute(attr<Category>("UI"));
    (*proto)[dynamic::CLASS].addAttribute(attr<EditorIcon>(genie_icon("frame"), 43));
    (*proto)[dynamic::CLASS].addAttribute(
        attr<Description>("Clips the children's drawing to this element's rect (scroll views, windows)."));
    dynamic::addClass("genie"_key, std::move(proto), "Component"_key,
        dynamic::make_factory<ui_mask_component>("genie"_key, "UiMaskComponent"_key));
  }
}

} // namespace bdg::genie
