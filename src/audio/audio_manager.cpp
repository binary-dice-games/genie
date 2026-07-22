// MIT License © 2026 Binary Dice Games
/// @file audio_manager.cpp
/// @brief Registers and implements the per-session audio playback engine.
//
// The sole translation unit that includes <miniaudio.h> -- see
// audio_manager.hpp's pimpl note. Unlike stb_image (declaration-only header
// needing an *_IMPLEMENTATION define somewhere), miniaudio ships its own
// upstream CMakeLists.txt building miniaudio.c into a proper static library
// target (extern/miniaudio, linked via CMakeLists.txt's add_subdirectory) --
// so this file only needs the declarations; defining
// MINIAUDIO_IMPLEMENTATION here too would double-define every symbol
// against that library at link time.
#include <miniaudio.h>

#include "src/audio/audio_manager.hpp"

#include "src/assets/sound_asset.hpp"
#include "src/math/transform2d.hpp"
#include "src/math/vec2.hpp"
#include "src/scene/audio_listener.hpp"
#include "src/scene/audio_source.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/object.hpp"
#include "src/scene/scene.hpp"

#include <context/file_service.hpp>

#include <chrono>
#include <stdexcept>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace bdg::genie {

using namespace bdg::bison;

namespace {

ma_attenuation_model attenuation_model_of(key_t model) {
  if (model.id == "None"_key.id)
    return ma_attenuation_model_none;
  if (model.id == "Linear"_key.id)
    return ma_attenuation_model_linear;
  if (model.id == "Exponential"_key.id)
    return ma_attenuation_model_exponential;
  return ma_attenuation_model_inverse;
}

// Sounds are always loaded async/streamed: tick() runs on the shared render
// thread, and ma_sound_init_from_file() loads synchronously by default,
// which would stall every session's rendering, not just the one playing
// this sound.
constexpr ma_uint32 kSpatialSoundFlags = MA_SOUND_FLAG_ASYNC | MA_SOUND_FLAG_STREAM;
constexpr ma_uint32 kMusicSoundFlags = MA_SOUND_FLAG_ASYNC | MA_SOUND_FLAG_STREAM | MA_SOUND_FLAG_NO_SPATIALIZATION;

} // namespace

// ── engine_impl ───────────────────────────────────────────────────────────────

struct audio_manager::engine_impl {
  ma_engine engine{};
  bool has_real_device = false;
  ma_sound_group spatial_group{};
  ma_sound_group music_group{};
  bool groups_initialized = false;

  // One live ma_sound per audio_source currently being driven, keyed by the
  // owning object's stable "id" field. A live_sound is default-constructed
  // in place inside the map node (try_emplace) and ma_sound_init_from_file()
  // writes directly into that node's &sound -- never built in a temporary
  // and moved/copied in, since miniaudio wires a sound's own address into
  // its engine node graph; relocating the struct after init would corrupt
  // that wiring.
  struct live_sound {
    ma_sound sound{};
    key_t last_play_state{0U};
    std::int32_t last_request_id = 0;
  };
  std::unordered_map<key_t, live_sound, key_t, key_t> live_sources;

  // The music bus's current and (if crossfading) previous track. Each is a
  // separately heap-allocated music_slot so "handing off" the old track to
  // music_fading_out is a pointer move (std::unique_ptr), never a move of
  // the ma_sound struct itself -- for the same address-stability reason
  // live_sound is never relocated after ma_sound_init_from_file().
  struct music_slot {
    ma_sound sound{};
  };
  std::unique_ptr<music_slot> music_current;
  std::unique_ptr<music_slot> music_fading_out;
  std::chrono::steady_clock::time_point fading_out_deadline;

  ~engine_impl() {
    for (auto& [id, live] : live_sources)
      ma_sound_uninit(&live.sound);
    if (music_current)
      ma_sound_uninit(&music_current->sound);
    if (music_fading_out)
      ma_sound_uninit(&music_fading_out->sound);
    if (groups_initialized) {
      ma_sound_group_uninit(&music_group);
      ma_sound_group_uninit(&spatial_group);
    }
    ma_engine_uninit(&engine);
  }
};

