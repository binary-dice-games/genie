// MIT License © 2026 Binary Dice Games
/// @file video_component.cpp
/// @brief Registers the VideoComponent prototype and implements
///        video_component's cached asset resolution and play/pause/stop.
#include "src/scene/video_component.hpp"
#include "src/scripting/script_attributes.hpp"
#include "src/assets/asset_ref.hpp"
#include "src/editor/editor_icons.hpp"

#include <stdexcept>

namespace bdg::genie {

using namespace bdg::bison;

void video_component::set_video_name(const std::string& name) {
  *ensured_field(*this, video_name_field_, "video_name"_key) = name;
  resolved_video_.reset();
}

video_asset* video_component::resolved_video(asset_manager& manager) {
  if (!resolved_video_) {
    const auto& name = cached_field(*this, video_name_field_, "video_name"_key)->as<std::string>();
    if (name.empty())
      return nullptr;
    try {
      resolved_video_ = std::dynamic_pointer_cast<video_asset>(manager.load(name, "VideoAsset"_key));
    } catch (const std::runtime_error&) {
      return nullptr; // sandbox-escaping path
    }
  }
  return resolved_video_.get();
}

void video_component::set_play_state(key_t state) {
  *ensured_field(*this, play_state_field_, "play_state"_key) = state;
}

void video_component::play() {
  set_play_state("playing"_key);
  *ensured_field(*this, play_request_id_field_, "play_request_id"_key) = play_request_id() + 1;
}

void video_component::pause() {
  set_play_state("paused"_key);
}

void video_component::stop() {
  set_play_state("stopped"_key);
}

void register_video_component() {
  auto proto = dynamic_ptr{"VideoComponent"_rkey, {}};
  (*proto)[dynamic::CLASS].addAttribute(attr<ScriptAlias>("video"));
  proto->addField(
      "video_name"_rkey,
      field{
          std::string{""},
          attr<DisplayName>("Video"),
          attr<Description>("Lookup name of the video_asset this component plays."),
          attr<Category>("Content"), attr<Order>(0),
          attr<Hidden>(), // assigned through the Inspector's drop slot
          attr<AssetRef>("VideoAsset", "set_video_name")});
  proto->addField(
      "loop"_rkey,
      field{
          false,
          attr<DisplayName>("Loop"),
          attr<Description>("Whether playback repeats when it reaches the end. When false, the "
                            "last decoded frame is held and playback stops."),
          attr<Category>("Playback"), attr<Order>(2)});
  proto->addField(
      "autoplay"_rkey,
      field{
          false,
          attr<DisplayName>("Autoplay"),
          attr<Description>("Start playing the first tick this component is discovered, with no "
                            "explicit play() call."),
          attr<Category>("Playback"), attr<Order>(3)});
  proto->addField(
      "volume"_rkey,
      field{
          float{1.0f},
          attr<DisplayName>("Volume"),
          attr<Description>("Audio track volume multiplier."),
          attr<Category>("Audio"), attr<Order>(4)});
  proto->addField(
      "muted"_rkey,
      field{
          false,
          attr<DisplayName>("Muted"),
          attr<Description>("Suppress the audio track entirely; the video still decodes and "
                            "renders normally."),
          attr<Category>("Audio"), attr<Order>(5)});
  proto->addField(
      "attenuation_model"_rkey,
      field{
          "Inverse"_key,
          attr<DisplayName>("Attenuation Model"),
          attr<Description>("One of \"None\", \"Inverse\", \"Linear\", \"Exponential\" -- how the "
                            "audio track's volume falls off with distance from the listener."),
          attr<Enum>(Enum::table{{"None", 0}, {"Inverse", 1}, {"Linear", 2}, {"Exponential", 3}}),
          attr<Category>("Spatialization"), attr<Order>(6)});
  proto->addField(
      "min_distance"_rkey,
      field{
          float{1.0f},
          attr<DisplayName>("Min Distance"),
          attr<Description>("Distance at which attenuation begins."),
          attr<Category>("Spatialization"), attr<Order>(7)});
  proto->addField(
      "max_distance"_rkey,
      field{
          float{1000.0f},
          attr<DisplayName>("Max Distance"),
          attr<Description>("Distance beyond which volume no longer attenuates further."),
          attr<Category>("Spatialization"), attr<Order>(8)});
  proto->addField(
      "channel_layout"_rkey,
      field{
          "None"_key,
          attr<DisplayName>("Channel Layout"),
          attr<Description>("How the decoded frame is split into a grid of cells feeding the "
                            "sprite surface's albedo/alpha/normal channels: \"None\" (1x1, "
                            "opaque color only), \"SideBySideRightIsMask\" (1x2, left color/right "
                            "alpha mask), \"StackedBottomIsMask\" (1x2, top color/bottom alpha "
                            "mask), or \"Grid2x2\" (2x2: top-left color, top-right alpha mask, "
                            "bottom-left normal map, bottom-right unused). Most video codecs carry "
                            "none of these channels natively, so this packed convention is how "
                            "they're authored for video."),
          attr<Enum>(Enum::table{{"None", 0}, {"SideBySideRightIsMask", 1}, {"StackedBottomIsMask", 2}, {"Grid2x2", 3}}),
          attr<Category>("Content"), attr<Order>(1)});
  proto->addField(
      "play_state"_rkey,
      field{
          "stopped"_key,
          attr<DisplayName>("Play State"),
          attr<Description>("One of \"stopped\"/\"playing\"/\"paused\". Written by play()/pause()/"
                            "stop(), or by video_manager when a non-looping video finishes."),
          attr<Enum>(Enum::table{{"stopped", 0}, {"playing", 1}, {"paused", 2}}),
          attr<Category>("Behavior"), attr<Order>(9)});
  proto->addField(
      "play_request_id"_rkey,
      field{
          std::int32_t{0},
          attr<DisplayName>("Play Request ID"),
          attr<Description>("Bumped by every play() call -- lets video_manager distinguish a "
                            "restart of an already-playing video from leaving it alone."),
          attr<Category>("Behavior"), attr<Order>(10)});
  proto->addMethod(
      "set_video_name"_rkey,
      method{
          [](dynamic& self, const dynamic& p) -> dynamic {
            static_cast<video_component&>(self).set_video_name(p.as<std::string>("name"_key));
            return dynamic{};
          },
          attr<DisplayName>("set_video_name"),
          attr<Description>("Set the video lookup name and invalidate the cached resolved video. "
                            "Params: \"name\" (string).")});
  proto->addMethod(
      "play"_rkey,
      method{
          [](dynamic& self, const dynamic&) -> dynamic {
            static_cast<video_component&>(self).play();
            return dynamic{};
          },
          attr<DisplayName>("play"),
          attr<Description>("Start (or restart) playback.")});
  proto->addMethod(
      "pause"_rkey,
      method{
          [](dynamic& self, const dynamic&) -> dynamic {
            static_cast<video_component&>(self).pause();
            return dynamic{};
          },
          attr<DisplayName>("pause"),
          attr<Description>("Pause playback in place.")});
  proto->addMethod(
      "stop"_rkey,
      method{
          [](dynamic& self, const dynamic&) -> dynamic {
            static_cast<video_component&>(self).stop();
            return dynamic{};
          },
          attr<DisplayName>("stop"),
          attr<Description>("Stop playback.")});
  (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("Video Component"));
  (*proto)[dynamic::CLASS].addAttribute(attr<Category>("Rendering"));
  (*proto)[dynamic::CLASS].addAttribute(attr<EditorIcon>(genie_icon("video"), 70));
  (*proto)[dynamic::CLASS].addAttribute(
      attr<Description>("Decodes a video_asset frame-by-frame onto the owning object's mesh, "
                        "with its audio track played spatialized at the object's world position."));
  dynamic::addClass(
      "genie"_key,
      std::move(proto),
      "Component"_key,
      dynamic::make_factory<video_component>("genie"_key, "VideoComponent"_key));
}

} // namespace bdg::genie
