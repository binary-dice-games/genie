// MIT License © 2026 Binary Dice Games
/// @file animation_component.cpp
#include "src/scene/animation_component.hpp"

#include "src/animation/animatable.hpp"
#include "src/assets/asset_ref.hpp"
#include "src/editor/editor_icons.hpp"
#include "src/scripting/script_attributes.hpp"

namespace bdg::genie {

using namespace bdg::bison;

void animation_component::play(const std::string& name, float fade, std::optional<bool> loop) {
  requests_.push_back({animation_request::kind_t::play, name, fade, loop, false});
  status_ = {true, name, 0.0f};
}

void animation_component::pause() {
  requests_.push_back({animation_request::kind_t::pause, {}, -1.0f, std::nullopt, false});
  status_.playing = false;
}

void animation_component::resume() {
  requests_.push_back({animation_request::kind_t::resume, {}, -1.0f, std::nullopt, false});
  status_.playing = !status_.current.empty();
}

void animation_component::stop(bool restore) {
  requests_.push_back({animation_request::kind_t::stop, {}, -1.0f, std::nullopt, restore});
  status_ = {};
}

void animation_component::seek(float seconds) {
  requests_.push_back({animation_request::kind_t::seek, {}, seconds, std::nullopt, false});
  status_.time = seconds;
}

namespace {

animation_component& self_of(dynamic& self) {
  return static_cast<animation_component&>(self);
}

template <typename T>
dynamic value_result(T value) {
  dynamic result;
  result["value"_key] = std::move(value);
  return result;
}

} // namespace

void register_animation_component() {
  auto proto = dynamic_ptr{"AnimationComponent"_rkey, {}};
  (*proto)[dynamic::CLASS].addAttribute(attr<ScriptAlias>("animation"));
  (*proto)[dynamic::CLASS].addAttribute(attr<NotAnimatable>());
  proto->addField(
      "asset"_rkey,
      field{std::string{}, attr<DisplayName>("Animations"), attr<Description>("The .anim asset to play from."),
          attr<Category>("Animation"), attr<Hidden>(), attr<AssetRef>("AnimationAsset"), attr<Order>(0)});
  proto->addField(
      "animation"_rkey,
      field{std::string{}, attr<DisplayName>("Animation"), attr<Description>("The animation to autoplay."),
          attr<Category>("Animation"), attr<Hidden>(), attr<Order>(1)});
  proto->addField(
      "autoplay"_rkey,
      field{true, attr<DisplayName>("Autoplay"),
          attr<Description>("Play \"animation\" when the simulation starts or the object spawns."),
          attr<Category>("Animation"), attr<Order>(2)});
  proto->addField(
      "speed"_rkey,
      field{float{1.0f}, attr<DisplayName>("Speed"), attr<Description>("Time multiplier; negative plays backwards."),
          attr<Category>("Animation"), attr<Step>(0.1), attr<Order>(3)});
  proto->addField(
      "blend_time"_rkey,
      field{float{0.0f}, attr<DisplayName>("Blend Time"), attr<Description>("Default cross-fade, in seconds."),
          attr<Category>("Animation"), attr<Range>(0.0, 60.0), attr<Step>(0.05), attr<Order>(4)});

  auto method_of = [&](key_t key, const char* name, std::vector<std::string> args, const char* help, auto&& fn) {
    proto->addMethod(key, method{fn, attr<DisplayName>(name), attr<ScriptArgs>(std::move(args)),
                              attr<Description>(help)});
  };
  method_of("play"_rkey, "play", {"name:str", "fade:float", "loop:bool"},
      "Play an animation from its first frame. Params: \"name\", \"fade\" (seconds, optional), \"loop\" "
      "(optional).",
      [](dynamic& self, const dynamic& p) -> dynamic {
        std::optional<bool> loop;
        if (p.findField("loop"_key))
          loop = p.get_as<bool>("loop"_key, true);
        self_of(self).play(p.get_as<std::string>("name"_key, std::string{}), p.get_as<float>("fade"_key, -1.0f), loop);
        return dynamic{};
      });
  method_of("pause"_rkey, "pause", {}, "Freeze playback.", [](dynamic& self, const dynamic&) -> dynamic {
    self_of(self).pause();
    return dynamic{};
  });
  method_of("resume"_rkey, "resume", {}, "Continue paused playback.", [](dynamic& self, const dynamic&) -> dynamic {
    self_of(self).resume();
    return dynamic{};
  });
  method_of("stop"_rkey, "stop", {"restore:bool"}, "End playback. Params: \"restore\" (optional).",
      [](dynamic& self, const dynamic& p) -> dynamic {
        self_of(self).stop(p.get_as<bool>("restore"_key, false));
        return dynamic{};
      });
  method_of("seek"_rkey, "seek", {"seconds:float"}, "Jump within the current animation. Params: \"seconds\".",
      [](dynamic& self, const dynamic& p) -> dynamic {
        self_of(self).seek(p.get_as<float>("seconds"_key, 0.0f));
        return dynamic{};
      });
  method_of("is_playing"_rkey, "is_playing", {}, "Returns \"value\" (bool).",
      [](dynamic& self, const dynamic&) -> dynamic { return value_result(self_of(self).is_playing()); });
  method_of("current"_rkey, "current", {}, "Name of the current animation, as \"value\".",
      [](dynamic& self, const dynamic&) -> dynamic { return value_result(self_of(self).current()); });
  method_of("time"_rkey, "time", {}, "Seconds into the current animation, as \"value\".",
      [](dynamic& self, const dynamic&) -> dynamic { return value_result(self_of(self).time()); });

  (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("Animation Component"));
  (*proto)[dynamic::CLASS].addAttribute(attr<Category>("Animation"));
  (*proto)[dynamic::CLASS].addAttribute(attr<EditorIcon>(genie_icon("sprite"), 1));
  (*proto)[dynamic::CLASS].addAttribute(
      attr<Description>("Plays an AnimationAsset on this object and its descendants."));
  dynamic::addClass(
      "genie"_key,
      std::move(proto),
      "Component"_key,
      dynamic::make_factory<animation_component>("genie"_key, "AnimationComponent"_key));
}

} // namespace bdg::genie