// ── construction ──────────────────────────────────────────────────────────────

audio_manager_ptr audio_manager::instantiate(asset_manager_ptr assets, std::filesystem::path resource_dir) {
  return std::make_shared<audio_manager>(
      dynamic::instantiate("genie"_key, "__GenieAudioManager"_key), std::move(assets), std::move(resource_dir));
}

audio_manager::audio_manager(dynamic&& base, asset_manager_ptr assets, std::filesystem::path resource_dir)
    : dynamic(std::move(base)),
      assets_(std::move(assets)),
      resource_dir_(std::move(resource_dir)),
      impl_(std::make_unique<engine_impl>()) {
  ma_engine_config config = ma_engine_config_init();
  ma_result result = ma_engine_init(&config, &impl_->engine);
  if (result == MA_SUCCESS) {
    impl_->has_real_device = true;
  } else {
    // No real playback device available (headless/CI machine, or a
    // --renderer web session with no audio hardware) -- degrade to a
    // device-less engine instead of throwing. Mixing still runs internally
    // via ma_engine_read_pcm_frames(); it's simply never audible. See the
    // class doc comment's "Device-less degradation" section.
    ma_engine_config fallback = ma_engine_config_init();
    fallback.noDevice = MA_TRUE;
    fallback.channels = 2;
    fallback.sampleRate = 48000;
    result = ma_engine_init(&fallback, &impl_->engine);
    impl_->has_real_device = false;
  }
  if (result != MA_SUCCESS)
    throw std::runtime_error("genie::audio_manager: failed to initialize miniaudio engine");

  if (ma_sound_group_init(&impl_->engine, 0, nullptr, &impl_->spatial_group) != MA_SUCCESS ||
      ma_sound_group_init(&impl_->engine, 0, nullptr, &impl_->music_group) != MA_SUCCESS) {
    ma_engine_uninit(&impl_->engine);
    throw std::runtime_error("genie::audio_manager: failed to initialize sound groups");
  }
  impl_->groups_initialized = true;
}

audio_manager::~audio_manager() = default;

bool audio_manager::debug_has_real_device() const {
  return impl_->has_real_device;
}

std::size_t audio_manager::debug_live_source_count() const {
  return impl_->live_sources.size();
}

bool audio_manager::debug_music_playing() const {
  return impl_->music_current != nullptr;
}

vec2 audio_manager::debug_source_position(key_t id) const {
  auto it = impl_->live_sources.find(id);
  if (it == impl_->live_sources.end())
    return {};
  ma_vec3f pos = ma_sound_get_position(&it->second.sound);
  return vec2{pos.x, pos.y};
}

// ── path resolution ───────────────────────────────────────────────────────────

std::filesystem::path audio_manager::resolve_sound_path(sound_asset& sa) {
  auto path = sa.get_as<std::string>("path"_key, "");
  if (path.empty())
    return {};
  return wish::file_service::resolve_path(path, resource_dir_, /*allow_absolute=*/false);
}

// ── tick() ────────────────────────────────────────────────────────────────────

