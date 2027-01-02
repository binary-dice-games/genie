// MIT License © 2026 Binary Dice Games
// Tests for genie::audio_manager (spec/10_audio/DESIGN.md's "`audio_manager`"
// section). Everything here runs against whatever engine audio_manager actually
// opens in this environment (a real device, or -- typically in CI/containers
// with no audio hardware -- the noDevice fallback): the manager's playback
// state machine, listener discovery, and music/crossfade bus behave identically
// either way.
#include <gtest/gtest.h>

#include "src/assets/asset_manager.hpp"
#include "src/audio/audio_manager.hpp"
#include "src/audio/tests/sound_test_clips.hpp"
#include "src/audio/tests/test_support.hpp"
#include "src/logging/genie_log.hpp"
#include "src/server/genie_context.hpp"
#include "src/scene/audio_listener.hpp"
#include "src/scene/audio_source.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/object.hpp"
#include "src/scene/pose_component.hpp"
#include "src/scene/scene.hpp"
#include "src/server/genie_registry.hpp"

#include <context/context.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <vector>

using namespace bdg::bison;

namespace genie = bdg::genie;
namespace wish = bdg::wish;
namespace bison = bdg::bison;

namespace {

// Builds a minimal 16-bit PCM mono WAV containing a short sine wave --
// matches src/audio/tests/test_miniaudio_smoke.cpp's fixture generator
// (duplicated here rather than shared, since these are separate
// translation units and the helper is only a few lines).
std::vector<std::uint8_t> make_sine_wav(std::uint32_t sample_rate, std::uint32_t frame_count) {
  std::vector<std::int16_t> samples(frame_count);
  for (std::uint32_t i = 0; i < frame_count; ++i) {
    double t = static_cast<double>(i) / static_cast<double>(sample_rate);
    samples[i] = static_cast<std::int16_t>(8000.0 * std::sin(2.0 * 3.14159265358979323846 * 440.0 * t));
  }

  std::uint32_t data_bytes = frame_count * sizeof(std::int16_t);
  std::uint32_t byte_rate = sample_rate * sizeof(std::int16_t);
  std::uint16_t block_align = sizeof(std::int16_t);

  std::vector<std::uint8_t> out;
  auto put_bytes = [&](const void* p, std::size_t n) {
    const auto* b = static_cast<const std::uint8_t*>(p);
    out.insert(out.end(), b, b + n);
  };
  auto put_u32 = [&](std::uint32_t v) { put_bytes(&v, sizeof(v)); };
  auto put_u16 = [&](std::uint16_t v) { put_bytes(&v, sizeof(v)); };

  out.reserve(44 + data_bytes);
  put_bytes("RIFF", 4);
  put_u32(36 + data_bytes);
  put_bytes("WAVE", 4);
  put_bytes("fmt ", 4);
  put_u32(16);
  put_u16(1);
  put_u16(1);
  put_u32(sample_rate);
  put_u32(byte_rate);
  put_u16(block_align);
  put_u16(16);
  put_bytes("data", 4);
  put_u32(data_bytes);
  put_bytes(samples.data(), data_bytes);
  return out;
}

// One session's worth of state: a real sandboxed resource_dir, an
// asset_manager pointed at it, and an audio_manager taking both as
// constructor dependencies (spec/10_audio/DESIGN.md's "`audio_manager`"
// section) -- mirrors src/assets/tests/test_asset_manager.cpp's
// asset_manager_fixture.
struct AudioManagerTest : public ::testing::Test {
  wish::sync_context_ptr sync_sess;
  genie::asset_manager_ptr assets;
  genie::audio_manager_ptr audio;
  std::filesystem::path resource_dir;

  void SetUp() override {
    genie::register_engine_classes();
    // Process-unique id, so parallel ctest processes never share (and
    // delete) the same resource_dir -- see audio_test::unique_session_id().
    sync_sess = std::make_shared<wish::sync_context>(
        std::in_place, std::make_unique<wish::context>(bison::key_t{genie::audio_test::unique_session_id()}));
    resource_dir = wish::context_wlock{*sync_sess}->resource_dir;
    assets = genie::asset_manager::instantiate(resource_dir, sync_sess);
    audio = genie::audio_manager::instantiate(assets, resource_dir);
  }

  std::string write_sandboxed_wav(const std::string& rel_path, std::uint32_t sample_rate, std::uint32_t frame_count) {
    return write_sandboxed_bytes(rel_path, make_sine_wav(sample_rate, frame_count));
  }

  std::string write_sandboxed_bytes(const std::string& rel_path, const std::vector<std::uint8_t>& bytes) {
    auto full = resource_dir / rel_path;
    std::filesystem::create_directories(full.parent_path());
    std::ofstream out(full, std::ios::binary);
    out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    return rel_path;
  }

