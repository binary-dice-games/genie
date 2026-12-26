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
#include "src/scene/shown_image.hpp"

#include <array>
#include <optional>

namespace bdg::genie {

using namespace bdg::bison;

void sync_image_pivots(scene& sc, asset_manager& am) {
  sc.for_each_component<sprite_component>("SpriteComponent"_key, [&](layer&, object& obj, sprite_component& mesh) {
    auto* anim = dynamic_cast<animated_sprite_component*>(obj.find_component("AnimatedSpriteComponent"_key));
    std::optional<atlas_image_entry> base; // of an animated sprite with nothing to play
    if (anim && (!mesh.frame_image_set() || mesh.shows_animation())) {
      // An animation nothing has played yet (edit mode, a freshly loaded
      // scene) shows its first frame; animation_manager plays on from there.
      const atlas_ref& source = anim->source(am);
      if (source.animated() && source.frame_count() > 0) {
        if (!mesh.shows_animation() || !mesh.source(am).same(source))
          mesh.show_frame(source, 0);
      } else {
        mesh.clear_frame_image();
        if (source.atlas() && mesh.current_image().empty())
          base = source.atlas()->find_image(anim->base_name());
      }
    } else if (!anim && mesh.shows_animation()) {
      mesh.clear_frame_image(); // the animated sprite was removed
    }
    // What the simulation sees; each view chooses its own image from it.
    const shown_sprite_image shown = shown_image(obj, mesh, &am);
    const atlas_image_entry* entry = shown.entry ? shown.entry : base ? &*base : nullptr;
    // The shown image's light occluder polygon (spec/50_light_occlusion
    // DESIGN 3.2.1) for the sibling OccluderComponent's Image source.
    if (auto* occluder = dynamic_cast<occluder_component*>(obj.find_component("OccluderComponent"_key)))
      occluder->set_image_occluder(entry && entry->occluder && shown.mirrored
              ? std::optional{mirrored_shape(*entry->occluder, entry->pixel_size.x)}
              : entry ? entry->occluder : std::nullopt,
          entry ? entry->pixel_size : vec2{});
    // The shown image's size and border: for meshes sized by their image and
    // for sliced/tiled/filled ones (spec/44_game_ui section 9.1).
    if (mesh.uses_pieces() || mesh.sizes_from_image())
      mesh.set_image_metrics(entry ? entry->pixel_size : vec2{}, entry ? entry->border : std::array<float, 4>{});
    mesh.refresh_pieces();
    if (entry && mesh.uses_image_pivot())
      mesh.set_image_pivot(shown.set ? shown.pivot : entry->pivot);
    mesh.set_view_bounds(shown_bounds(mesh));
  });
}

} // namespace bdg::genie
