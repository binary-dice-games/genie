// MIT License © 2026 Binary Dice Games
/// @file mesh_component.cpp
/// @brief Registers the MeshComponent prototype in the "genie" bison
///        namespace.
#include "src/scene/mesh_component.hpp"
#include "src/scripting/script_attributes.hpp"
#include "src/editor/editor_icons.hpp"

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

  vec2 origin{-w * 0.5f + static_cast<float>(col) * cell_w, -h * 0.5f + static_cast<float>(row) * cell_h};
  return rect{origin, {origin.x + cell_w, origin.y + cell_h}};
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