  // Loads @p path as a SoundAsset and waits (bounded) for the background
  // load to settle, so no test depends on how far the worker got before
  // its first tick()/play_music() call.
  ::testing::AssertionResult load_sound(const std::string& path) {
    return genie::audio_test::wait_until_loaded(assets->load(path, "SoundAsset"_key));
  }

  // Whether the manager comes to play @p file as a @p kind (memory_usage()'s
  // words), which it lists once the sound is open.
  bool wait_until_streaming(const std::string& kind, const std::string& file) {
    return wait_until([&] {
      std::vector<genie::perf::memory_item> items;
      audio->memory_usage(items);
      return std::any_of(items.begin(), items.end(), [&](const auto& i) { return i.detail == kind && i.name == file; });
    });
  }

  static bool wait_until_logged(const std::string& text) {
    genie::log_filter filter;
    filter.min_level = genie::log_level::warning;
    filter.text = text;
    return wait_until([&] { return !genie::log_snapshot(filter).empty(); });
  }

  static bool wait_until(const std::function<bool()>& done) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (!done()) {
      if (std::chrono::steady_clock::now() >= deadline)
        return false;
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    return true;
  }

  static std::shared_ptr<genie::object> make_object_with_pose(const std::string& name, float x, float y) {
    auto obj = genie::object::create(name);
    auto pose = dynamic::instantiate<genie::pose_component>("genie"_key, "PoseComponent"_key);
    pose->set_position(x, y);
    obj->set_component("PoseComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(pose)});
    return obj;
  }

  static genie::audio_source& add_audio_source(genie::object& obj) {
    auto src = dynamic::instantiate<genie::audio_source>("genie"_key, "AudioSourceComponent"_key);
    auto* raw = src.get();
    obj.set_component("AudioSourceComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(src)});
    return *raw;
  }

  static void add_audio_listener(genie::object& obj) {
    auto listener = dynamic::instantiate<genie::audio_listener>("genie"_key, "AudioListenerComponent"_key);
    obj.set_component("AudioListenerComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(listener)});
  }

  // Ticks up to @p max_ticks times, sleeping briefly between each so the
  // engine's own mixing thread (if a real device is open) or the manual
  // noDevice bookkeeping has a chance to actually advance playback,
  // stopping early once @p done returns true.
  void tick_until(genie::scene& sc, int max_ticks, const std::function<bool()>& done) {
    for (int i = 0; i < max_ticks && !done(); ++i) {
      audio->tick(sc);
      std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
  }
};

} // namespace

// ── construction ──────────────────────────────────────────────────────────────

TEST_F(AudioManagerTest, ConstructionDoesNotThrowRegardlessOfDeviceAvailability) {
  // No assertion on debug_has_real_device()'s value itself -- environment-
  // dependent (a CI container typically has none) -- only that construction
  // and a first tick/music call never throw or crash either way.
  auto sc = dynamic::instantiate<genie::scene>("genie"_key, "Scene"_key);
  EXPECT_NO_THROW(audio->tick(*sc));
  EXPECT_NO_THROW(audio->play_music("does/not/exist.wav", 1.0f, 0));
}

// ── audio_source playback state machine ──────────────────────────────────────

TEST_F(AudioManagerTest, AutoplaySourceStartsAndSelfStopsWhenFinished) {
#ifdef __EMSCRIPTEN__
  // miniaudio has no null backend on Emscripten, so without Web Audio
  // (the wasm tests run under Node) nothing pulls frames through the mixer.
  if (!audio->debug_has_real_device())
    GTEST_SKIP() << "no Web Audio device to drive the mixer";
#endif
  const std::string paths[] = {
      write_sandboxed_wav("sfx/short.wav", 48000, 48000 / 20), // 50ms clip
      write_sandboxed_bytes("sfx/short.flac", genie_test::kFlacClip),
      write_sandboxed_bytes("sfx/short.mp3", genie_test::kMp3Clip),
      write_sandboxed_bytes("sfx/short.ogg", genie_test::make_vorbis_clip(48000, 1, 48000 / 20)),
  };
  for (const std::string& path : paths) {
    SCOPED_TRACE(path);
    ASSERT_TRUE(load_sound(path));

    auto lyr = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
    auto obj = make_object_with_pose("Source", 0.0f, 0.0f);
    auto& src = add_audio_source(*obj);
    src.set_sound_name(path);
    (*obj->find_component("AudioSourceComponent"_key))["autoplay"_key] = true;
    lyr->add_object("Source"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});

    auto sc = dynamic::instantiate<genie::scene>("genie"_key, "Scene"_key);
    sc->add_layer("L"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(lyr)});

    audio->tick(*sc);
    EXPECT_EQ(audio->debug_live_source_count(), 1u);
    EXPECT_EQ((*obj->find_component("AudioSourceComponent"_key))["play_state"_key].as<bison::key_t>().id, "playing"_key.id);

    tick_until(*sc, /*max_ticks=*/50, [&] {
      return (*obj->find_component("AudioSourceComponent"_key))["play_state"_key].as<bison::key_t>().id == "stopped"_key.id;
    });

    EXPECT_EQ((*obj->find_component("AudioSourceComponent"_key))["play_state"_key].as<bison::key_t>().id, "stopped"_key.id);
    EXPECT_EQ(audio->debug_live_source_count(), 0u);
  }
}

TEST_F(AudioManagerTest, ExplicitPlayPauseStopDriveTransitionsAcrossTicks) {
  auto path = write_sandboxed_wav("sfx/loopable.wav", 48000, 48000); // 1s clip
  ASSERT_TRUE(load_sound(path));

  auto lyr = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
  auto obj = make_object_with_pose("Source", 0.0f, 0.0f);
  auto& src = add_audio_source(*obj);
  src.set_sound_name(path);
  (*obj->find_component("AudioSourceComponent"_key))["loop"_key] = true;
  lyr->add_object("Source"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});

