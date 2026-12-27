// MIT License © 2026 Binary Dice Games
/// @file asset_preview_scene.cpp
#include "src/editor/asset_preview_scene.hpp"

#ifdef WISH_IMGUI_ENABLED

#include "genie_preview_art.h"

#include "src/assets/asset_manager.hpp"
#include "src/assets/post_effect_asset.hpp"
#include "src/assets/shader_asset.hpp"
#include "src/baked/baked_atlas.hpp"
#include "src/editor/editor_icons.hpp"
#include "src/imgui/post_processing.hpp"
#include "src/logging/genie_log.hpp"
#include "src/render/deferred_renderer.hpp"
#include "src/render/post_chain.hpp"
#include "src/scene/camera_component.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/light_component.hpp"
#include "src/scene/object.hpp"
#include "src/scene/occluder_component.hpp"
#include "src/scene/pose_component.hpp"
#include "src/scene/scene.hpp"
#include "src/scene/sprite_component.hpp"
#include "src/scene/vision_component.hpp"
#include "src/scene/vision_map_component.hpp"
#include "src/server/genie_context.hpp"
#include "src/server/scene_manager.hpp"
#include "src/vision/vision_memory.hpp"

#include "src/rmi/shared/ids.hpp"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <iterator>

namespace bdg::genie {

using namespace bdg::bison;

namespace {

/// The page rectangles of tools/preview_art/make_preview_art.py.
const std::vector<baked::atlas_image_record>& art_images() {
  static const std::vector<baked::atlas_image_record> images = [] {
    std::vector<baked::atlas_image_record> out;
    const auto add = [&out](const char* name, int32_t x, int32_t y, int32_t w, int32_t h) {
      baked::atlas_image_record image;
      image.name = name;
      image.x = x;
      image.y = y;
      image.w = w;
      image.h = h;
      out.push_back(std::move(image));
    };
    add("backdrop", 0, 0, 512, 512);
    add("hills", 0, 512, 512, 256);
    add("ground", 0, 768, 512, 128);
    add("hero", 520, 0, 192, 224);
    add("crate", 720, 0, 128, 128);
    add("tree", 856, 0, 160, 224);
    add("lamp", 520, 232, 96, 192);
    return out;
  }();
  return images;
}

std::string art_dir() {
  return std::string(kGenieIconDir) + "/preview_v" + std::to_string(kAssetPreviewVersion);
}

std::string art_image(const std::string& name) {
  return art_dir() + "/preview.atlas#" + name;
}

template <typename T>
dynamic_ptr as_dynamic(const std::shared_ptr<T>& p) {
  return dynamic_ptr{std::static_pointer_cast<dynamic>(p)};
}

/// @brief Adds a new component @p klass to @p obj.
template <typename T>
T& add_component(object& obj, const char* klass) {
  auto component = dynamic::instantiate<T>("genie"_key, key_t{klass});
  obj.set_component(key_t{klass}, as_dynamic(component));
  return *component;
}

/// @brief A new object at (@p x, @p y) on @p lyr.
std::shared_ptr<object> add_object(layer& lyr, const std::string& name, float x, float y) {
  auto obj = dynamic::instantiate<object>("genie"_key, "Object"_key);
  (*obj)["id"_key] = rmi::shared::generate_id();
  add_component<pose_component>(*obj, "PoseComponent").set_position(x, y);
  register_key_name(hash(name.c_str()), name);
  lyr.add_object(key_t{name}, as_dynamic(obj));
  return obj;
}

struct placed_sprite {
  std::shared_ptr<object> obj;
  sprite_component& sprite;
};

/// @brief Adds a sprite showing @p image, @p w x @p h units large.
placed_sprite add_sprite(
    layer& lyr, const std::string& name, const std::string& image, float x, float y, float w, float h,
    std::vector<float> mask = {}) {
  auto obj = add_object(lyr, name, x, y);
  auto& sprite = add_component<sprite_component>(*obj, "SpriteComponent");
  sprite["width"_key] = w;
  sprite["height"_key] = h;
  sprite.set_image(art_image(image));
  if (!mask.empty())
    sprite["post_mask"_key] = std::move(mask);
  return {obj, sprite};
}

std::shared_ptr<layer> add_layer(scene& sc, const std::string& name, float distance, int32_t order) {
  auto lyr = dynamic::instantiate<layer>("genie"_key, "Layer"_key);
  (*lyr)["camera_distance"_key] = distance;
  (*lyr)["order"_key] = order;
  register_key_name(hash(name.c_str()), name);
  sc.add_layer(key_t{name}, as_dynamic(lyr));
  return lyr;
}

constexpr vec2 kHeroAt{0.0f, 26.0f};
constexpr vec2 kHeroVelocity{6.0f, 0.0f}; ///< World units per frame, in a still picture.
constexpr float kFloor = 98.0f;           ///< Where things stand.
constexpr float kShaderViewSize = 84.0f;  ///< Half the height shown, for a sprite shader.
constexpr int kMaxAssetFrames = 8;

/// @brief What has been seen around the viewer: all of it nearby, then what
///        is remembered from longer and longer ago, then nothing.
std::shared_ptr<vision_memory> make_memory(float cell) {
  auto memory = std::make_shared<vision_memory>();
  memory->clock = 40.0;
  for (int32_t y = -12; y <= 12; ++y)
    for (int32_t x = -12; x <= 12; ++x) {
      const float dx = (static_cast<float>(x) + 0.5f) * cell;
      const float dy = (static_cast<float>(y) + 0.5f) * cell - kFloor;
      const float distance = std::sqrt(dx * dx + dy * dy);
      if (distance > 155.0f)
        continue;
      vision_cell seen;
      seen.explored = 255;
      seen.visible = distance < 95.0f ? 255 : 0;
      seen.illuminated = seen.visible;
      seen.last_seen = memory->clock - std::max(0.0, static_cast<double>(distance - 95.0f) * 0.3);
      memory->set({x, y}, seen);
    }
  return memory;
}

bool has_suffix(const std::string& s, const std::string& suffix) {
  return s.size() >= suffix.size() && s.compare(s.size() - suffix.size(), suffix.size(), suffix) == 0;
}

} // namespace

bool is_previewable_asset(const std::string& path) {
  return has_suffix(path, ".postfx") || has_suffix(path, ".shader");
}

void install_preview_art(const std::filesystem::path& resource_dir) {
  namespace fs = std::filesystem;
  std::error_code ec;
  const fs::path dir = resource_dir / art_dir();
  fs::create_directories(dir, ec);
  // Rewritten whenever it differs: a file left by an earlier build may be in a
  // format this one cannot read, and the preview would stay empty.
  const auto write = [&](const std::string& name, const void* data, size_t size) {
    const fs::path file = dir / name;
    if (fs::file_size(file, ec) == size && !ec) {
      std::ifstream in(file, std::ios::binary);
      if (std::equal(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>(),
              static_cast<const char*>(data), static_cast<const char*>(data) + size))
        return;
    }
    std::ofstream out(file, std::ios::binary);
    out.write(static_cast<const char*>(data), static_cast<std::streamsize>(size));
    if (!out)
      log_warning(kLogAssets, "cannot write " + file.string());
  };
  for (size_t i = 0; i < genie_preview_art_count; ++i)
    write(genie_preview_art[i].name, genie_preview_art[i].data, genie_preview_art[i].size);
  baked::atlas_data atlas;
  atlas.page_width = 1024;
  atlas.page_height = 896;
  atlas.albedo_pages = 1;
  atlas.normal_pages = 1;
  atlas.images = art_images();
  baked::build_atlas_tables(atlas);
  const auto bytes = baked::encode_atlas(atlas);
  write("preview.atlas", bytes.data(), bytes.size());
}

asset_preview_scene::asset_preview_scene(std::string name, int slot)
    : name_(std::move(name)), slot_(slot), state_key_(std::hash<std::string>{}(name_) | 1u) {
  build();
}

void asset_preview_scene::build() {
  scene_ = dynamic::instantiate<scene>("genie"_key, "Scene"_key);

  // The camera shows 360 x 360 world units; farther layers are shown smaller.
  auto backdrop = add_layer(*scene_, "Backdrop", 3.0f, 0);
  add_sprite(*backdrop, "Sky", "backdrop", 0.0f, 0.0f, 1240.0f, 1240.0f);

  auto middle = add_layer(*scene_, "Middle", 1.8f, 1);
  add_sprite(*middle, "Hills", "hills", 0.0f, 190.0f, 800.0f, 400.0f);

  auto front = add_layer(*scene_, "Front", 1.0f, 2);
  add_sprite(*front, "Ground", "ground", 0.0f, 151.0f, 480.0f, 120.0f);
  add_sprite(*front, "Tree", "tree", -122.0f, 24.0f, 107.0f, 150.0f, {0.0f, 0.0f, 1.0f});
  const auto crate = add_sprite(*front, "Crate", "crate", 92.0f, kFloor - 34.0f, 68.0f, 68.0f, {0.0f, 1.0f, 0.0f});
  add_component<occluder_component>(*crate.obj, "OccluderComponent");
  const auto lamp = add_sprite(*front, "Lamp", "lamp", 146.0f, 32.0f, 66.0f, 132.0f);
  lamp.sprite["emissive"_key] = 0.6f;
  const auto hero = add_sprite(*front, "Hero", "hero", kHeroAt.x, kHeroAt.y, 124.0f, 145.0f, {1.0f, 0.0f, 0.0f});
  hero_ = hero.obj;
  hero_sprite_ = &hero.sprite;

  auto sun = add_object(*front, "Ambient", 0.0f, 0.0f);
  auto& ambient = add_component<light_component>(*sun, "LightComponent");
  ambient["light_type"_key] = "Ambient"_key;
  ambient["color"_key] = std::vector<float>{0.82f, 0.88f, 1.0f};
  ambient["intensity"_key] = 0.62f;
  auto glow = add_object(*front, "Glow", 146.0f, -10.0f);
  auto& light = add_component<light_component>(*glow, "LightComponent");
  light["color"_key] = std::vector<float>{1.0f, 0.82f, 0.5f};
  light["intensity"_key] = 1.7f;
  light["range"_key] = 260.0f;

  // `sight`: the viewer sees the near floor, behind the crate it does not.
  auto viewer = add_object(*front, "Viewer", 0.0f, kFloor);
  auto& eye = add_component<vision_component>(*viewer, "VisionComponent");
  eye["range"_key] = 105.0f;
  eye["softness"_key] = 16.0f;
  auto map_object = add_object(*front, "Memory", 0.0f, 0.0f);
  auto& map = add_component<vision_map_component>(*map_object, "VisionMapComponent");
  constexpr float kCell = 15.0f;
  map["cell_size"_key] = std::vector<float>{kCell, kCell};
  map["persist"_key] = false;
  map.attach_memory(make_memory(kCell));

  camera_object_ = add_object(*front, "Camera", 0.0f, 0.0f);
  camera_ = &add_component<camera_component>(*camera_object_, "CameraComponent");
  (*camera_)["orthographic_size"_key] = 180.0f;
}

bool asset_preview_scene::is_shader() const {
  return has_suffix(path_, ".shader");
}

void asset_preview_scene::show(context& gs, const std::string& path) {
  path_ = path;
  asset_.reset();
  settings_ = {};
  defaults_.clear();
  default_frames_ = 1;
  ready_ = false;
  idle_renders_ = 0;
  report_ = {};
  while (camera_->effect_count() > 0)
    camera_->remove_effect(0);
  hero_sprite_->set_shader_name("");
  hero_sprite_->set_image(art_image("hero"));
  (*camera_)["hdr"_key] = false;
  (*camera_)["orthographic_size"_key] = is_shader() ? kShaderViewSize : 180.0f;
  set_offsets({}, {});
  if (!gs.asset_manager)
    return;
  install_preview_art(gs.resource_dir);
  asset_ = gs.asset_manager->load(path, is_shader() ? "ShaderAsset"_key : "PostEffectAsset"_key);
  if (is_shader())
    hero_sprite_->set_shader_name(path);
  else
    camera_->add_effect(path);
}

asset_preview_scene::status asset_preview_scene::poll(context& gs, std::string& error) {
  if (!asset_ || !gs.asset_manager) {
    error = "it cannot be loaded";
    return status::failed;
  }
  const key_t state = asset_->state();
  if (state == "failed"_key) {
    error = "it failed to load";
    return status::failed;
  }
  if (state != "loaded"_key)
    return status::loading;

  std::map<std::string, int> sizes;
  std::vector<std::string> textures;
  std::string base;
  if (auto* effect = dynamic_cast<post_effect_asset*>(asset_.get())) {
    const auto def = effect->resolved_definition(*gs.asset_manager);
    base = effect->base_path();
    if (!def) {
      const auto parent = base.empty() ? nullptr : gs.asset_manager->find(base, "PostEffectAsset"_key);
      if (parent && parent->state() != "failed"_key && !static_cast<post_effect_asset&>(*parent).is_preset())
        return status::loading;
      error = "its base effect \"" + base + "\" failed to load";
      return status::failed;
    }
    if (def != definition_) {
      definition_ = def;
      ++revision_;
    }
    defaults_.clear();
    default_frames_ = 1;
    for (const post::param_def& p : def->params) {
      sizes[p.name] = p.components;
      defaults_[p.name] = {p.default_value.begin(), p.default_value.begin() + std::clamp(p.components, 1, 4)};
    }
    for (const post::texture_def& t : def->textures)
      textures.push_back(t.name);
    for (const post::pass_def& pass : def->passes)
      if (std::find(pass.inputs.begin(), pass.inputs.end(), "motion") != pass.inputs.end())
        default_frames_ = 2;
    if (def->history > 0 || def->feedback)
      default_frames_ = kMaxAssetFrames;
    (*camera_)["hdr"_key] = def->stage == post::effect_stage::Scene;
  } else if (auto* shader = dynamic_cast<shader_asset*>(asset_.get())) {
    hero_sprite_->resolved_shader(*gs.asset_manager);
    std::vector<uint8_t> code = shader->fragment_spv();
    const std::string glsl = shader->fragment_glsl();
    code.insert(code.end(), glsl.begin(), glsl.end());
    if (code != code_) {
      code_ = std::move(code);
      ++revision_;
    }
    defaults_.clear();
    for (size_t i = 0; i < shader->param_count(); ++i) {
      shader_param_desc* p = shader->param_at(i);
      if (!p || p->get_as<int32_t>("usage"_key, 0) != static_cast<int32_t>(ShaderParamUsage::Custom))
        continue;
      const std::string name = p->get_as<std::string>("name"_key, "");
      defaults_[name] = p->get_as<std::vector<float>>("default_value"_key, {});
      sizes[name] = static_cast<int>(defaults_[name].size());
    }
    for (size_t i = 0; i < shader->texture_count(); ++i)
      if (shader_texture_desc* t = shader->texture_at(i))
        textures.push_back(t->get_as<std::string>("name"_key, ""));
  }
  if (ready_)
    return status::ready;

  settings_ = read_asset_preview(gs, path_, base);
  settings_.keep_declared(sizes, textures, path_);
  if (is_shader() && !settings_.image.empty())
    hero_sprite_->set_image(settings_.image);
  set_offsets({}, {});
  set_values(gs, true);
  ready_ = true;
  return status::ready;
}

int asset_preview_scene::frames() const {
  if (settings_.frames)
    return *settings_.frames;
  const bool moves = settings_.camera_velocity.x != 0.0f || settings_.camera_velocity.y != 0.0f;
  return std::max(default_frames_, moves ? 2 : 1);
}

void asset_preview_scene::set_values(context& gs, bool use_settings, const preview_values& over) {
  preview_values values = defaults_;
  if (use_settings)
    for (const auto& [name, value] : settings_.params)
      values[name] = value;
  for (const auto& [name, value] : over)
    if (const auto it = values.find(name); it != values.end() && it->second.size() == value.size())
      it->second = value;
  if (is_shader()) {
    if (gs.asset_manager)
      hero_sprite_->resolved_shader(*gs.asset_manager);
    if (auto* params = hero_sprite_->findField<dynamic_ptr>("shader_params"_key); params && *params)
      for (const auto& [name, value] : values)
        (**params)[key_t{name}] = value;
    if (auto* textures = hero_sprite_->findField<dynamic_ptr>("shader_textures"_key); textures && *textures)
      for (const auto& [name, texture] : settings_.textures)
        (**textures)[key_t{name}] = texture;
    return;
  }
  for (const auto& [name, value] : values)
    camera_->set_effect_param(0, name, value);
  for (const auto& [name, texture] : settings_.textures)
    camera_->set_effect_texture(0, name, texture);
}

void asset_preview_scene::set_bare(bool bare) {
  if (is_shader())
    hero_sprite_->set_shader_name(bare ? std::string{} : path_);
  else
    camera_->set_effect_enabled(0, !bare);
}

void asset_preview_scene::set_offsets(vec2 hero, vec2 camera) {
  const vec2 at = is_shader() ? kHeroAt : vec2{0.0f, 0.0f};
  static_cast<pose_component*>(hero_->find_component("PoseComponent"_key))
      ->set_position(kHeroAt.x + hero.x, kHeroAt.y + hero.y);
  static_cast<pose_component*>(camera_object_->find_component("PoseComponent"_key))
      ->set_position(at.x + camera.x, at.y + camera.y);
}

bool asset_preview_scene::render(wish::imgui_renderer& r, context& gs, const target& out) {
  if (!gs.scene_manager)
    return false;
  offscreen_view view;
  view.use_scene_camera = true;
  view.fixed_inputs = out.inputs;
  view.readback = out.rgba != nullptr;
  view.output_id = out.output_id;
  view.state_key = state_key_;
  view.slot = slot_;
  view.report = &report_;
  std::vector<uint8_t> unused;

  const key_t key{name_};
  gs.scene_manager->add_scratch(key, scene_);
  struct unregister {
    context& gs;
    key_t key;
    ~unregister() { gs.scene_manager->unload(key); }
  } guard{gs, key};
  return render_scene_offscreen(r, gs, name_, out.size, view, out.rgba ? *out.rgba : unused);
}

bool asset_preview_scene::render_still(wish::imgui_renderer& r, context& gs, int index, target out) {
  const int count = frames();
  if (index == 0)
    if (auto* gpu = dynamic_cast<deferred_capable_renderer*>(&r))
      reset(*gpu);
  const float back = static_cast<float>(count - 1 - index);
  set_offsets(kHeroVelocity * -back, settings_.camera_velocity * -back);
  out.inputs = {1.0 + index / 60.0, static_cast<uint64_t>(index), {}};
  if (index + 1 < count) {
    out.rgba = nullptr;
    out.output_id = 0;
  }
  return render(r, gs, out);
}

bool asset_preview_scene::warm_up(wish::imgui_renderer& r, context& gs, int size) {
  const auto idle = [&gs] { return !gs.asset_manager || gs.asset_manager->loading_count() == 0; };
  const bool before = idle();
  if (!render(r, gs, {size, {1.0, 0, {}}, 0, nullptr}))
    return false;
  idle_renders_ = before && idle() ? idle_renders_ + 1 : 0;
  // The first one may have found the images only just loaded, and a dynamic
  // texture (the sight map) has no handle in the frame that makes it.
  return idle_renders_ >= 2;
}

bool asset_preview_scene::took_part() const {
  return is_shader() ? report_.shader_draws > 0 && report_.shader_fallbacks == 0
                     : report_.effects_run == 1 && report_.effects_failed == 0;
}

void asset_preview_scene::reset(deferred_capable_renderer& gpu) {
  reset_post_state(gpu, state_key_);
}

void asset_preview_scene::release(deferred_capable_renderer& gpu) {
  release_post_state(gpu, state_key_);
  idle_renders_ = 0;
}

} // namespace bdg::genie

#endif // WISH_IMGUI_ENABLED