void audio_manager::tick(scene& sc) {
  object* listener_obj = nullptr;
  int listener_count = 0;
  sc.for_each_layer_ordered([&](key_t, layer& lyr) {
    if (!lyr.get_as<bool>("visible"_key, true))
      return;
    lyr.for_each_descendant([&](object& obj) {
      if (obj.find_component("AudioListenerComponent"_key)) {
        ++listener_count;
        if (!listener_obj)
          listener_obj = &obj;
      }
    });
  });
  // listener_count > 1: the first one found (in layer/traversal order)
  // wins; extras are silently ignored -- see DESIGN.md §13.4.
  (void)listener_count;

  if (listener_obj) {
    transform2d world = listener_obj->world_transform();
    vec2 fwd = audio_listener::forward(world);
    ma_engine_listener_set_position(&impl_->engine, 0, world.tx, world.ty, 0.0f);
    ma_engine_listener_set_direction(&impl_->engine, 0, fwd.x, fwd.y, 0.0f);
    auto* listener_comp = listener_obj->find_component("AudioListenerComponent"_key);
    float master_volume = listener_comp->get_as<float>("master_volume"_key, 1.0f);
    ma_sound_group_set_volume(&impl_->spatial_group, master_volume);
  }

  std::unordered_set<key_t, key_t, key_t> seen_ids;
  sc.for_each_layer_ordered([&](key_t, layer& lyr) {
    if (!lyr.get_as<bool>("visible"_key, true))
      return;
    lyr.for_each_descendant([&](object& obj) {
      auto* src = dynamic_cast<audio_source*>(obj.find_component("AudioSourceComponent"_key));
      if (!src)
        return;
      key_t id = obj.get_as<key_t>("id"_key, key_t{0U});
      seen_ids.insert(id);
      start_or_update_source(id, obj, *src);
    });
  });

  // Evict anything tracked from a previous tick that this tick's fresh walk
  // didn't visit (object removed from the scene, or its AudioSourceComponent
  // detached) -- self-healing, no cooperation needed from removal code.
  for (auto it = impl_->live_sources.begin(); it != impl_->live_sources.end();) {
    if (!seen_ids.count(it->first)) {
      ma_sound_uninit(&it->second.sound);
      it = impl_->live_sources.erase(it);
    } else {
      ++it;
    }
  }

  // Music crossfade cleanup: miniaudio ramps the fade-out volume on its own
  // mixing thread with no help from genie -- the only remaining job here is
  // to free the old track once its fade has actually finished playing out.
  if (impl_->music_fading_out && std::chrono::steady_clock::now() >= impl_->fading_out_deadline) {
    ma_sound_uninit(&impl_->music_fading_out->sound);
    impl_->music_fading_out.reset();
  }
}

void audio_manager::start_or_update_source(key_t id, object& obj, audio_source& src) {
  key_t play_state = src.get_as<key_t>("play_state"_key, "stopped"_key);
  auto request_id = src.get_as<std::int32_t>("play_request_id"_key, 0);
  bool autoplay = src.get_as<bool>("autoplay"_key, false);
  bool loop = src.get_as<bool>("loop"_key, false);
  float volume = src.get_as<float>("volume"_key, 1.0f);

  auto it = impl_->live_sources.find(id);

  if (it == impl_->live_sources.end()) {
    bool never_seen_autoplay = autoplay && play_state.id == "stopped"_key.id && request_id == 0;
    if (play_state.id != "playing"_key.id && !never_seen_autoplay)
      return;

    sound_asset* sa = src.resolved_sound(*assets_);
    if (!sa)
      return;
    auto path = resolve_sound_path(*sa);
    if (path.empty())
      return;

    // Constructed directly inside the map node's own storage (see
    // engine_impl::live_sound's doc comment) -- never in a local temporary.
    auto [inserted_it, inserted] = impl_->live_sources.try_emplace(id);
    engine_impl::live_sound& live = inserted_it->second;
    ma_result result = ma_sound_init_from_file(
        &impl_->engine, path.string().c_str(), kSpatialSoundFlags, &impl_->spatial_group, nullptr, &live.sound);
    if (result != MA_SUCCESS) {
      impl_->live_sources.erase(inserted_it);
      return;
    }

    ma_sound_set_attenuation_model(&live.sound, attenuation_model_of(src.get_as<key_t>("attenuation_model"_key, "Inverse"_key)));
    ma_sound_set_min_distance(&live.sound, src.get_as<float>("min_distance"_key, 1.0f));
    ma_sound_set_max_distance(&live.sound, src.get_as<float>("max_distance"_key, 1000.0f));
    ma_sound_set_volume(&live.sound, volume);
    ma_sound_set_looping(&live.sound, loop);
    transform2d world = obj.world_transform();
    ma_sound_set_position(&live.sound, world.tx, world.ty, 0.0f);
    ma_sound_start(&live.sound);

    live.last_play_state = "playing"_key;
    live.last_request_id = request_id;

    if (never_seen_autoplay)
      src["play_state"_key] = "playing"_key;
    return;
  }

  engine_impl::live_sound& live = it->second;

  if (play_state.id == "stopped"_key.id) {
    ma_sound_uninit(&live.sound);
    impl_->live_sources.erase(it);
    return;
  }

  bool request_changed = request_id != live.last_request_id;

  if (play_state.id == "paused"_key.id) {
    if (live.last_play_state.id != "paused"_key.id)
      ma_sound_stop(&live.sound);
    live.last_play_state = play_state;
    live.last_request_id = request_id;
    return;
  }

  // "playing"
  if (request_changed) {
    ma_sound_seek_to_pcm_frame(&live.sound, 0);
    ma_sound_start(&live.sound);
  } else if (live.last_play_state.id == "paused"_key.id) {
    ma_sound_start(&live.sound);
  }

  ma_sound_set_volume(&live.sound, volume);
  ma_sound_set_looping(&live.sound, loop);
  ma_sound_set_attenuation_model(&live.sound, attenuation_model_of(src.get_as<key_t>("attenuation_model"_key, "Inverse"_key)));
  ma_sound_set_min_distance(&live.sound, src.get_as<float>("min_distance"_key, 1.0f));
  ma_sound_set_max_distance(&live.sound, src.get_as<float>("max_distance"_key, 1000.0f));
  transform2d world = obj.world_transform();
  ma_sound_set_position(&live.sound, world.tx, world.ty, 0.0f);

  live.last_play_state = play_state;
  live.last_request_id = request_id;

  if (!loop && ma_sound_at_end(&live.sound)) {
    ma_sound_uninit(&live.sound);
    impl_->live_sources.erase(it);
    src["play_state"_key] = "stopped"_key;
  }
}