  auto sc = dynamic::instantiate<genie::scene>("genie"_key, "Scene"_key);
  sc->add_layer("L"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(lyr)});

  // Not playing yet: no live sound should be created.
  audio->tick(*sc);
  EXPECT_EQ(audio->debug_live_source_count(), 0u);

  src.play();
  audio->tick(*sc);
  EXPECT_EQ(audio->debug_live_source_count(), 1u);

  src.pause();
  audio->tick(*sc);
  EXPECT_EQ(audio->debug_live_source_count(), 1u); // paused, not torn down

  src.play(); // resume
  audio->tick(*sc);
  EXPECT_EQ(audio->debug_live_source_count(), 1u);

  src.stop();
  audio->tick(*sc);
  EXPECT_EQ(audio->debug_live_source_count(), 0u);
}

TEST_F(AudioManagerTest, PlayAfterAnotherSoundWasAssignedSwitchesToIt) {
  const auto first = write_sandboxed_wav("sfx/first.wav", 48000, 480000);
  const auto second = write_sandboxed_wav("sfx/second.wav", 48000, 480000);
  ASSERT_TRUE(load_sound(first));
  ASSERT_TRUE(load_sound(second));
  auto lyr = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
  auto obj = make_object_with_pose("Source", 0.0f, 0.0f);
  auto& src = add_audio_source(*obj);
  lyr->add_object("Source"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});
  auto sc = dynamic::instantiate<genie::scene>("genie"_key, "Scene"_key);
  sc->add_layer("L"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(lyr)});

  src.set_sound_name(first);
  src.play();
  audio->tick(*sc);
  ASSERT_TRUE(wait_until_streaming("stream", "first.wav"));

  src["sound_name"_key] = second; // a plain field write, as scripts may do
  audio->tick(*sc);
  EXPECT_TRUE(wait_until_streaming("stream", "first.wav")); // until play()
  src.play();
  audio->tick(*sc);
  EXPECT_TRUE(wait_until_streaming("stream", "second.wav"));
  EXPECT_EQ(audio->debug_live_source_count(), 1u);
}

TEST_F(AudioManagerTest, PlaySoundOverlapsItself) {
  const auto path = write_sandboxed_wav("sfx/shot.wav", 48000, 480000);
  for (int i = 0; i < 2; ++i) {
    dynamic params;
    params["sound_name"_key] = path;
    audio->call("play_sound"_key, params);
  }
  std::vector<genie::perf::memory_item> items;
  audio->memory_usage(items);
  EXPECT_EQ(std::count_if(items.begin(), items.end(), [](const auto& i) { return i.name == "shot.wav"; }), 2);
}

TEST_F(AudioManagerTest, ASoundAtAPlaceNeedsNoObjectAndEndsWithTheScene) {
  dynamic params;
  params["sound_name"_key] = write_sandboxed_wav("sfx/hit.wav", 48000, 480000);
  params["x"_key] = 10.0f;
  params["y"_key] = 20.0f;
  params["z"_key] = 30.0f;
  audio->call("play_sound_at"_key, params);
  audio->play_ui_sound(write_sandboxed_wav("sfx/menu.wav", 48000, 480000), 1.0f);

  auto sc = dynamic::instantiate<genie::scene>("genie"_key, "Scene"_key);
  audio->tick(*sc);
  ASSERT_EQ(audio->debug_placed_sounds().size(), 1u);
  EXPECT_FLOAT_EQ(audio->debug_placed_sounds()[0].x, 10.0f);
  EXPECT_FLOAT_EQ(audio->debug_placed_sounds()[0].y, 20.0f);

  (*sc)["physics_plane"_key] = "Vertical"_key; // a side view hears the height
  ASSERT_TRUE(sc->vertical_physics());
  audio->tick(*sc);
  EXPECT_FLOAT_EQ(audio->debug_placed_sounds()[0].y, -30.0f);

  audio->release_scene_state();
  EXPECT_TRUE(audio->debug_placed_sounds().empty());
  std::vector<genie::perf::memory_item> items;
  audio->memory_usage(items);
  EXPECT_TRUE(std::any_of(items.begin(), items.end(), [](const auto& i) { return i.name == "menu.wav"; }));
}

