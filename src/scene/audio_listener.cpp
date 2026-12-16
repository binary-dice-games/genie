// MIT License © 2026 Binary Dice Games
/// @file audio_listener.cpp
/// @brief Registers the AudioListenerComponent prototype in the "genie"
///        bison namespace.
#include "src/scene/audio_listener.hpp"
#include "src/scripting/script_attributes.hpp"
#include "src/editor/editor_icons.hpp"

namespace bdg::genie {

using namespace bdg::bison;

void register_audio_listener() {
  auto proto = dynamic_ptr{"AudioListenerComponent"_rkey, {}};
  (*proto)[dynamic::CLASS].addAttribute(attr<ScriptAlias>("listener"));
  proto->addField(
      "master_volume"_rkey,
      field{
          float{1.0f},
          attr<DisplayName>("Master Volume"),
          attr<Description>("Scales every audio_source-driven sound at once (the spatial mix bus), "
                            "independent of the music/crossfade bus."),
          attr<Category>("Playback"), attr<Order>(0)});
  (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("Audio Listener Component"));
  (*proto)[dynamic::CLASS].addAttribute(attr<Category>("Audio"));
  (*proto)[dynamic::CLASS].addAttribute(attr<EditorIcon>(genie_icon("listener"), 30));
  (*proto)[dynamic::CLASS].addAttribute(attr<ViewportIcon>("Audio"));
  (*proto)[dynamic::CLASS].addAttribute(
      attr<Description>("Identifies the owning object as the scene's spatial-audio listener."));
  dynamic::addClass(
      "genie"_key,
      std::move(proto),
      "Component"_key,
      dynamic::make_factory<audio_listener>("genie"_key, "AudioListenerComponent"_key));
}

} // namespace bdg::genie