// ── music / crossfade ─────────────────────────────────────────────────────────

void audio_manager::start_music(const std::string& sound_name, float volume, std::uint32_t fade_in_ms) {
  auto found = assets_->find(sound_name, "SoundAsset"_key);
  auto* sa = dynamic_cast<sound_asset*>(found.get());
  if (!sa)
    return;
  auto path = resolve_sound_path(*sa);
  if (path.empty())
    return;

  impl_->music_current = std::make_unique<engine_impl::music_slot>();
  ma_result result = ma_sound_init_from_file(
      &impl_->engine, path.string().c_str(), kMusicSoundFlags, &impl_->music_group, nullptr,
      &impl_->music_current->sound);
  if (result != MA_SUCCESS) {
    impl_->music_current.reset();
    return;
  }

  if (fade_in_ms > 0)
    ma_sound_set_fade_in_milliseconds(&impl_->music_current->sound, 0.0f, volume, fade_in_ms);
  else
    ma_sound_set_volume(&impl_->music_current->sound, volume);
  ma_sound_start(&impl_->music_current->sound);
}

void audio_manager::play_music(const std::string& sound_name, float volume, std::uint32_t fade_in_ms) {
  if (impl_->music_fading_out) {
    ma_sound_uninit(&impl_->music_fading_out->sound);
    impl_->music_fading_out.reset();
  }
  if (impl_->music_current) {
    ma_sound_uninit(&impl_->music_current->sound);
    impl_->music_current.reset();
  }
  start_music(sound_name, volume, fade_in_ms);
}