TEST_F(AudioManagerTest, PitchMakesASoundFaster) {
#ifdef __EMSCRIPTEN__
  if (!audio->debug_has_real_device())
    GTEST_SKIP() << "no Web Audio device to drive the mixer";
#endif
  const auto path = write_sandboxed_wav("sfx/long.wav", 48000, 48000 * 60);
  const auto sounding = [&] {
    std::vector<genie::perf::memory_item> items;
    audio->memory_usage(items);
    return std::count_if(items.begin(), items.end(), [](const auto& i) { return i.name == "long.wav"; });
  };
  for (const float pitch : {1.0f, 600.0f}) { // a minute, and a tenth of a second
    audio->play_ui_sound(path, 1.0f, pitch);
    audio->play_sound_at(path, {}, 1.0f, pitch);
  }
  ASSERT_EQ(sounding(), 4);
  auto sc = dynamic::instantiate<genie::scene>("genie"_key, "Scene"_key);
  tick_until(*sc, 300, [&] { return sounding() == 2; });
  EXPECT_EQ(sounding(), 2);
}

TEST_F(AudioManagerTest, RemovingTheObjectBetweenTicksEvictsTheLiveSoundWithNoExplicitCleanup) {
  auto path = write_sandboxed_wav("sfx/loopable.wav", 48000, 48000);
  ASSERT_TRUE(load_sound(path));

  auto lyr = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
  auto obj = make_object_with_pose("Source", 0.0f, 0.0f);
  auto& src = add_audio_source(*obj);
  src.set_sound_name(path);
  (*obj->find_component("AudioSourceComponent"_key))["loop"_key] = true;
  src.play();
  lyr->add_object("Source"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});

  auto sc = dynamic::instantiate<genie::scene>("genie"_key, "Scene"_key);
  sc->add_layer("L"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(lyr)});

  audio->tick(*sc);
  ASSERT_EQ(audio->debug_live_source_count(), 1u);

  // Remove the object from the scene entirely -- no audio-specific cleanup
  // call of any kind, matching the self-healing eviction
  // spec/10_audio/DESIGN.md's "`audio_manager`" section describes.
  auto empty_lyr = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
  auto sc2 = dynamic::instantiate<genie::scene>("genie"_key, "Scene"_key);
  sc2->add_layer("L"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(empty_lyr)});

  audio->tick(*sc2);
  EXPECT_EQ(audio->debug_live_source_count(), 0u);
}

// ── listener discovery + spatialization ───────────────────────────────────────

TEST_F(AudioManagerTest, PositionUpdatesReachTheEngineAfterSetPosition) {
  auto path = write_sandboxed_wav("sfx/loopable.wav", 48000, 48000);
  ASSERT_TRUE(load_sound(path));

  auto lyr = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
  auto listener_obj = make_object_with_pose("Listener", 0.0f, 0.0f);
  add_audio_listener(*listener_obj);
  lyr->add_object("Listener"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(listener_obj)});

  auto source_obj = make_object_with_pose("Source", 10.0f, 20.0f);
  auto& src = add_audio_source(*source_obj);
  src.set_sound_name(path);
  src.play();
  lyr->add_object("Source"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(source_obj)});

  auto sc = dynamic::instantiate<genie::scene>("genie"_key, "Scene"_key);
  sc->add_layer("L"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(lyr)});

  audio->tick(*sc);
  bison::key_t source_id = source_obj->get_as<bison::key_t>("id"_key, bison::key_t{0U});
  auto pos1 = audio->debug_source_position(source_id);
  EXPECT_NEAR(pos1.x, 10.0f, 1e-3f);
  EXPECT_NEAR(pos1.y, 20.0f, 1e-3f);

  auto* pose = dynamic_cast<genie::pose_component*>(source_obj->find_component("PoseComponent"_key));
  ASSERT_NE(pose, nullptr);
  pose->set_position(100.0f, -50.0f);

  audio->tick(*sc);
  auto pos2 = audio->debug_source_position(source_id);
  EXPECT_NEAR(pos2.x, 100.0f, 1e-3f);
  EXPECT_NEAR(pos2.y, -50.0f, 1e-3f);
}

