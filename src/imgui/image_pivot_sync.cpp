// MIT License © 2026 Binary Dice Games
/// @file image_pivot_sync.cpp
#include "src/imgui/image_pivot_sync.hpp"

#include "src/assets/asset_manager.hpp"
#include "src/assets/atlas_asset.hpp"
#include "src/assets/material_asset.hpp"
#include "src/scene/animated_mesh_component.hpp"
#include "src/scene/material_component.hpp"
#include "src/scene/mesh_component.hpp"
#include "src/scene/object.hpp"
#include "src/scene/scene.hpp"

#include <optional>
#include <string>

namespace bdg::genie {

using namespace bdg::bison;

namespace {

/// @brief The pivot an animated mesh shows before its first tick (edit
///        mode, a freshly loaded scene): the first frame of the selected
///        `"animation"`, else the base name if it is itself an image.
std::optional<vec2> first_frame_pivot(animated_mesh_component& anim, asset_manager& am) {
  atlas_asset* atlas = anim.resolved_atlas(am);
  if (!atlas)
    return std::nullopt;
  std::string frame;
  if (!anim.animation().empty()) {
    auto frames = atlas->animation_frame_names(anim.base_name(), anim.animation());
    if (!frames.empty())
      frame = frames.front();
  }
  if (frame.empty())
    frame = anim.base_name();
  auto entry = atlas->find_image(frame);
  if (!entry)
    return std::nullopt;
  return entry->pivot;
}

/// @brief The pivot of the atlas image a mesh shows itself
///        (spec/42_sprite_surface: `mesh_component::current_image()`).
std::optional<vec2> mesh_pivot(mesh_component& mesh, asset_manager& am) {
  atlas_asset* atlas = mesh.resolved_atlas(am);
  if (!atlas)
    return std::nullopt;
  auto entry = atlas->find_image(mesh.current_image_name());
  if (!entry)
    return std::nullopt;
  return entry->pivot;
}

/// @brief The pivot of a material-textured object's image.
std::optional<vec2> material_pivot(material_component& mat_comp, asset_manager& am) {
  material_asset* mat = mat_comp.resolved_material(am);
  if (!mat)
    return std::nullopt;
  atlas_asset* atlas = mat->resolved_atlas(am);
  if (!atlas)
    return std::nullopt;
  auto entry = atlas->find_image(mat->image_name());
  if (!entry)
    return std::nullopt;
  return entry->pivot;
}

} // namespace

void sync_image_pivots(scene& sc, asset_manager& am) {
  sc.for_each_component<mesh_component>("MeshComponent"_key, [&](layer&, object& obj, mesh_component& mesh) {
    if (!mesh.uses_image_pivot())
      return;
    std::optional<vec2> pivot;
    auto* anim = dynamic_cast<animated_mesh_component*>(obj.find_component("AnimatedMeshComponent"_key));
    if (anim && !mesh.frame_image())
      pivot = first_frame_pivot(*anim, am);
    else if (!mesh.current_image().empty())
      pivot = mesh_pivot(mesh, am);
    else if (auto* mat = dynamic_cast<material_component*>(obj.find_component("MaterialComponent"_key)))
      pivot = material_pivot(*mat, am);
    if (pivot)
      mesh.set_image_pivot(*pivot);
  });
}

} // namespace bdg::genie