void audio_manager::crossfade_to(const std::string& sound_name, float volume, std::uint32_t duration_ms) {
  // A crossfade already in progress is torn down immediately rather than
  // queued -- a deliberate simplification (DESIGN.md §13.5), not a
  // requirement this design couldn't otherwise meet.
  if (impl_->music_fading_out) {
    ma_sound_uninit(&impl_->music_fading_out->sound);
    impl_->music_fading_out.reset();
  }

  if (impl_->music_current) {
    // ma_sound_set_fade_in_milliseconds() has no "-1 means current volume"
    // special case (that shorthand only exists in the lower-level
    // ma_fader_set_fade_ex()) -- read the actual current fade volume
    // explicitly so the fade-out starts from wherever the track's volume
    // actually is right now, not a hardcoded 1.0.
    float current_volume = ma_sound_get_current_fade_volume(&impl_->music_current->sound);
    ma_sound_set_fade_in_milliseconds(&impl_->music_current->sound, current_volume, 0.0f, duration_ms);
    // Pointer move only -- the ma_sound struct itself never relocates (see
    // engine_impl::music_slot's doc comment).
    impl_->music_fading_out = std::move(impl_->music_current);
    impl_->fading_out_deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(duration_ms);
  }

  start_music(sound_name, volume, duration_ms);
}

void audio_manager::stop_music(std::uint32_t fade_out_ms) {
  if (!impl_->music_current)
    return;

  if (fade_out_ms == 0) {
    ma_sound_uninit(&impl_->music_current->sound);
    impl_->music_current.reset();
    return;
  }

  float current_volume = ma_sound_get_current_fade_volume(&impl_->music_current->sound);
  ma_sound_set_fade_in_milliseconds(&impl_->music_current->sound, current_volume, 0.0f, fade_out_ms);
  if (impl_->music_fading_out) {
    ma_sound_uninit(&impl_->music_fading_out->sound);
    impl_->music_fading_out.reset();
  }
  impl_->music_fading_out = std::move(impl_->music_current);
  impl_->fading_out_deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(fade_out_ms);
}

// ── registration ──────────────────────────────────────────────────────────────

void register_audio_manager() {
  auto proto = dynamic_ptr{"__GenieAudioManager"_key, {}};
  proto->addMethod(
      "play_music"_key,
      method{
          [](dynamic& self, const dynamic& p) -> dynamic {
            static_cast<audio_manager&>(self).play_music(
                p.as<std::string>("sound_name"_key), p.as<float>("volume"_key, 1.0f),
                static_cast<std::uint32_t>(p.as<std::int32_t>("fade_in_ms"_key, 0)));
            return dynamic{};
          },
          attr<DisplayName>("play_music"),
          attr<Description>("Start a non-spatialized background music track, replacing whatever was "
                            "playing with no fade. Params: \"sound_name\" (string), \"volume\" "
                            "(float, default 1.0), \"fade_in_ms\" (int, default 0).")});
  proto->addMethod(
      "crossfade_to"_key,
      method{
          [](dynamic& self, const dynamic& p) -> dynamic {
            static_cast<audio_manager&>(self).crossfade_to(
                p.as<std::string>("sound_name"_key), p.as<float>("volume"_key, 1.0f),
                static_cast<std::uint32_t>(p.as<std::int32_t>("duration_ms"_key, 1000)));
            return dynamic{};
          },
          attr<DisplayName>("crossfade_to"),
          attr<Description>("Fade out the current music track (if any) while fading in a new one. "
                            "Params: \"sound_name\" (string), \"volume\" (float, default 1.0), "
                            "\"duration_ms\" (int, default 1000).")});
  proto->addMethod(
      "stop_music"_key,
      method{
          [](dynamic& self, const dynamic& p) -> dynamic {
            static_cast<audio_manager&>(self).stop_music(
                static_cast<std::uint32_t>(p.as<std::int32_t>("fade_out_ms"_key, 0)));
            return dynamic{};
          },
          attr<DisplayName>("stop_music"),
          attr<Description>("Fade out and stop the music bus. Params: \"fade_out_ms\" (int, default 0).")});
  (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("Audio Manager"));
  (*proto)[dynamic::CLASS].addAttribute(
      attr<Description>("Per-session audio playback engine: spatializes every audio_source relative "
                        "to the scene's audio_listener, and drives an independent music/crossfade "
                        "bus via play_music()/crossfade_to()/stop_music()."));
  dynamic::addClass("genie"_key, std::move(proto));
}

} // namespace bdg::genie