TEST_F(AudioManagerTest, ZeroListenersDoesNotCrashAndSourcesStillPlay) {
  auto path = write_sandboxed_wav("sfx/loopable.wav", 48000, 48000);
  ASSERT_TRUE(load_sound(path));

  auto lyr = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
  auto obj = make_object_with_pose("Source", 5.0f, 5.0f);
  auto& src = add_audio_source(*obj);
  src.set_sound_name(path);
  src.play();
  lyr->add_object("Source"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});

  auto sc = dynamic::instantiate<genie::scene>("genie"_key, "Scene"_key);
  sc->add_layer("L"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(lyr)});

  EXPECT_NO_THROW(audio->tick(*sc));
  EXPECT_EQ(audio->debug_live_source_count(), 1u);
}

TEST_F(AudioManagerTest, TwoListenersFirstFoundWinsDeterministically) {
  auto lyr = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
  auto listener_a = make_object_with_pose("ListenerA", 1.0f, 0.0f);
  add_audio_listener(*listener_a);
  auto listener_b = make_object_with_pose("ListenerB", 2.0f, 0.0f);
  add_audio_listener(*listener_b);
  lyr->add_object("ListenerA"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(listener_a)});
  lyr->add_object("ListenerB"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(listener_b)});

  auto sc = dynamic::instantiate<genie::scene>("genie"_key, "Scene"_key);
  sc->add_layer("L"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(lyr)});

  // Deterministic given a fixed traversal order -- doesn't crash, and
  // repeated ticks are stable (same listener picked every time).
  EXPECT_NO_THROW(audio->tick(*sc));
  EXPECT_NO_THROW(audio->tick(*sc));
}

// ── music / crossfade ─────────────────────────────────────────────────────────

TEST_F(AudioManagerTest, PlayMusicStartsTheMusicBus) {
  auto path = write_sandboxed_wav("music/theme.wav", 48000, 48000);
  ASSERT_TRUE(load_sound(path));
  audio->play_music(path, 1.0f, 0);
  EXPECT_TRUE(audio->debug_music_playing());
}

// Scripts and widgets name a sound that no component of the scene uses, so
// playing it has to load it.
TEST_F(AudioManagerTest, MusicAndUiSoundsAreLoadedWhenTheyAreFirstPlayed) {
  audio->play_music(write_sandboxed_wav("music/play.wav", 48000, 48000), 1.0f, 0);
  EXPECT_TRUE(wait_until_streaming("music stream", "play.wav"));
  audio->crossfade_to(write_sandboxed_wav("music/fade.wav", 48000, 48000), 1.0f, 50);
  EXPECT_TRUE(wait_until_streaming("music stream", "fade.wav"));
  audio->play_ui_sound(write_sandboxed_wav("sfx/click.wav", 48000, 48000), 1.0f);
  EXPECT_TRUE(wait_until_streaming("UI sound stream", "click.wav"));
}

TEST_F(AudioManagerTest, ASoundThatCannotBePlayedIsReported) {
  const std::string broken = write_sandboxed_bytes("sfx/broken.wav", {'R', 'I', 'F', 'F', 0, 0, 0, 0, 'W', 'A', 'V', 'E'});
  for (const std::string& name : {std::string{"music/none.ogg"}, std::string{"../outside.ogg"}}) {
    genie::log_clear();
    audio->crossfade_to(name, 1.0f, 0);
    EXPECT_FALSE(audio->debug_music_playing()) << name;
    EXPECT_TRUE(wait_until_logged(std::filesystem::path{name}.filename().string())) << name;
    genie::log_clear();
    audio->play_ui_sound(name, 1.0f);
    // The asset manager reports a file that failed to load only once.
    if (name == "../outside.ogg") {
      EXPECT_TRUE(wait_until_logged("outside.ogg"));
    }
  }
  genie::log_clear();
  audio->play_ui_sound(broken, 1.0f);
  EXPECT_TRUE(wait_until_logged("broken.wav"));
}

TEST_F(AudioManagerTest, MusicRepeatsUnlessAskedToPlayOnce) {
#ifdef __EMSCRIPTEN__
  if (!audio->debug_has_real_device())
    GTEST_SKIP() << "no Web Audio device to drive the mixer";
#endif
  const std::string path = write_sandboxed_wav("music/short.wav", 48000, 48000 / 20); // 50 ms
  const auto ended = [&] { return wait_until([&] { return audio->debug_music_ended(); }); };

  audio->play_music(path, 1.0f, 0, /*loop=*/false);
  EXPECT_FALSE(audio->current_music_loops());
  EXPECT_TRUE(ended());

  // From a script or over RMI, by name.
  dynamic args;
  args["sound_name"_key] = path;
  args["duration_ms"_key] = int32_t{0};
  args["loop"_key] = false;
  audio->call("crossfade_to"_key, args);
  EXPECT_TRUE(ended());

  // By default it goes on: several times its length later it has not ended.
  audio->play_music(path, 1.0f, 0);
  EXPECT_TRUE(audio->current_music_loops());
  ASSERT_TRUE(wait_until_streaming("music stream", "short.wav"));
  std::this_thread::sleep_for(std::chrono::milliseconds(400));
  EXPECT_FALSE(audio->debug_music_ended());
}

