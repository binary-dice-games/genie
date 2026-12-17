// MIT License © 2026 Binary Dice Games
/// @file image_pivot_sync.cpp
#include "src/imgui/image_pivot_sync.hpp"

#include "src/assets/asset_manager.hpp"
#include "src/assets/atlas_asset.hpp"
#include "src/scene/animated_sprite_component.hpp"
#include "src/scene/sprite_component.hpp"
#include "src/scene/object.hpp"
#include "src/scene/occluder_component.hpp"
#include "src/scene/scene.hpp"

#include <array>
#include <optional>
#include <string>

namespace bdg::genie {

using namespace bdg::bison;

namespace {

/// @brief The image an animated sprite shows before its first tick (edit
///        mode, a freshly loaded scene): the first frame of the selected
///        `"animation"`, else the base name if it is itself an image.
std::optional<atlas_image_entry> first_frame(animated_sprite_component& anim, asset_manager& am) {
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
  return *entry;
}

/// @brief The pivot of the atlas image a mesh shows itself
///        (spec/42_sprite_surface: `sprite_component::current_image()`).
std::optional<vec2> mesh_pivot(sprite_component& mesh, asset_manager& am) {
  atlas_asset* atlas = mesh.resolved_atlas(am);
  if (!atlas)
    return std::nullopt;
  auto entry = atlas->find_image(mesh.current_image_name());
  if (!entry)
    return std::nullopt;
  return entry->pivot;
}

} // namespace

void sync_image_pivots(scene& sc, asset_manager& am) {
  sc.for_each_component<sprite_component>("SpriteComponent"_key, [&](layer&, object& obj, sprite_component& mesh) {
    // The shown image's light occluder polygon (spec/50_light_occlusion
    // DESIGN 3.2.1) for the sibling OccluderComponent's Image source.
    if (auto* occluder = dynamic_cast<occluder_component*>(obj.find_component("OccluderComponent"_key))) {
      auto* shown_anim = dynamic_cast<animated_sprite_component*>(obj.find_component("AnimatedSpriteComponent"_key));
      std::optional<atlas_image_entry> entry;
      if (shown_anim && !mesh.frame_image())
        entry = first_frame(*shown_anim, am);
      if (!entry)
        if (atlas_asset* atlas = mesh.resolved_atlas(am))
          if (auto found = atlas->find_image(mesh.current_image_name()))
            entry = *found;
      occluder->set_image_occluder(entry ? entry->occluder : std::nullopt, entry ? entry->pixel_size : vec2{});
    }
    // The shown image's size and border: for meshes sized by their image and
    // for sliced/tiled/filled ones (spec/44_game_ui section 9.1).
    auto* anim = dynamic_cast<animated_sprite_component*>(obj.find_component("AnimatedSpriteComponent"_key));
    if (mesh.uses_pieces() || mesh.sizes_from_image()) {
      vec2 size{0.0f, 0.0f};
      std::array<float, 4> border{};
      std::optional<atlas_image_entry> entry;
      if (anim && !mesh.frame_image())
        entry = first_frame(*anim, am);
      if (!entry)
        if (atlas_asset* atlas = mesh.resolved_atlas(am))
          if (auto found = atlas->find_image(mesh.current_image_name()))
            entry = *found;
      if (entry) {
        size = entry->pixel_size;
        border = entry->border;
      }
      mesh.set_image_metrics(size, border);
    }
    mesh.refresh_pieces();
    if (!mesh.uses_image_pivot())
      return;
    std::optional<vec2> pivot;
    if (anim && !mesh.frame_image()) {
      if (auto first = first_frame(*anim, am))
        pivot = first->pivot;
    }
    else if (!mesh.current_image().empty())
      pivot = mesh_pivot(mesh, am);
    if (pivot)
      mesh.set_image_pivot(*pivot);
  });
}

} // namespace bdg::genie
