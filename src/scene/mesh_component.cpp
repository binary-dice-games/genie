// MIT License © 2026 Binary Dice Games
/// @file mesh_component.cpp
/// @brief Registers the MeshComponent prototype in the "genie" bison
///        namespace.
#include "src/scene/mesh_component.hpp"
#include "src/scripting/script_attributes.hpp"
#include "src/editor/editor_icons.hpp"
#include "src/math/field_vector_view.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/object.hpp"

#include <algorithm>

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
          attr<Description>("Per-object tint (and opacity), multiplied with the material's."),
          attr<Category>("Rendering"), attr<ColorField>()});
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