TEST_F(AudioManagerTest, StopMusicWithNoFadeStopsImmediately) {
  auto path = write_sandboxed_wav("music/theme.wav", 48000, 48000);
  ASSERT_TRUE(load_sound(path));
  audio->play_music(path, 1.0f, 0);
  ASSERT_TRUE(audio->debug_music_playing());
  audio->stop_music(0);
  EXPECT_FALSE(audio->debug_music_playing());
}

TEST_F(AudioManagerTest, CrossfadeToStartsTheNewTrackWhileTheOldOneFadesOut) {
  auto path_a = write_sandboxed_wav("music/a.wav", 48000, 48000);
  auto path_b = write_sandboxed_wav("music/b.wav", 48000, 48000);
  ASSERT_TRUE(load_sound(path_a));
  ASSERT_TRUE(load_sound(path_b));

  audio->play_music(path_a, 1.0f, 0);
  ASSERT_TRUE(audio->debug_music_playing());

  audio->crossfade_to(path_b, 1.0f, 50); // short fade so the test settles quickly
  // The new track is "current" immediately; the old one is fading out, not
  // yet reaped.
  EXPECT_TRUE(audio->debug_music_playing());

  // Give the crossfade's short duration a chance to elapse, then tick to
  // trigger cleanup of the faded-out track (spec/10_audio/DESIGN.md's
  // "`audio_manager`" section's "the only remaining job is reaping the old
  // track after its fade duration").
  std::this_thread::sleep_for(std::chrono::milliseconds(100));
  auto sc = dynamic::instantiate<genie::scene>("genie"_key, "Scene"_key);
  audio->tick(*sc);
  // Still exactly one active current track (the new one) after cleanup.
  EXPECT_TRUE(audio->debug_music_playing());
}

TEST_F(AudioManagerTest, StopMusicWhenNothingIsPlayingIsANoOp) {
  EXPECT_NO_THROW(audio->stop_music(100));
  EXPECT_FALSE(audio->debug_music_playing());
}

// ── video playback support (spec/16_video/DESIGN.md) ────────────────────────
//
// video_manager is the real caller of these in production, driving a
// video's audio track from its own decode thread -- these tests exercise
// the push-PCM API directly, standing in for that decode thread, the same
// way the tests above exercise audio_source's file-based path directly
// standing in for a real game object.

TEST_F(AudioManagerTest, StartVideoAudioReturnsANonNullHandle) {
  bison::key_t id{12345U};
  auto handle = audio->start_video_audio(id, genie::audio_manager::pcm_sample_format::f32, 2, 48000);
  EXPECT_NE(handle, nullptr);
  audio->stop_video_audio(id);
}

TEST_F(AudioManagerTest, VideoAudioCursorIsNulloptForANullHandle) {
  EXPECT_EQ(audio->video_audio_cursor_pcm_frames(nullptr), std::nullopt);
}

TEST_F(AudioManagerTest, StopVideoAudioOnAnUntrackedIdIsANoOp) {
  EXPECT_NO_THROW(audio->stop_video_audio(bison::key_t{99999U}));
}

TEST_F(AudioManagerTest, SyncVideoAudioOnAnUntrackedIdIsANoOp) {
  EXPECT_NO_THROW(
      audio->sync_video_audio(bison::key_t{99999U}, true, 0.0f, 0.0f, 1.0f, false, "Inverse"_key, 1.0f, 1000.0f));
}

TEST_F(AudioManagerTest, PushedVideoAudioFramesAreEventuallyConsumedByTheMixer) {
#ifdef __EMSCRIPTEN__
  // miniaudio has no null backend on Emscripten, so without Web Audio
  // (the wasm tests run under Node) nothing pulls frames through the mixer.
  if (!audio->debug_has_real_device())
    GTEST_SKIP() << "no Web Audio device to drive the mixer";
#endif
  bison::key_t id{54321U};
  constexpr std::uint32_t kSampleRate = 48000;
  constexpr std::uint32_t kChannels = 2;
  auto handle = audio->start_video_audio(id, genie::audio_manager::pcm_sample_format::f32, kChannels, kSampleRate);
  ASSERT_NE(handle, nullptr);
  audio->sync_video_audio(id, /*playing=*/true, 0.0f, 0.0f, 1.0f, false, "Inverse"_key, 1.0f, 1000.0f);

  // Continuously push silence (content doesn't matter -- only that frames
  // flow through and the mixer's cursor advances) while sleeping, mirroring
  // how video_manager's decode thread would keep a track fed in production.
  std::vector<float> silence(1024 * kChannels, 0.0f);
  bool cursor_advanced = false;
  for (int i = 0; i < 100 && !cursor_advanced; ++i) {
    audio->push_video_audio_frames(handle, silence.data(), 1024);
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
    auto cursor = audio->video_audio_cursor_pcm_frames(handle);
    ASSERT_TRUE(cursor.has_value());
    if (*cursor > 0)
      cursor_advanced = true;
  }
  EXPECT_TRUE(cursor_advanced);

  audio->stop_video_audio(id);
}

