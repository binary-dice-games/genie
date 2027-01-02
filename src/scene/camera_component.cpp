// MIT License © 2026 Binary Dice Games
/// @file camera_component.cpp
/// @brief Registers the CameraComponent prototype.
#include "src/scene/camera_component.hpp"
#include "src/scripting/script_attributes.hpp"
#include "src/editor/editor_icons.hpp"
#include "src/math/field_vector_view.hpp"
#include "src/scene/nested_data.hpp"
#include "src/scene/ref_param.hpp"

#include <algorithm>
#include <cmath>

namespace bdg::genie {

using namespace bdg::bison;

bool camera_component::clears() const {
  return get_as<key_t>("clear_flags"_key, "SolidColor"_key).id == "SolidColor"_key.id;
}

view_heading camera_component::heading() const {
  const bison::key_t key = get_as<bison::key_t>(bison::key_t{"view_direction"}, bison::key_t{"North"});
  if (key == bison::key_t{"East"})
    return view_heading::east;
  if (key == bison::key_t{"South"})
    return view_heading::south;
  if (key == bison::key_t{"West"})
    return view_heading::west;
  return view_heading::north;
}

color4 camera_component::background_color() const {
  auto* f = findField("background_color"_key);
  return f ? static_cast<color4>(color4_field_view(const_cast<field&>(*f))) : color4{0.1f, 0.1f, 0.12f, 1.0f};
}

camera_component::pixel_view camera_component::snap_to_pixels(
    vec2 position, float zoom, float viewport_w, float viewport_h, const view_2d& look) {
  // A few pixels of window padding must not drop 2x to 1x: whole steps
  // within 6% count (720 px tall / 360 units through a padded panel).
  const float z = std::max(1.0f, std::floor(zoom * 1.06f));
  // The world origin is drawn at v/2 - c * z, where c is the camera in screen
  // directions: turned, foreshortened and with its height (`-lift`) up the
  // screen. Round c * z - v/2, then solve for the camera.
  auto snap = [z](float c, float v) { return (std::round(c * z - v * 0.5f) + v * 0.5f) / z; };
  const vec2 turned = look.turn_vector(position);
  const float x = snap(turned.x, viewport_w);
  if (look.pitch == view_pitch::side) // the row's depth is not seen, the height is
    return {look.unturn_vector({x, turned.y}), z, -snap(look.lift, viewport_h)};
  const float squash = look.ground_squash();
  const float y = (snap(turned.y * squash + look.lift, viewport_h) - look.lift) / squash;
  return {look.unturn_vector({x, y}), z, -look.lift};
}

camera_component::pixel_view camera_component::snap_to_reference(
    vec2 position, float zoom, float viewport_h, float reference_w, float reference_h, const view_2d& look) {
  const float scale = viewport_h / reference_h;
  pixel_view out = snap_to_pixels(position, zoom / scale, reference_w, reference_h, look);
  out.zoom *= scale;
  return out;
}

color3 camera_component::color_filter() const {
  auto* f = findField("color_filter"_key);
  return f ? static_cast<color3>(color3_field_view(const_cast<field&>(*f))) : color3{1.0f, 1.0f, 1.0f};
}

// ── Post-processing slots (spec/34_post_processing/DESIGN.md section 3.2) ────

namespace {

bison::key_t slot_key(int32_t index) {
  return bison::key_t{std::to_string(index)};
}

/// @brief A key with its readable name registered, so a saved scene and the
///        editor show "curvature" rather than a hash.
bison::key_t named_key(const std::string& name) {
  register_key_name(hash(name.c_str()), name);
  return bison::key_t{name};
}

dynamic_ptr& effects_field(dynamic& self) {
  auto& effects = self.as<dynamic_ptr>("post_effects"_key);
  if (!effects)
    effects = dynamic_ptr{std::make_shared<dynamic>()};
  return effects;
}

/// @brief A copy of @p src without @p drop (bison has no named-field erase).
dynamic_ptr copy_without(const dynamic_ptr& src, bison::key_t drop) {
  auto out = std::make_shared<dynamic>();
  if (src) {
    src->forEach([&](bison::key_t k, const field& f) {
      if (k.id != drop.id)
        (*out)[k] = f;
    });
  }
  return dynamic_ptr{out};
}

std::vector<float> read_floats(const field& f) {
  if (f.is<std::vector<float>>())
    return f.as<std::vector<float>>();
  if (f.is<std::vector<int32_t>>()) {
    std::vector<float> out;
    for (int32_t v : f.as<std::vector<int32_t>>())
      out.push_back(static_cast<float>(v));
    return out;
  }
  if (f.is<float>())
    return {f.as<float>()};
  if (f.is<int32_t>())
    return {static_cast<float>(f.as<int32_t>())};
  if (f.is<bool>())
    return {f.as<bool>() ? 1.0f : 0.0f};
  return {};
}

} // namespace

vec2 camera_component::internal_resolution() const {
  auto* f = findField("internal_resolution"_key);
  if (!f)
    return {0.0f, 0.0f};
  std::vector<float> v = read_floats(*f);
  return v.size() >= 2 ? vec2{v[0], v[1]} : vec2{0.0f, 0.0f};
}

vec2 camera_component::distance_range() const {
  auto* f = findField("distance_range"_key);
  std::vector<float> v = f ? read_floats(*f) : std::vector<float>{};
  return v.size() >= 2 ? vec2{v[0], v[1]} : vec2{0.5f, 4.0f};
}

int32_t camera_component::effect_count() const {
  const auto* effects = findField<dynamic_ptr>("post_effects"_key);
  if (!effects || !*effects)
    return 0;
  int32_t n = 0;
  while (true) {
    const auto* e = (*effects)->findField<dynamic_ptr>(slot_key(n));
    if (!e || !*e)
      return n;
    ++n;
  }
}

dynamic_ptr camera_component::effect_slot(int32_t index) const {
  if (index < 0 || index >= effect_count())
    return dynamic_ptr{nullptr};
  const auto* effects = findField<dynamic_ptr>("post_effects"_key);
  const auto* e = (*effects)->findField<dynamic_ptr>(slot_key(index));
  return e ? *e : dynamic_ptr{nullptr};
}

dynamic_ptr camera_component::clone_effects() const {
  auto copy = std::make_shared<dynamic>();
  for (int32_t i = 0; i < effect_count(); ++i)
    (*copy)[slot_key(i)] = dynamic_ptr{std::make_shared<dynamic>(effect_slot(i)->clone())};
  return dynamic_ptr{copy};
}

int32_t camera_component::add_effect(const std::string& path) {
  return insert_effect(effect_count(), path);
}

int32_t camera_component::insert_effect(int32_t index, const std::string& path) {
  const int32_t count = effect_count();
  index = std::clamp(index, 0, count);
  dynamic& effects = *effects_field(*this);
  for (int32_t i = count; i > index; --i)
    effects[slot_key(i)] = effect_slot(i - 1);
  auto entry = std::make_shared<dynamic>();
  (*entry)["effect"_key] = path;
  (*entry)["enabled"_key] = true;
  (*entry)["weight"_key] = 1.0f;
  (*entry)["params"_key] = dynamic_ptr{std::make_shared<dynamic>()};
  (*entry)["textures"_key] = dynamic_ptr{std::make_shared<dynamic>()};
  effects[slot_key(index)] = dynamic_ptr{entry};
  return index;
}

void camera_component::remove_effect(int32_t index) {
  const int32_t count = effect_count();
  if (index < 0 || index >= count)
    return;
  dynamic& effects = *effects_field(*this);
  for (int32_t i = index; i + 1 < count; ++i)
    effects[slot_key(i)] = effect_slot(i + 1);
  effects[slot_key(count - 1)] = dynamic_ptr{nullptr};
}

void camera_component::move_effect(int32_t from, int32_t to) {
  const int32_t count = effect_count();
  if (from < 0 || from >= count || to < 0 || to >= count || from == to)
    return;
  dynamic_ptr moving = effect_slot(from);
  dynamic& effects = *effects_field(*this);
  if (from < to) {
    for (int32_t i = from; i < to; ++i)
      effects[slot_key(i)] = effect_slot(i + 1);
  } else {
    for (int32_t i = from; i > to; --i)
      effects[slot_key(i)] = effect_slot(i - 1);
  }
  effects[slot_key(to)] = moving;
}

int32_t camera_component::find_effect(const std::string& path) const {
  for (int32_t i = 0; i < effect_count(); ++i) {
    if (effect_slot(i)->get_as<std::string>("effect"_key, "") == path)
      return i;
  }
  return -1;
}

void camera_component::set_effect_enabled(int32_t index, bool enabled) {
  if (auto e = effect_slot(index))
    (*e)["enabled"_key] = enabled;
}

void camera_component::set_effect_region(int32_t index, post::effect_region region) {
  if (auto e = effect_slot(index))
    (*e)["region"_key] = static_cast<int32_t>(region);
}

void camera_component::set_effect_weight(int32_t index, float weight) {
  if (auto e = effect_slot(index))
    (*e)["weight"_key] = std::clamp(weight, 0.0f, 1.0f);
}

void camera_component::set_effect_param(int32_t index, const std::string& name, std::vector<float> value) {
  auto e = effect_slot(index);
  if (!e || name.empty())
    return;
  auto& params = e->as<dynamic_ptr>("params"_key);
  if (!params)
    params = dynamic_ptr{std::make_shared<dynamic>()};
  (*params)[named_key(name)] = std::move(value);
}

void camera_component::clear_effect_param(int32_t index, const std::string& name) {
  if (auto e = effect_slot(index)) {
    const auto* params = e->findField<dynamic_ptr>("params"_key);
    (*e)["params"_key] = copy_without(params ? *params : dynamic_ptr{}, bison::key_t{name});
  }
}

void camera_component::set_effect_texture(int32_t index, const std::string& name, const std::string& path) {
  auto e = effect_slot(index);
  if (!e || name.empty())
    return;
  auto& textures = e->as<dynamic_ptr>("textures"_key);
  if (!textures)
    textures = dynamic_ptr{std::make_shared<dynamic>()};
  (*textures)[named_key(name)] = path;
}

void camera_component::clear_effect_texture(int32_t index, const std::string& name) {
  if (auto e = effect_slot(index)) {
    const auto* textures = e->findField<dynamic_ptr>("textures"_key);
    (*e)["textures"_key] = copy_without(textures ? *textures : dynamic_ptr{}, bison::key_t{name});
  }
}

post::slot_state camera_component::effect_state(int32_t index, const post::effect_definition* def) const {
  post::slot_state out;
  dynamic_ptr e = effect_slot(index);
  if (!e)
    return out;
  out.effect = e->get_as<std::string>("effect"_key, "");
  out.enabled = e->get_as<bool>("enabled"_key, true);
  out.weight = e->get_as<float>("weight"_key, 1.0f);
  const int32_t region = e->get_as<int32_t>("region"_key, 0);
  if (region > 0 && region <= static_cast<int32_t>(post::effect_region::Unexplored))
    out.region = static_cast<post::effect_region>(region);
  if (!def)
    return out;
  if (const auto* params = e->findField<dynamic_ptr>("params"_key); params && *params) {
    for (const post::param_def& p : def->params) {
      if (const field* f = (*params)->findField(bison::key_t{p.name}))
        out.param_overrides[p.name] = read_floats(*f);
    }
  }
  if (const auto* textures = e->findField<dynamic_ptr>("textures"_key); textures && *textures) {
    for (const post::texture_def& t : def->textures) {
      if (const auto* f = (*textures)->findField<std::string>(bison::key_t{t.name}))
        out.texture_overrides[t.name] = *f;
    }
  }
  return out;
}

void register_camera_component() {
  auto proto = dynamic_ptr{"CameraComponent"_rkey, {}};
  (*proto)[dynamic::CLASS].addAttribute(attr<ScriptAlias>("camera"));
  proto->addField(
      "enabled"_rkey,
      field{true, attr<DisplayName>("Enabled"), attr<Description>("Disabled cameras are never the active one."),
          attr<Category>("Camera"), attr<Order>(0)});
  proto->addField(
      "priority"_rkey,
      field{int32_t{0}, attr<DisplayName>("Priority"),
          attr<Description>("The enabled camera with the highest priority renders the game (Unity: Depth)."),
          attr<Category>("Camera"), attr<Order>(1)});
  proto->addField(
      "orthographic_size"_rkey,
      field{float{360.0f}, attr<DisplayName>("Size"),
          attr<Description>("World units from the view centre to its top edge (Unity: Orthographic Size)."),
          attr<Range>(0.001, 100000.0), attr<Category>("Camera"), attr<Order>(2)});
  proto->addField(
      "clear_flags"_rkey,
      field{"SolidColor"_key, attr<DisplayName>("Clear Flags"),
          attr<Description>("\"SolidColor\" paints the background colour first; \"DontClear\" leaves it."),
          attr<Enum>(Enum::table{{"SolidColor", 0}, {"DontClear", 1}}), attr<Category>("Camera"), attr<Order>(6)});
  proto->addField(
      "background_color"_rkey,
      field{std::vector<float>{0.1f, 0.1f, 0.12f, 1.0f}, attr<DisplayName>("Background"),
          attr<Description>("Colour drawn behind the scene."), attr<Category>("Camera"), attr<Order>(7), attr<ColorField>()});
  proto->addField(
      "pixel_snap"_rkey,
      field{false, attr<DisplayName>("Pixel Snap"),
          attr<Description>("Pixel-art mode: integer zoom (screen pixels per world unit) and a position "
                            "snapped so texel edges land on screen pixels."),
          attr<Category>("Camera"), attr<Order>(5)});
  proto->addField(
      "perspective"_rkey,
      field{float{0.0f}, attr<DisplayName>("Perspective"),
          attr<Description>("Fake ground perspective (spec/49_fake_perspective): 0 is orthographic; larger "
                            "values tilt the ground away, so far objects shrink (the scale is 1 + value at the "
                            "bottom of the view and 1 - value at the top). Flat objects lie in the ground, "
                            "Upright ones stand on it (Ground Orientation). Game view only."),
          attr<Range>(0.0, 0.9), attr<Category>("Camera"), attr<Order>(6)});
  proto->addField(
      "perspective_lean"_rkey,
      field{float{0.0f}, attr<DisplayName>("Perspective Lean"),
          attr<Description>("How much tilemap levels converge with height under Perspective: 1 is a camera looking "
                            "down (walls lean away from the middle of the screen), 0 keeps verticals parallel to "
                            "the screen's y axis. Upright objects and tiles never lean."),
          attr<Range>(0.0, 1.0), attr<Category>("Camera"), attr<Order>(9)});
  proto->addField(
      "view_pitch"_rkey,
      field{"Top"_key, attr<DisplayName>("View Pitch"),
          attr<Description>("\"Top\" looks down on the floor, \"Side\" level along the depth axis "
                            "(spec/55_side_view), \"Isometric\" down along the cells' diagonals, square cells "
                            "drawn as 2:1 diamonds (spec/61_isometric_view)."),
          attr<Enum>(Enum::table{{"Top", 0}, {"Side", 1}, {"Isometric", 2}}), attr<Category>("Ground"), attr<Order>(10)});
  proto->addField(
      "horizon"_rkey,
      field{float{2.0f}, attr<DisplayName>("Horizon"),
          attr<Description>("Side view with Perspective: levels the eye is above the camera, so floors show."),
          attr<Category>("Ground"), attr<Order>(11)});
  proto->addField(
      "level_cull"_rkey,
      field{"Auto"_key, attr<DisplayName>("Level Cull"),
          attr<Description>("Side view: \"Auto\" and \"Below\" hide the depth rows in front of the camera's; "
                            "\"All\" draws every row."),
          attr<Enum>(Enum::table{{"Auto", 0}, {"Below", 1}, {"All", 2}}), attr<Category>("Ground"), attr<Order>(12)});
  proto->addField(
      "view_direction"_rkey,
      field{"North"_key, attr<DisplayName>("View Direction"),
          attr<Description>("Which way the Game view looks at the scene (spec/53_view_directions): \"North\" "
                            "puts world -y up on screen, \"East\" +x, \"South\" +y and \"West\" -x."),
          attr<Enum>(Enum::table{{"North", 0}, {"East", 1}, {"South", 2}, {"West", 3}}), attr<Category>("Ground"),
          attr<Order>(9)});
  proto->addField(
      "gamma"_rkey,
      field{float{1.0f}, attr<DisplayName>("Gamma"), attr<Description>("Gamma post-process (1 = unchanged)."),
          attr<Range>(0.1, 4.0), attr<Category>("Post-processing"), attr<Order>(11)});
  proto->addField(
      "exposure"_rkey,
      field{float{1.0f}, attr<DisplayName>("Exposure"), attr<Description>("Linear brightness multiplier."),
          attr<Range>(0.0, 8.0), attr<Category>("Post-processing"), attr<Order>(10)});
  proto->addField(
      "color_filter"_rkey,
      field{std::vector<float>{1.0f, 1.0f, 1.0f}, attr<DisplayName>("Color Filter"),
          attr<Description>("Multiplies the final image by this colour."), attr<Category>("Post-processing"), attr<Order>(12),
          attr<ColorField>()});
  // ── Post-processing stack (spec/34_post_processing/DESIGN.md 5.1) ────────
  proto->addField(
      "post_effects"_rkey,
      field{dynamic_ptr{std::make_shared<dynamic>()}, attr<DisplayName>("Effects"),
          attr<Description>("Effect slots: \"<index>\" -> {effect, enabled, weight, params, textures}."),
          attr<Category>("Post-processing"), attr<Order>(13), attr<Hidden>(),
          attr<NestedData>(NestedData::shape::named_list)});
  proto->addField(
      "sight_mask"_rkey,
      field{int32_t{1}, attr<DisplayName>("Sight Mask"),
          attr<Description>("Viewer channels that feed the sight buffer (regions and the sight input)."),
          attr<Category>("Post-processing"), attr<Order>(15)});
  proto->addField(
      "hdr"_rkey,
      field{false, attr<DisplayName>("HDR"),
          attr<Description>("Render the lit scene and Scene-stage effects in RGBA16F (values above 1)."),
          attr<Category>("Post-processing"), attr<Order>(8)});
  proto->addField(
      "tonemapper"_rkey,
      field{int32_t{0}, attr<DisplayName>("Tonemapper"),
          attr<Description>("Tone curve of the resolve between the Scene and Final stages."),
          attr<Enum>(Enum::table{{"None", 0}, {"Reinhard", 1}, {"ACES", 2}, {"AgX", 3}}),
          attr<Category>("Post-processing"), attr<Order>(9)});
  proto->addField(
      "internal_resolution"_rkey,
      field{std::vector<float>{0.0f, 0.0f}, attr<DisplayName>("Internal Resolution"),
          attr<Description>("Render the scene at this fixed size (0, 0 = the view's size), then upscale."),
          attr<Category>("Camera"), attr<Order>(3)});
  proto->addField(
      "upscale_filter"_rkey,
      field{int32_t{0}, attr<DisplayName>("Upscale Filter"),
          attr<Description>("How an internal resolution is scaled to the view."),
          attr<Enum>(Enum::table{{"Nearest", 0}, {"Linear", 1}}), attr<Category>("Camera"), attr<Order>(4)});
  proto->addField(
      "distance_range"_rkey,
      field{std::vector<float>{0.5f, 4.0f}, attr<DisplayName>("Distance Range"),
          attr<Description>("Layer camera distance mapped to 0..1 in the post-processing depth input."),
          attr<Category>("Post-processing"), attr<Order>(14)});

  auto slot_method = [&](const char* name, std::vector<std::string> args, const char* description, auto fn) {
    proto->addMethod(key_t{name}, method{fn, attr<DisplayName>(name), attr<ScriptArgs>(std::move(args)),
                                       attr<Description>(description)});
    register_key_name(hash(name), name);
  };
  slot_method("effect_count", {}, "Number of effect slots, as \"count\".", [](dynamic& self, const dynamic&) {
    dynamic r;
    r["count"_key] = static_cast<camera_component&>(self).effect_count();
    return r;
  });
  slot_method("add_effect", {"path:str"},
      "Append an effect slot. Params: \"path\" (effect asset path). Returns \"index\".",
      [](dynamic& self, const dynamic& p) {
        dynamic r;
        r["index"_key] = static_cast<camera_component&>(self).add_effect(p.get_as<std::string>("path"_key, ""));
        return r;
      });
  slot_method("insert_effect", {"index:int", "path:str"},
      "Insert an effect slot. Params: \"index\", \"path\". Returns \"index\".",
      [](dynamic& self, const dynamic& p) {
        dynamic r;
        r["index"_key] = static_cast<camera_component&>(self).insert_effect(
            p.get_as<int32_t>("index"_key, 0), p.get_as<std::string>("path"_key, ""));
        return r;
      });
  slot_method("remove_effect", {"index:int"}, "Remove an effect slot. Params: \"index\".",
      [](dynamic& self, const dynamic& p) {
        static_cast<camera_component&>(self).remove_effect(p.get_as<int32_t>("index"_key, -1));
        return dynamic{};
      });
  slot_method("move_effect", {"from:int", "to:int"}, "Move an effect slot. Params: \"from\", \"to\".",
      [](dynamic& self, const dynamic& p) {
        static_cast<camera_component&>(self).move_effect(
            p.get_as<int32_t>("from"_key, -1), p.get_as<int32_t>("to"_key, -1));
        return dynamic{};
      });
  slot_method("find_effect", {"path:str"}, "First slot using an effect, as \"index\" (-1 if none).",
      [](dynamic& self, const dynamic& p) {
        dynamic r;
        r["index"_key] = static_cast<camera_component&>(self).find_effect(p.get_as<std::string>("path"_key, ""));
        return r;
      });
  slot_method("set_effect_enabled", {"index:int", "enabled"},
      "Enable/disable a slot. Params: \"index\", \"enabled\".", [](dynamic& self, const dynamic& p) {
        static_cast<camera_component&>(self).set_effect_enabled(
            p.get_as<int32_t>("index"_key, -1), p.get_as<bool>("enabled"_key, true));
        return dynamic{};
      });
  slot_method("set_effect_region", {"index:int", "region:str"},
      "Show a slot's effect only in a region of the sight buffer: \"All\", \"Visible\", \"Hidden\", "
      "\"Remembered\" or \"Unexplored\". Params: \"index\", \"region\".",
      [](dynamic& self, const dynamic& p) {
        const std::string name = p.get_as<std::string>("region"_key, "All");
        for (int32_t r = 0; r < 5; ++r)
          if (name == post::kRegionNames[r])
            static_cast<camera_component&>(self).set_effect_region(
                p.get_as<int32_t>("index"_key, -1), static_cast<post::effect_region>(r));
        return dynamic{};
      });
  slot_method("set_effect_weight", {"index:int", "weight"},
      "Set a slot's blend weight (0-1). Params: \"index\", \"weight\".", [](dynamic& self, const dynamic& p) {
        static_cast<camera_component&>(self).set_effect_weight(
            p.get_as<int32_t>("index"_key, -1), p.get_as<float>("weight"_key, 1.0f));
        return dynamic{};
      });
  slot_method("set_effect_param", {"index:int", "name:str", "value"},
      "Override an effect parameter (1-4 numbers). Params: \"index\", \"name\", \"value\".",
      [](dynamic& self, const dynamic& p) {
        const field* value = p.findField("value"_key);
        static_cast<camera_component&>(self).set_effect_param(p.get_as<int32_t>("index"_key, -1),
            p.get_as<std::string>("name"_key, ""), value ? read_floats(*value) : std::vector<float>{});
        return dynamic{};
      });
  slot_method("clear_effect_param", {"index:int", "name:str"},
      "Remove a parameter override. Params: \"index\", \"name\".", [](dynamic& self, const dynamic& p) {
        static_cast<camera_component&>(self).clear_effect_param(
            p.get_as<int32_t>("index"_key, -1), p.get_as<std::string>("name"_key, ""));
        return dynamic{};
      });
  slot_method("set_effect_texture", {"index:int", "name:str", "path:str"},
      "Override an effect texture. Params: \"index\", \"name\", \"path\".", [](dynamic& self, const dynamic& p) {
        static_cast<camera_component&>(self).set_effect_texture(p.get_as<int32_t>("index"_key, -1),
            p.get_as<std::string>("name"_key, ""), p.get_as<std::string>("path"_key, ""));
        return dynamic{};
      });
  slot_method("clear_effect_texture", {"index:int", "name:str"},
      "Remove a texture override. Params: \"index\", \"name\".", [](dynamic& self, const dynamic& p) {
        static_cast<camera_component&>(self).clear_effect_texture(
            p.get_as<int32_t>("index"_key, -1), p.get_as<std::string>("name"_key, ""));
        return dynamic{};
      });
  slot_method("reset_history", {}, "Invalidate post-processing history next frame (a camera cut).",
      [](dynamic& self, const dynamic&) {
        static_cast<camera_component&>(self).reset_history();
        return dynamic{};
      });

  (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("Camera Component"));
  (*proto)[dynamic::CLASS].addAttribute(attr<Category>("Rendering"));
  (*proto)[dynamic::CLASS].addAttribute(attr<EditorIcon>(genie_icon("camera"), 95));
  (*proto)[dynamic::CLASS].addAttribute(attr<ViewportIcon>("Cameras", ""));
  (*proto)[dynamic::CLASS].addAttribute(
      attr<Description>("The camera the Game view and the game player render through."));
  dynamic::addClass(
      "genie"_key,
      std::move(proto),
      "Component"_key,
      dynamic::make_factory<camera_component>("genie"_key, "CameraComponent"_key));
}

} // namespace bdg::genie
