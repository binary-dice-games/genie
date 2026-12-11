// MIT License © 2026 Binary Dice Games
/// @file mesh_component.cpp
/// @brief Registers the MeshComponent prototype in the "genie" bison
///        namespace.
#include "src/scene/mesh_component.hpp"
#include "src/animation/animatable.hpp"
#include "src/assets/asset_manager.hpp"
#include "src/assets/asset_ref.hpp"
#include "src/assets/atlas_asset.hpp"
#include "src/assets/shader_asset.hpp"
#include "src/assets/shader_bindings.hpp"
#include "src/net/net_attributes.hpp"
#include "src/scripting/script_attributes.hpp"
#include "src/editor/editor_icons.hpp"
#include "src/math/field_vector_view.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/object.hpp"

#include <algorithm>
#include <stdexcept>
#include <vector>

namespace bdg::genie {

using namespace bdg::bison;

int mesh_component::cell_count() const {
  return static_cast<int>(grid_cols()) * static_cast<int>(grid_rows());
}

rect mesh_component::local_cell_rect(int cell_index) const {
  int32_t cols = grid_cols();
  int32_t rows = grid_rows();
  float w = width();
  float h = height();

  int col = cell_index % cols;
  int row = cell_index / cols;
  float cell_w = w / static_cast<float>(cols);
  float cell_h = h / static_cast<float>(rows);

  vec2 p = pivot();
  vec2 origin{-w * p.x + static_cast<float>(col) * cell_w, -h * p.y + static_cast<float>(row) * cell_h};
  return rect{origin, {origin.x + cell_w, origin.y + cell_h}};
}

float mesh_component::shadow_card_height() const {
  if (shadow_surface_flat())
    return 0.0f;
  const float explicit_height =
      cached_field_or<float>(*this, shadow_height_field_, bison::key_t{"shadow_height"}, 0.0f);
  if (explicit_height > 0.0f)
    return explicit_height;
  return std::max(0.0f, height() * pivot().y);
}

vec2 mesh_component::field_pivot() const {
  return read_vec2_or(cached_field(*this, pivot_field_, "pivot"_key), {0.5f, 0.5f});
}

vec2 mesh_component::pivot() const {
  if (image_pivot_ && uses_image_pivot())
    return *image_pivot_;
  return field_pivot();
}

void mesh_component::set_image_pivot(vec2 image_pivot) {
  const vec2 before = pivot();
  image_pivot_ = image_pivot;
  const vec2 after = pivot();
  if (before.x != after.x || before.y != after.y)
    mark_owner_dirty();
}

void mesh_component::mark_owner_dirty() const {
  auto owner_ud = std::dynamic_pointer_cast<component_owner>(getUserdata());
  if (!owner_ud || !owner_ud->owner)
    return;
  object& obj = *owner_ud->owner;
  auto parent_ud = std::dynamic_pointer_cast<object_parent>(obj.getUserdata());
  if (parent_ud && parent_ud->owning_layer)
    parent_ud->owning_layer->mark_dirty(obj);
}

color4 mesh_component::color() const {
  field* f = cached_field(*this, color_field_, "color"_key);
  return f ? static_cast<color4>(color4_field_view(*f)) : color4{1.0f, 1.0f, 1.0f, 1.0f};
}

// ── Surface ─────────────────────────────────────────────────────────────────

std::string mesh_component::image() const {
  field* f = cached_field(*this, image_field_, "image"_key);
  return f && f->is<std::string>() ? f->as<std::string>() : std::string{};
}

void mesh_component::set_image(const std::string& reference) {
  const std::string before = current_image();
  *ensured_field(*this, image_field_, "image"_key) = reference;
  if (current_image() != before)
    mark_owner_dirty();
}

std::string mesh_component::current_image() const {
  if (frame_image_)
    return *frame_image_;
  std::string base = image();
  if (localized_image_ && base == localized_from_)
    return *localized_image_;
  return base;
}

void mesh_component::set_localized_image(std::optional<std::string> reference) {
  const std::string base = image();
  if (localized_image_ == reference && (!reference || localized_from_ == base))
    return;
  const std::string before = current_image();
  localized_image_ = std::move(reference);
  localized_from_ = localized_image_ ? base : std::string{};
  if (current_image() != before)
    mark_owner_dirty();
}

std::optional<std::string> mesh_component::localized_image() const {
  if (localized_image_ && image() == localized_from_)
    return localized_image_;
  return std::nullopt;
}

void mesh_component::set_frame_image(const std::string& reference) {
  if (frame_image_ && *frame_image_ == reference)
    return;
  frame_image_ = reference;
  mark_owner_dirty();
}

void mesh_component::clear_frame_image() {
  if (!frame_image_)
    return;
  frame_image_.reset();
  mark_owner_dirty();
}

float mesh_component::emissive() const {
  return std::clamp(cached_field_or<float>(*this, emissive_field_, "emissive"_key, 0.0f), 0.0f, 1.0f);
}

std::string mesh_component::shader_name() const {
  field* f = cached_field(*this, shader_name_field_, "shader_name"_key);
  return f && f->is<std::string>() ? f->as<std::string>() : std::string{};
}

void mesh_component::set_shader_name(const std::string& name) {
  *ensured_field(*this, shader_name_field_, "shader_name"_key) = name;
}

atlas_asset* mesh_component::resolved_atlas(asset_manager& manager) {
  auto split = split_atlas_reference(current_image());
  if (!split) {
    resolved_atlas_.reset();
    resolved_atlas_path_.clear();
    return nullptr;
  }
  if (resolved_atlas_ && resolved_atlas_path_ == split->first)
    return resolved_atlas_.get();
  try {
    resolved_atlas_ = std::dynamic_pointer_cast<atlas_asset>(manager.load(split->first, "AtlasAsset"_key));
  } catch (const std::runtime_error&) {
    resolved_atlas_.reset(); // empty or sandbox-escaping path
  }
  resolved_atlas_path_ = resolved_atlas_ ? split->first : std::string{};
  return resolved_atlas_.get();
}

std::string mesh_component::current_image_name() const {
  auto split = split_atlas_reference(current_image());
  return split ? split->second : std::string{};
}

std::string mesh_component::current_atlas_path() const {
  auto split = split_atlas_reference(current_image());
  return split ? split->first : std::string{};
}

shader_asset* mesh_component::resolved_shader(asset_manager& manager) {
  const std::string name = shader_name();
  if (name.empty()) {
    resolved_shader_.reset();
    resolved_shader_name_.clear();
  } else if (!resolved_shader_ || resolved_shader_name_ != name) {
    resolved_shader_ = std::dynamic_pointer_cast<shader_asset>(manager.find(name, "ShaderAsset"_key));
    resolved_shader_name_ = resolved_shader_ ? name : std::string{};
  }
  shader_asset* shader = resolved_shader_.get();
  // Rebuild only against a fully loaded shader, so saved parameter values
  // are never dropped while the shader is still loading; with no shader,
  // only clear what an earlier shader built.
  const key_t state = shader ? shader->state() : key_t{0U};
  const bool loaded = shader && state.id == "loaded"_key.id;
  if (loaded ? shader != last_bound_shader_ : (name.empty() && last_bound_shader_)) {
    rebuild_shader_bindings(*this, loaded ? shader : nullptr);
    last_bound_shader_ = loaded ? shader : nullptr;
  }
  return shader;
}

void register_mesh_component() {
  auto proto = dynamic_ptr{"MeshComponent"_rkey, {}};
  (*proto)[dynamic::CLASS].addAttribute(attr<ScriptAlias>("mesh"));
  proto->addField(
      "grid_cols"_rkey,
      field{
          int32_t{1},
          attr<DisplayName>("Grid Columns"),
          attr<Description>("Number of quad columns; >1 produces a grid instead of a single quad."),
          attr<Category>("Geometry"),
          attr<Order>(2)});
  proto->addField(
      "grid_rows"_rkey,
      field{
          int32_t{1},
          attr<DisplayName>("Grid Rows"),
          attr<Description>("Number of quad rows; >1 produces a grid instead of a single quad."),
          attr<Category>("Geometry"),
          attr<Order>(3)});
  proto->addField(
      "width"_rkey,
      field{
          float{0.0f},
          attr<DisplayName>("Width"),
          attr<Description>("World-space width of the full mesh."),
          attr<Range>(0.0, 100000.0),
          attr<Step>(1.0),
          attr<Category>("Geometry"),
          attr<Order>(0)});
  proto->addField(
      "height"_rkey,
      field{
          float{0.0f},
          attr<DisplayName>("Height"),
          attr<Description>("World-space height of the full mesh."),
          attr<Range>(0.0, 100000.0),
          attr<Step>(1.0),
          attr<Category>("Geometry"),
          attr<Order>(1)});
  proto->addField(
      "pivot"_rkey,
      field{
          std::vector<float>{0.5f, 0.5f},
          attr<DisplayName>("Pivot"),
          attr<Description>("Normalized point of the mesh placed at the object origin: (0, 0) is the "
                            "top-left corner, (1, 1) the bottom-right, (0.5, 0.5) the centre. Used when "
                            "\"pivot_source\" is \"Mesh\", and as the fallback for \"Image\"."),
          attr<Category>("Geometry"),
          attr<Order>(4)});
  proto->addField(
      "pivot_source"_rkey,
      field{
          "Mesh"_rkey,
          attr<DisplayName>("Pivot Source"),
          attr<Description>("\"Mesh\": use \"pivot\". \"Image\": use the pivot of the atlas image the "
                            "object currently shows (set in the atlas .meta), falling back to \"pivot\"."),
          attr<Enum>(Enum::table{{"Mesh", 0}, {"Image", 1}}),
          attr<Category>("Geometry"),
          attr<Order>(5)});
  proto->addField(
      "color"_rkey,
      field{std::vector<float>{1.0f, 1.0f, 1.0f, 1.0f}, attr<DisplayName>("Color"),
          attr<Description>("Tint (and opacity) multiplied over the sprite's image."),
          attr<Category>("Surface"), attr<Order>(1), attr<Replicated>(), attr<ColorField>()});
  proto->addField(
      "cast_shadows"_rkey,
      field{
          false,
          attr<DisplayName>("Cast Shadows"),
          attr<Description>("The object throws a shadow (its image's silhouette) from every light that has "
                            "\"Cast Shadows\" on. It stands on the floor at its pivot."),
          attr<Category>("Shadows"),
          attr<Order>(0)});
  proto->addField(
      "receive_shadows"_rkey,
      field{
          true,
          attr<DisplayName>("Receive Shadows"),
          attr<Description>("Shadows falling on this object darken it."),
          attr<Category>("Shadows"),
          attr<Order>(1)});
  proto->addField(
      "shadow_surface"_rkey,
      field{
          "Upright"_rkey,
          attr<DisplayName>("Shadow Surface"),
          attr<Description>("\"Upright\": a standing card (tree, character, wall); shadows climb it. "
                            "\"Flat\": a decal on the floor (rug, puddle); it never casts."),
          attr<Enum>(Enum::table{{"Upright", 0}, {"Flat", 1}}),
          attr<Category>("Shadows"),
          attr<Order>(2)});
  (void)"Flat"_rkey;
  proto->addField(
      "shadow_height"_rkey,
      field{
          float{0.0f},
          attr<DisplayName>("Shadow Height"),
          attr<Description>("Height of the object's card in world units, which sets its shadow's length. "
                            "0 uses the mesh height above the pivot."),
          attr<Range>(0.0, 100000.0),
          attr<Step>(1.0),
          attr<Category>("Shadows"),
          attr<Order>(3)});
  // Surface (spec/42_sprite_surface/DESIGN.md section 3.1).
  proto->addField(
      "image"_rkey,
      field{
          std::string{""},
          attr<Replicated>(),
          attr<DisplayName>("Image"),
          attr<Description>("\"<atlas path>#<image name>\" reference to the atlas image this mesh shows "
                            "(its albedo, and its normal map when the atlas has one). An animated mesh "
                            "shows its current frame instead while it plays."),
          attr<Category>("Surface"),
          attr<Order>(0),
          // Assigned through the Inspector's drop slot, not a free-text row.
          attr<Hidden>(),
          attr<AssetRef>("AtlasImage", "set_image"),
          attr<ScriptSetter>("set_image")});
  proto->addField(
      "emissive"_rkey,
      field{
          float{0.0f},
          attr<DisplayName>("Emissive"),
          attr<Description>("0 = lit by the scene's lights, 1 = drawn at full albedo regardless of lighting "
                            "(HUD, flames, glowing crystals); values between blend the two."),
          attr<Range>(0.0, 1.0),
          attr<Category>("Surface"),
          attr<Order>(2)});
  proto->addField(
      "shader_name"_rkey,
      field{
          std::string{""},
          attr<DisplayName>("Shader"),
          attr<Description>("Lookup name of an optional shader_asset replacing the geometry pass's fragment "
                            "stage for this sprite. Empty means the built-in shader."),
          attr<Category>("Surface"),
          attr<Order>(3),
          attr<Hidden>(),
          attr<AssetRef>("ShaderAsset", "set_shader_name"),
          attr<ScriptSetter>("set_shader_name")});
  proto->addField(
      "shader_params"_rkey,
      field{
          dynamic_ptr{},
          attr<DisplayName>("Shader Parameters"),
          attr<Description>("One value per parameter the shader declares for authoring, rebuilt when the "
                            "shader changes (same-named values carry over)."),
          attr<Category>("Surface"),
          attr<Hidden>(), // the Inspector draws one row per parameter
          attr<NotAnimatable>()});
  proto->addField(
      "shader_textures"_rkey,
      field{
          dynamic_ptr{},
          attr<DisplayName>("Shader Textures"),
          attr<Description>("One texture path per extra texture the shader declares; empty binds white."),
          attr<Category>("Surface"),
          attr<Hidden>(),
          attr<NotAnimatable>()});
  proto->addMethod(
      "set_image"_rkey,
      method{
          [](dynamic& self, const dynamic& p) -> dynamic {
            static_cast<mesh_component&>(self).set_image(p.as<std::string>("name"_key));
            return dynamic{};
          },
          attr<DisplayName>("set_image"),
          attr<ScriptArgs>(std::vector<std::string>{"name"}),
          attr<Description>("Set \"image\" (\"<atlas path>#<image name>\"). Params: \"name\" (string).")});
  proto->addMethod(
      "set_shader_name"_rkey,
      method{
          [](dynamic& self, const dynamic& p) -> dynamic {
            static_cast<mesh_component&>(self).set_shader_name(p.as<std::string>("name"_key));
            return dynamic{};
          },
          attr<DisplayName>("set_shader_name"),
          attr<ScriptArgs>(std::vector<std::string>{"name"}),
          attr<Description>("Set \"shader_name\"; parameter and texture slots follow the new shader. "
                            "Params: \"name\" (string).")});
  proto->addMethod(
      "current_image"_rkey,
      method{
          [](dynamic& self, const dynamic&) -> dynamic {
            dynamic result;
            result["image"_key] = static_cast<mesh_component&>(self).current_image();
            return result;
          },
          attr<DisplayName>("current_image"),
          attr<Description>("The image shown now: the playing animation frame, else \"image\". "
                            "Returns {\"image\": string}.")});
  (void)"Image"_rkey; // register the name for the Inspector and saved scenes
  // Post-processing mask (spec/34_post_processing/DESIGN.md section 3.5).
  proto->addField(
      "post_mask"_rkey,
      field{std::vector<float>{0.0f, 0.0f, 0.0f}, attr<DisplayName>("Post Mask"),
          attr<Description>("Channels this mesh writes into the post-processing mask input "
                            "(e.g. red = outline, green = heat haze). Black = none."),
          attr<Category>("Rendering"), attr<ColorField>()});
  (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("Mesh Component"));
  (*proto)[dynamic::CLASS].addAttribute(attr<Category>("Rendering"));
  (*proto)[dynamic::CLASS].addAttribute(attr<EditorIcon>(genie_icon("sprite"), 10));
  (*proto)[dynamic::CLASS].addAttribute(attr<Description>("World-space quad (or grid of quads) geometry."));
  dynamic::addClass(
      "genie"_key,
      std::move(proto),
      "Component"_key,
      dynamic::make_factory<mesh_component>("genie"_key, "MeshComponent"_key));
}

} // namespace bdg::genie
