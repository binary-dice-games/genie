// MIT License © 2026 Binary Dice Games
/// @file text_component.cpp
/// @brief Registers the TextComponent prototype and implements
///        text_component's local box and cached font resolution.
#include "src/scene/text_component.hpp"
#include "src/net/net_attributes.hpp"
#include "src/scripting/script_attributes.hpp"
#include "src/assets/asset_ref.hpp"
#include "src/editor/editor_icons.hpp"
#include "src/i18n/i18n_text.hpp"
#include "src/i18n/localization_manager.hpp"

#include <stdexcept>

#include "src/math/field_vector_view.hpp"

namespace bdg::genie {

using namespace bdg::bison;

rect text_component::local_rect() const {
  float width = cached_field_or<float>(*this, width_field_, "width"_key, 0.0f);
  float height = cached_field_or<float>(*this, height_field_, "height"_key, 0.0f);
  const vec2 pivot = read_vec2_or(findField("pivot"_key), {0.5f, 0.5f});
  const vec2 min{-width * pivot.x, -height * pivot.y};
  return rect{min, {min.x + width, min.y + height}};
}

void text_component::set_box_size(float width, float height) {
  field* w = ensured_field(*this, width_field_, "width"_key);
  field* h = ensured_field(*this, height_field_, "height"_key);
  if (w->get_as<float>() == width && h->get_as<float>() == height)
    return;
  *w = width;
  *h = height;
  mark_owner_dirty();
}

bool text_component::set_size_scale(float scale) {
  if (!(scale > 0.0f))
    scale = 1.0f;
  if (scale == size_scale_)
    return false;
  size_scale_ = scale;
  ++display_revision_; // layout caches re-measure
  return true;
}

bool text_component::set_pivot(vec2 pivot) {
  field& f = (*this)["pivot"_key];
  const vec2 before = read_vec2_or(&f, {0.5f, 0.5f});
  if (before.x == pivot.x && before.y == pivot.y)
    return false;
  f = std::vector<float>{pivot.x, pivot.y};
  mark_owner_dirty();
  return true;
}

std::vector<std::string> text_component::field_args() const {
  std::vector<std::string> out;
  const field* f = findField("text_args"_key);
  if (!f || !f->is<std::string>() || f->as<std::string>().empty())
    return out;
  const std::string& s = f->as<std::string>();
  size_t start = 0;
  while (true) {
    const size_t bar = s.find('|', start);
    out.push_back(s.substr(start, bar == std::string::npos ? std::string::npos : bar - start));
    if (bar == std::string::npos)
      break;
    start = bar + 1;
  }
  return out;
}

void text_component::set_runtime_args(std::vector<std::string> args) {
  if (has_runtime_args_ && runtime_args_ == args)
    return;
  runtime_args_ = std::move(args);
  has_runtime_args_ = true;
  display_valid_ = false;
}

void text_component::clear_runtime_args() {
  if (!has_runtime_args_)
    return;
  has_runtime_args_ = false;
  runtime_args_.clear();
  display_valid_ = false;
}

void text_component::set_runtime_plural_count(std::optional<int64_t> count) {
  if (runtime_count_ == count)
    return;
  runtime_count_ = count;
  display_valid_ = false;
}

const std::string& text_component::display_text(const localization_manager* l10n) {
  const std::string& raw = text();
  static const std::string kNoArgs;
  const field* args_field = findField("text_args"_key);
  const std::string& args_text =
      args_field && args_field->is<std::string>() ? args_field->as<std::string>() : kNoArgs;
  const int64_t count = runtime_count_ ? *runtime_count_ : static_cast<int64_t>(get_as<int32_t>("plural_count"_key, -1));
  const bool upper = get_as<bool>("uppercase"_key, false);
  const uint64_t rev = l10n ? l10n->revision() : 0;
  if (display_valid_ && raw == cached_raw_ && args_text == cached_args_ && count == cached_count_ &&
      upper == cached_upper_ && rev == cached_l10n_revision_ && l10n == cached_l10n_)
    return display_;
  cached_raw_ = raw;
  cached_args_ = args_text;
  cached_count_ = count;
  cached_upper_ = upper;
  cached_l10n_revision_ = rev;
  cached_l10n_ = l10n;
  display_valid_ = true;

  const std::vector<std::string> args = has_runtime_args_ ? runtime_args_ : field_args();
  const std::string language = l10n ? l10n->language() : std::string{"en"};
  std::string out;
  if (l10n && count >= 0 && wish::is_translatable(raw))
    out = l10n->translate_plural(raw, count, args.empty() ? std::vector<std::string>{std::to_string(count)} : args);
  else if (l10n)
    out = l10n->translate(raw, args);
  else
    out = args.empty() ? raw : i18n::format_message(language, raw, args);
  if (upper)
    out = i18n::to_upper(out);
  if (out != display_) {
    display_ = std::move(out);
    ++display_revision_;
  }
  return display_;
}

color4 text_component::color() const {
  return static_cast<color4>(color4_field_view(*cached_field(*this, color_field_, "color"_key)));
}

void text_component::set_font_name(const std::string& name) {
  *ensured_field(*this, font_name_field_, "font_name"_key) = name;
  resolved_font_.reset();
  resolved_font_name_.clear();
}

font_asset* text_component::resolved_font(asset_manager& manager) {
  return resolved_font(manager, nullptr);
}

font_asset* text_component::resolved_font(asset_manager& manager, const localization_manager* l10n) {
  const auto& base = cached_field(*this, font_name_field_, "font_name"_key)->as<std::string>();
  if (base.empty())
    return nullptr;
  const std::string name = l10n ? l10n->resolve_font(base) : base;
  if (!resolved_font_ || resolved_font_name_ != name) {
    resolved_font_name_ = name;
    try {
      resolved_font_ = std::dynamic_pointer_cast<font_asset>(manager.load(name, "FontAsset"_key));
    } catch (const std::runtime_error&) {
      resolved_font_.reset();
      return nullptr; // sandbox-escaping path
    }
  }
  return resolved_font_.get();
}

void register_text_component() {
  auto proto = dynamic_ptr{"TextComponent"_rkey, {}};
  (*proto)[dynamic::CLASS].addAttribute(attr<ScriptAlias>("text"));
  proto->addField(
      "width"_rkey,
      field{
          float{0.0f},
          attr<DisplayName>("Width"),
          attr<Description>("World-space width of the text box."),
          attr<Range>(0.0, 100000.0),
          attr<Step>(1.0),
          attr<Category>("Geometry"), attr<Order>(6)});
  proto->addField(
      "height"_rkey,
      field{
          float{0.0f},
          attr<DisplayName>("Height"),
          attr<Description>("World-space height of the text box."),
          attr<Range>(0.0, 100000.0),
          attr<Step>(1.0),
          attr<Category>("Geometry"), attr<Order>(7)});
  proto->addField(
      "text"_rkey,
      field{
          std::string{""},
          attr<Replicated>(),
          attr<DisplayName>("Text"),
          attr<Description>("The string to render, or a $$KEY translated into the game language."),
          attr<Category>("Content"), attr<Order>(0),
          attr<Multiline>(4)});
  proto->addField(
      "font_size"_rkey,
      field{
          float{0.0f},
          attr<DisplayName>("Font Size"),
          attr<Description>("Glyph size in world units (0 = the font asset's own size)."),
          attr<Range>(0.0, 10000.0),
          attr<Step>(0.5),
          attr<Category>("Content"), attr<Order>(5)});
  proto->addField(
      "font_name"_rkey,
      field{
          std::string{""},
          attr<DisplayName>("Font"),
          attr<Description>("Lookup name of the font_asset this component references."),
          attr<Category>("Content"), attr<Order>(4),
          attr<Hidden>(), // assigned through the Inspector's drop slot
          attr<AssetRef>("FontAsset", "set_font_name")});
  proto->addField(
      "color"_rkey,
      field{
          std::vector<float>{1.0f, 1.0f, 1.0f, 1.0f},
          attr<Replicated>(),
          attr<DisplayName>("Color"),
          attr<Description>("Tint."),
          attr<Category>("Appearance"), attr<Order>(9),
          attr<ColorField>()});
  // Drawn in the frame since spec/34_post_processing (DESIGN section 3.8).
  proto->addField(
      "lit"_rkey,
      field{false, attr<DisplayName>("Lit"),
          attr<Description>("Lit by scene lights like a sprite; off = always shows its own colour."),
          attr<Category>("Appearance"), attr<Order>(10)});
  proto->addField(
      "align"_rkey,
      field{"Left"_key, attr<DisplayName>("Align"), attr<Description>("Horizontal alignment of each line."),
          attr<Enum>(Enum::table{{"Left", 0}, {"Center", 1}, {"Right", 2}}), attr<Category>("Appearance"), attr<Order>(11)});
  // UI text (spec/44_game_ui/DESIGN.md section 6.11).
  proto->addField(
      "vertical_align"_rkey,
      field{"Top"_key, attr<DisplayName>("Vertical Align"), attr<Description>("Where the lines sit in the box."),
          attr<Enum>(Enum::table{{"Top", 0}, {"Middle", 1}, {"Bottom", 2}}), attr<Category>("Appearance"), attr<Order>(12)});
  proto->addField(
      "overflow"_rkey,
      field{"Wrap"_key, attr<DisplayName>("Overflow"),
          attr<Description>("Text larger than the box: Wrap (wrap words, drop lines below the box), Clip (no "
                            "wrapping, cut at the box), Ellipsis (wrap, end the last line with ...), Shrink "
                            "(reduce the size down to Min Font Size until it fits) or Overflow (draw past the "
                            "box)."),
          attr<Enum>(Enum::table{{"Wrap", 0}, {"Clip", 1}, {"Ellipsis", 2}, {"Shrink", 3}, {"Overflow", 4}}),
          attr<Category>("Appearance"), attr<Order>(13)});
  proto->addField(
      "min_font_size"_rkey,
      field{float{0.0f}, attr<DisplayName>("Min Font Size"),
          attr<Description>("Smallest size Shrink may use (0 = half the font size)."), attr<Range>(0.0, 10000.0),
          attr<Category>("Appearance"), attr<Order>(14)});
  proto->addField(
      "line_spacing"_rkey,
      field{float{1.0f}, attr<DisplayName>("Line Spacing"), attr<Description>("Line height multiplier."),
          attr<Range>(0.1, 10.0), attr<Step>(0.05), attr<Category>("Appearance"), attr<Order>(15)});
  proto->addField(
      "ground_orientation"_rkey,
      field{
          "Upright"_rkey,
          attr<DisplayName>("Ground Orientation"),
          attr<Description>("How the text sits in the world under camera perspective. \"Upright\": stands on "
                            "the ground at its origin as a billboard. \"Flat\": lies in the ground and is "
                            "foreshortened with it."),
          attr<Enum>(Enum::table{{"Upright", 0}, {"Flat", 1}}),
          attr<Category>("Appearance"), attr<Order>(16)});
  (void)"Flat"_rkey;
  proto->addField(
      "pivot"_rkey,
      field{std::vector<float>{0.5f, 0.5f}, attr<DisplayName>("Pivot"),
          attr<Description>("Point of the box at the object's origin ({0, 0} top-left, {1, 1} bottom-right)."),
          attr<Category>("Geometry"), attr<Order>(8)});
  proto->addField(
      "text_args"_rkey,
      field{std::string{""}, attr<DisplayName>("Arguments"),
          attr<Description>("Values for {0}, {1}... in the (translated) text, separated by |. An argument may be "
                            "a $$KEY. {0:n} formats a number, {0:p} a percent, in the current language."),
          attr<Category>("Content"), attr<Order>(1)});
  proto->addField(
      "plural_count"_rkey,
      field{int32_t{-1}, attr<DisplayName>("Plural Count"),
          attr<Description>("With a $$KEY text: picks KEY.one, KEY.few, KEY.other... for this count (-1 = not a "
                            "plural)."),
          attr<Range>(-1.0, 2147483647.0), attr<Category>("Content"), attr<Order>(2)});
  proto->addField(
      "uppercase"_rkey,
      field{false, attr<DisplayName>("Uppercase"), attr<Description>("Show the text upper-cased."),
          attr<Category>("Content"), attr<Order>(3)});
  proto->addField(
      "outline_width"_rkey,
      field{float{0.0f}, attr<DisplayName>("Outline Width"),
          attr<Description>("Outline thickness as a fraction of the glyph size (SDF fonts only)."),
          attr<Range>(0.0, 0.4), attr<Category>("Appearance"), attr<Order>(16)});
  proto->addField(
      "outline_color"_rkey,
      field{std::vector<float>{0.0f, 0.0f, 0.0f, 1.0f}, attr<DisplayName>("Outline Color"),
          attr<Category>("Appearance"), attr<Order>(17), attr<ColorField>()});
  proto->addField(
      "shadow_offset"_rkey,
      field{std::vector<float>{0.0f, 0.0f}, attr<DisplayName>("Shadow Offset"),
          attr<Description>("Drop shadow offset in local units; zero = no shadow."), attr<Category>("Appearance"), attr<Order>(18)});
  proto->addField(
      "shadow_color"_rkey,
      field{std::vector<float>{0.0f, 0.0f, 0.0f, 0.5f}, attr<DisplayName>("Shadow Color"),
          attr<Category>("Appearance"), attr<Order>(19), attr<ColorField>()});
  proto->addMethod(
      "set_font_name"_rkey,
      method{
          [](dynamic& self, const dynamic& p) -> dynamic {
            static_cast<text_component&>(self).set_font_name(p.as<std::string>("name"_key));
            return dynamic{};
          },
          attr<DisplayName>("set_font_name"),
          attr<Description>("Set the font lookup name and invalidate the cached resolved font. Params: "
                            "\"name\" (string).")});
  (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("Text Component"));
  (*proto)[dynamic::CLASS].addAttribute(attr<Category>("Rendering"));
  (*proto)[dynamic::CLASS].addAttribute(attr<EditorIcon>(genie_icon("text"), 75));
  (*proto)[dynamic::CLASS].addAttribute(
      attr<Description>("A world-space text label: a box, a string, a tint, and a font reference."));
  dynamic::addClass(
      "genie"_key,
      std::move(proto),
      "Component"_key,
      dynamic::make_factory<text_component>("genie"_key, "TextComponent"_key));
}

} // namespace bdg::genie