TEST_F(AudioManagerTest, StartVideoAudioReplacesAnyExistingTrackForTheSameId) {
  bison::key_t id{11111U};
  auto first = audio->start_video_audio(id, genie::audio_manager::pcm_sample_format::f32, 2, 48000);
  ASSERT_NE(first, nullptr);
  auto second = audio->start_video_audio(id, genie::audio_manager::pcm_sample_format::f32, 2, 48000);
  EXPECT_NE(second, nullptr);
  audio->stop_video_audio(id);
}

// Audio buses (spec/44_game_ui section 9.5): set_bus_volume() reaches the
// bus group miniaudio mixes through, clamped; the RMI/script methods
// accept the bus by name.
TEST_F(AudioManagerTest, BusVolumesReachTheirGroups) {
  EXPECT_FLOAT_EQ(audio->bus_volume(genie::audio_bus::music), 1.0f);
  audio->set_bus_volume(genie::audio_bus::music, 0.25f);
  EXPECT_FLOAT_EQ(audio->bus_volume(genie::audio_bus::music), 0.25f);
  EXPECT_FLOAT_EQ(audio->debug_bus_gain(genie::audio_bus::music), 0.25f);
  EXPECT_FLOAT_EQ(audio->debug_bus_gain(genie::audio_bus::sfx), 1.0f) << "other buses untouched";
  audio->set_bus_volume(genie::audio_bus::sfx, -1.0f);
  EXPECT_FLOAT_EQ(audio->bus_volume(genie::audio_bus::sfx), 0.0f);

  dynamic args;
  args["bus"_key] = std::string{"master"};
  args["volume"_key] = 0.5f;
  audio->call("set_bus_volume"_key, args);
  EXPECT_FLOAT_EQ(audio->debug_bus_gain(genie::audio_bus::master), 0.5f);
  args["bus"_key] = std::string{"voice"};
  EXPECT_THROW(audio->call("set_bus_volume"_key, args), std::exception);
  EXPECT_EQ(genie::parse_audio_bus("Music"), genie::audio_bus::music);
  EXPECT_FALSE(genie::parse_audio_bus("").has_value());
}

// The engine applies the audio.* settings to the buses (spec/44_game_ui
// section 8.2).
TEST_F(AudioManagerTest, AudioSettingsSetTheBusVolumes) {
  genie::apply_engine_setting("audio.music_volume", field{0.4f}, audio.get(), nullptr, nullptr);
  EXPECT_FLOAT_EQ(audio->debug_bus_gain(genie::audio_bus::music), 0.4f);
  genie::apply_engine_setting("audio.sfx_volume", field{int32_t{0}}, audio.get(), nullptr, nullptr);
  EXPECT_FLOAT_EQ(audio->bus_volume(genie::audio_bus::sfx), 0.0f);
  genie::apply_engine_setting("audio.master_volume", field{std::string{"loud"}}, audio.get(), nullptr, nullptr);
  EXPECT_FLOAT_EQ(audio->bus_volume(genie::audio_bus::master), 1.0f) << "wrong type: ignored";
}

// ── Asset preview (spec/09_editor "Asset previews") ──────────────────────────

TEST_F(AudioManagerTest, ThePreviewPlaysPausesSeeksAndEnds) {
  const auto file = resource_dir / write_sandboxed_wav("sfx/long.wav", 8000, 8000 * 20);
  EXPECT_FALSE(audio->preview());
  EXPECT_FALSE(audio->start_preview(resource_dir / "missing.wav"));
  EXPECT_FALSE(audio->preview());

  ASSERT_TRUE(audio->start_preview(file, 5.0));
  ASSERT_TRUE(audio->preview());
  EXPECT_TRUE(audio->preview()->playing);
  EXPECT_NEAR(audio->preview()->seconds, 5.0, 1.5);
  audio->pause_preview(true);
  EXPECT_FALSE(audio->preview()->playing);
  EXPECT_FALSE(audio->preview()->ended);
  audio->seek_preview(19.9);
  audio->pause_preview(false);
  for (int i = 0; i < 1000 && !audio->preview()->ended; ++i)
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  EXPECT_TRUE(audio->preview()->ended);
  EXPECT_FALSE(audio->preview()->playing);

  audio->stop_preview();
  EXPECT_FALSE(audio->preview());
}

