// MIT License © 2026 Binary Dice Games
/// @file tile_sprite_component.cpp
/// @brief Registers TileSpriteComponent (spec/56_scene_grid/DESIGN.md 3.5).
#include "src/scene/tile_sprite_component.hpp"

#include "src/editor/editor_icons.hpp"
#include "src/logging/genie_log.hpp"
#include "src/net/net_attributes.hpp"
#include "src/scripting/script_attributes.hpp"

#include <algorithm>

namespace bdg::genie {

using namespace bdg::bison;

void tile_sprite_component::play(const page_ref& page, std::optional<bool> loop) {
  const std::vector<std::string> sets = page_sets();
  if (page && !has_page(*page) && std::find(sets.begin(), sets.end(), *page) == sets.end()) {
    log_warning(kLogScene, "tile sprite: there is no page \"" + *page + "\" to play");
    return;
  }
  if (page)
    set_page(*page);
  if (loop)
    (*this)["loop"_key] = *loop;
  (*this)["playing"_key] = true;
  restart();
}

void tile_sprite_component::pause() {
  (*this)["playing"_key] = false;
}

void tile_sprite_component::resume() {
  (*this)["playing"_key] = true;
}

void tile_sprite_component::stop() {
  (*this)["playing"_key] = false;
  restart();
}

namespace {

tile_sprite_component& self_of(dynamic& self) {
  return static_cast<tile_sprite_component&>(self);
}

} // namespace

void register_tile_sprite_component() {
  auto proto = dynamic_ptr{"TileSpriteComponent"_rkey, {}};
  // A new tile sprite is one card, sorted as one object.
  proto->addField(
      "sort_per_tile"_rkey,
      field{
          false,
          attr<DisplayName>("Sort Per Tile"),
          attr<Description>("Off (the default): the tiles are one card standing on their bottom edge, sorted "
                            "as one object. On: each tile stands on its own row and sorts on its own (walls "
                            "made of tiles)."),
          attr<Category>("Tiles"), attr<Order>(3)});
  proto->addField(
      "speed"_rkey,
      field{
          float{1.0f},
          attr<Replicated>(),
          attr<DisplayName>("Speed"),
          attr<Description>("Playback speed: multiplies the frame rate of every tile. 0 holds the frame."),
          attr<Range>(0.0, 100.0), attr<Step>(0.1),
          attr<Category>("Animation"), attr<Order>(15)});
  proto->addField(
      "iterations"_rkey,
      field{
          int32_t{1},
          attr<Replicated>(),
          attr<DisplayName>("Iterations"),
          attr<Description>("Number of full play-throughs before stopping, when Loop is false. Ignored when "
                            "Loop is true."),
          attr<Category>("Animation"), attr<Order>(16)});
  auto method_of = [&](key_t key, const char* name, std::vector<std::string> args, const char* help, auto&& fn) {
    proto->addMethod(
        key, method{fn, attr<DisplayName>(name), attr<ScriptArgs>(std::move(args)), attr<Description>(help)});
  };
  method_of("play"_rkey, "play", {"page:str", "loop:bool"},
      "Play a page from its first frame. Params: \"page\" (optional, the current one), \"loop\" (optional).",
      [](dynamic& self, const dynamic& p) -> dynamic {
        tilemap_component::page_ref page;
        if (p.findField("page"_key))
          page = p.get_as<std::string>("page"_key, std::string{});
        std::optional<bool> loop;
        if (p.findField("loop"_key))
          loop = p.get_as<bool>("loop"_key, true);
        self_of(self).play(page, loop);
        return {};
      });
  method_of("pause"_rkey, "pause", {}, "Freeze the current frame.", [](dynamic& self, const dynamic&) -> dynamic {
    self_of(self).pause();
    return {};
  });
  method_of("resume"_rkey, "resume", {}, "Continue a paused or stopped page.",
      [](dynamic& self, const dynamic&) -> dynamic {
        self_of(self).resume();
        return {};
      });
  method_of("stop"_rkey, "stop", {}, "Stop on the page's first frame.", [](dynamic& self, const dynamic&) -> dynamic {
    self_of(self).stop();
    return {};
  });
  method_of("is_playing"_rkey, "is_playing", {}, "Returns \"value\" (bool): neither paused, stopped nor finished.",
      [](dynamic& self, const dynamic&) -> dynamic {
        dynamic r;
        r["value"_key] = self_of(self).is_playing();
        return r;
      });
  (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("Tile Sprite Component"));
  (*proto)[dynamic::CLASS].addAttribute(attr<Category>("Rendering"));
  (*proto)[dynamic::CLASS].addAttribute(attr<EditorIcon>(genie_icon("tilemap"), 71));
  (*proto)[dynamic::CLASS].addAttribute(attr<Description>(
      "Upright tile art that moves freely with its object: props, facades, characters and vehicles built "
      "from tileset tiles. Never snapped to the scene grid; its collision tiles move with the object's "
      "rigidbody (spec/56_scene_grid)."));
  register_component_alias("TilemapComponent"_key);
  dynamic::addClass("genie"_key, std::move(proto), "TilemapComponent"_key,
      dynamic::make_factory<tile_sprite_component>("genie"_key, "TileSpriteComponent"_key));
}

} // namespace bdg::genie
