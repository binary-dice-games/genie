// MIT License © 2026 Binary Dice Games
/// @file audio_source.cpp
/// @brief Registers the AudioSourceComponent prototype and implements
///        audio_source's cached asset resolution and play/pause/stop.
#include "src/scene/audio_source.hpp"
#include "src/scripting/script_attributes.hpp"
#include "src/assets/asset_ref.hpp"
#include "src/editor/editor_icons.hpp"

#include <stdexcept>

namespace bdg::genie {

using namespace bdg::bison;

void audio_source::set_sound_name(const std::string& name) {
  *ensured_field(*this, sound_name_field_, "sound_name"_key) = name;
  resolved_sound_.reset();
}

const std::string& audio_source::sound_name() const {
  return cached_field(*this, sound_name_field_, "sound_name"_key)->as<std::string>();
}

sound_asset* audio_source::resolved_sound(asset_manager& manager) {
  const std::string& name = sound_name();
  if (!resolved_sound_ || resolved_name_ != name) {
    resolved_sound_.reset();
    resolved_name_ = name;
    if (name.empty())
      return nullptr;
    try {
      resolved_sound_ = std::dynamic_pointer_cast<sound_asset>(manager.load(name, "SoundAsset"_key));
    } catch (const std::runtime_error&) {
      return nullptr; // sandbox-escaping path
    }
  }
  return resolved_sound_.get();
}

void audio_source::set_play_state(key_t state) {
  *ensured_field(*this, play_state_field_, "play_state"_key) = state;
}

void audio_source::play() {
  set_play_state("playing"_key);
  *ensured_field(*this, play_request_id_field_, "play_request_id"_key) = play_request_id() + 1;
}

void audio_source::pause() {
  set_play_state("paused"_key);
}

void audio_source::stop() {
  set_play_state("stopped"_key);
}

void register_audio_source() {
  auto proto = dynamic_ptr{"AudioSourceComponent"_rkey, {}};
  (*proto)[dynamic::CLASS].addAttribute(attr<ScriptAlias>("audio"));
  proto->addField(
      "sound_name"_rkey,
      field{
          std::string{""},
          attr<DisplayName>("Sound"),
          attr<Description>("Lookup name of the sound_asset this source plays."),
          attr<Category>("Content"), attr<Order>(0),
          attr<Hidden>(), // assigned through the Inspector's drop slot
          attr<AssetRef>("SoundAsset", "set_sound_name")});
  proto->addField(
      "volume"_rkey,
      field{
          float{1.0f},
          attr<DisplayName>("Volume"),
          attr<Description>("Per-source volume multiplier."),
          attr<Category>("Playback"), attr<Order>(2)});
  proto->addField(
      "loop"_rkey,
      field{
          false,
          attr<DisplayName>("Loop"),
          attr<Description>("Whether playback repeats when it reaches the end."),
          attr<Category>("Playback"), attr<Order>(3)});
  proto->addField(
      "autoplay"_rkey,
      field{
          false,
          attr<DisplayName>("Autoplay"),
          attr<Description>("Start playing the first tick this source is discovered, with no "
                            "explicit play() call."),
          attr<Category>("Playback"), attr<Order>(4)});
  proto->addField(
      "attenuation_model"_rkey,
      field{
          "Inverse"_key,
          attr<DisplayName>("Attenuation Model"),
          attr<Description>("One of \"None\", \"Inverse\", \"Linear\", \"Exponential\" -- how "
                            "volume falls off with distance from the listener."),
          attr<Enum>(Enum::table{{"None", 0}, {"Inverse", 1}, {"Linear", 2}, {"Exponential", 3}}),
          attr<Category>("Spatialization"), attr<Order>(5)});
  proto->addField(
      "bus"_rkey,
      field{
          "Sfx"_key,
          attr<DisplayName>("Bus"),
          attr<Description>("Audio bus this sound plays on (\"Sfx\" or \"Music\"); its volume is the "
                            "bus volume (settings audio.sfx_volume / audio.music_volume). Read when the "
                            "sound starts."),
          attr<Enum>(Enum::table{{"Sfx", 0}, {"Music", 1}}),
          attr<Category>("Playback"), attr<Order>(1)});
  proto->addField(
      "min_distance"_rkey,
      field{
          float{1.0f},
          attr<DisplayName>("Min Distance"),
          attr<Description>("Distance at which attenuation begins."),
          attr<Category>("Spatialization"), attr<Order>(6)});
  proto->addField(
      "max_distance"_rkey,
      field{
          float{1000.0f},
          attr<DisplayName>("Max Distance"),
          attr<Description>("Distance beyond which volume no longer attenuates further."),
          attr<Category>("Spatialization"), attr<Order>(7)});
  proto->addField(
      "play_state"_rkey,
      field{
          "stopped"_key,
          attr<DisplayName>("Play State"),
          attr<Description>("One of \"stopped\"/\"playing\"/\"paused\". Written by play()/pause()/"
                            "stop(), or by audio_manager when a non-looping sound finishes."),
          attr<Enum>(Enum::table{{"stopped", 0}, {"playing", 1}, {"paused", 2}}),
          attr<Category>("Behavior"), attr<Order>(8)});
  proto->addField(
      "play_request_id"_rkey,
      field{
          std::int32_t{0},
          attr<DisplayName>("Play Request ID"),
          attr<Description>("Bumped by every play() call -- lets audio_manager distinguish a "
                            "restart of an already-playing sound from leaving it alone."),
          attr<Category>("Behavior"), attr<Order>(9)});
  proto->addMethod(
      "set_sound_name"_rkey,
      method{
          [](dynamic& self, const dynamic& p) -> dynamic {
            static_cast<audio_source&>(self).set_sound_name(p.as<std::string>("name"_key));
            return dynamic{};
          },
          attr<DisplayName>("set_sound_name"),
          attr<Description>("Set the sound lookup name and invalidate the cached resolved sound. "
                            "Params: \"name\" (string).")});
  proto->addMethod(
      "play"_rkey,
      method{
          [](dynamic& self, const dynamic&) -> dynamic {
            static_cast<audio_source&>(self).play();
            return dynamic{};
          },
          attr<DisplayName>("play"),
          attr<Description>("Start (or restart) playback.")});
  proto->addMethod(
      "pause"_rkey,
      method{
          [](dynamic& self, const dynamic&) -> dynamic {
            static_cast<audio_source&>(self).pause();
            return dynamic{};
          },
          attr<DisplayName>("pause"),
          attr<Description>("Pause playback in place.")});
  proto->addMethod(
      "stop"_rkey,
      method{
          [](dynamic& self, const dynamic&) -> dynamic {
            static_cast<audio_source&>(self).stop();
            return dynamic{};
          },
          attr<DisplayName>("stop"),
          attr<Description>("Stop playback.")});
  (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("Audio Source Component"));
  (*proto)[dynamic::CLASS].addAttribute(attr<Category>("Audio"));
  (*proto)[dynamic::CLASS].addAttribute(attr<EditorIcon>(genie_icon("audio_source"), 45));
  (*proto)[dynamic::CLASS].addAttribute(attr<ViewportIcon>("Audio"));
  (*proto)[dynamic::CLASS].addAttribute(
      attr<Description>("Plays a sound_asset spatialized at the owning object's world position."));
  dynamic::addClass(
      "genie"_key,
      std::move(proto),
      "Component"_key,
      dynamic::make_factory<audio_source>("genie"_key, "AudioSourceComponent"_key));
}

} // namespace bdg::genie