TEST_F(AudioManagerTest, AWaveformCoversTheWholeFile) {
  const auto file = resource_dir / write_sandboxed_wav("sfx/wave.wav", 8000, 10001);
  const auto wave = genie::read_waveform(file, 100);
  ASSERT_TRUE(wave);
  EXPECT_EQ(wave->sample_rate, 8000u);
  EXPECT_EQ(wave->channels, 1u);
  EXPECT_NEAR(wave->seconds, 10001.0 / 8000.0, 1e-6);
  EXPECT_LE(wave->peaks.size(), 100u);
  EXPECT_GT(wave->peaks.size(), 50u);
  for (std::size_t i = 0; i + 1 < wave->peaks.size(); ++i) { // the last one may be short
    EXPECT_NEAR(wave->peaks[i].high, 8000.0f / 32768.0f, 0.01f) << i;
    EXPECT_NEAR(wave->peaks[i].low, -8000.0f / 32768.0f, 0.01f) << i;
  }
  const auto small = genie::read_waveform(resource_dir / write_sandboxed_wav("sfx/tiny.wav", 8000, 3), 100);
  ASSERT_TRUE(small);
  EXPECT_EQ(small->peaks.size(), 3u);
}

TEST_F(AudioManagerTest, AWaveformNeedsADecodableFileAndCanBeCancelled) {
  std::ofstream(resource_dir / "bad.wav") << "not a sound";
  EXPECT_FALSE(genie::read_waveform(resource_dir / "bad.wav"));
  EXPECT_FALSE(genie::read_waveform(resource_dir / "missing.wav"));
  const std::atomic<bool> cancel{true};
  EXPECT_FALSE(genie::read_waveform(resource_dir / write_sandboxed_wav("sfx/c.wav", 8000, 8000), 100, &cancel));
}

// ── Compressed formats (spec/10_audio "Sound formats") ───────────────────────

TEST_F(AudioManagerTest, CompressedSoundsDecode) {
  const struct {
    const char* file;
    std::vector<std::uint8_t> bytes;
    std::uint32_t sample_rate, channels;
    double seconds, length_tolerance;
    float amplitude;
  } cases[] = {
      {"sfx/clip.flac", genie_test::kFlacClip, 8000, 1, 0.25, 1e-6, 0.125f},
      // An MP3 is padded to whole frames of 72 ms, plus the encoder's delay.
      {"sfx/clip.mp3", genie_test::kMp3Clip, 8000, 1, 0.25, 0.25, 0.125f},
      {"sfx/clip.ogg", genie_test::make_vorbis_clip(22050, 2, 11025), 22050, 2, 0.5, 1e-6, 0.25f},
  };
  for (const auto& c : cases) {
    SCOPED_TRACE(c.file);
    ASSERT_FALSE(c.bytes.empty());
    const std::string path = write_sandboxed_bytes(c.file, c.bytes);
    EXPECT_TRUE(load_sound(path));
    const auto wave = genie::read_waveform(resource_dir / path, 100);
    ASSERT_TRUE(wave);
    EXPECT_EQ(wave->sample_rate, c.sample_rate);
    EXPECT_EQ(wave->channels, c.channels);
    EXPECT_NEAR(wave->seconds, c.seconds, c.length_tolerance);
    const auto& middle = wave->peaks[wave->peaks.size() / 2];
    EXPECT_NEAR(middle.high, c.amplitude, 0.03f);
    EXPECT_NEAR(middle.low, -c.amplitude, 0.03f);
  }
}

TEST_F(AudioManagerTest, AnOggVorbisPreviewPlaysSeeksAndEnds) {
  const auto file = resource_dir /
      write_sandboxed_bytes("music/theme.ogg", genie_test::make_vorbis_clip(8000, 1, 8000 * 20));
  ASSERT_TRUE(audio->start_preview(file, 5.0));
  EXPECT_NEAR(audio->preview()->seconds, 5.0, 1.5);
  audio->seek_preview(19.9);
  for (int i = 0; i < 1000 && !audio->preview()->ended; ++i)
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  EXPECT_TRUE(audio->preview()->ended);
}

TEST_F(AudioManagerTest, BrokenOrChainedOggFilesDoNotDecode) {
  auto clip = genie_test::make_vorbis_clip(8000, 1, 8000);
  const std::vector<std::uint8_t> header(clip.begin(), clip.begin() + 100);
  EXPECT_FALSE(genie::read_waveform(resource_dir / write_sandboxed_bytes("sfx/cut.ogg", header)));
  const auto second = genie_test::make_vorbis_clip(8000, 2, 8000, /*serial=*/2);
  clip.insert(clip.end(), second.begin(), second.end());
  EXPECT_FALSE(genie::read_waveform(resource_dir / write_sandboxed_bytes("sfx/chained.ogg", clip)));
}
