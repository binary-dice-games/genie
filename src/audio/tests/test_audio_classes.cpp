// MIT License © 2026 Binary Dice Games
// Tests for sound_asset, audio_source, and audio_listener -- the plain-data
// classes of genie's audio subsystem (spec/10_audio/DESIGN.md). audio_manager's
// own behavior is tested separately in test_audio_manager.cpp.
#ifndef _USE_MATH_DEFINES
#define _USE_MATH_DEFINES // M_PI on MSVC
#endif

#include <gtest/gtest.h>

#include "src/assets/asset_manager.hpp"
#include "src/assets/sound_asset.hpp"
#include "src/audio/tests/sound_test_clips.hpp"
#include "src/audio/tests/test_support.hpp"
#include "src/math/transform2d.hpp"
#include "src/scene/audio_listener.hpp"
#include "src/scene/audio_source.hpp"
#include "src/scene/light_component.hpp"
#include "src/server/genie_registry.hpp"

#include <context/context.hpp>

#include <cmath>
#include <fstream>
#include <memory>
#include <string>

using namespace bdg::bison;

namespace genie = bdg::genie;
namespace wish = bdg::wish;
namespace bison = bdg::bison;

namespace {

class AudioClassesTest : public ::testing::Test {
 protected:
  void SetUp() override { genie::register_engine_classes(); }
};

// One session's worth of state, mirroring src/scene/tests/test_scene_classes.cpp's
// TextComponentTest -- needed by the audio_source tests below, which
// resolve a real asset_manager cache entry.
struct AudioSourceTest : public ::testing::Test {
  wish::sync_context_ptr sync_sess;
  genie::asset_manager_ptr manager;
  std::filesystem::path resource_dir;

  void SetUp() override {
    genie::register_engine_classes();
    // Process-unique id, so parallel ctest processes never share (and
    // delete) the same resource_dir -- see audio_test::unique_session_id().
    sync_sess = std::make_shared<wish::sync_context>(
        std::in_place, std::make_unique<wish::context>(bison::key_t{genie::audio_test::unique_session_id()}));
    resource_dir = wish::context_wlock{*sync_sess}->resource_dir;
    manager = genie::asset_manager::instantiate(resource_dir, sync_sess);
  }

  std::string write_sandboxed_file(const std::string& rel_path, const std::string& contents) {
    auto full = resource_dir / rel_path;
    std::filesystem::create_directories(full.parent_path());
    std::ofstream out(full, std::ios::binary);
    out.write(contents.data(), static_cast<std::streamsize>(contents.size()));
    return rel_path;
  }
};

std::string make_wav() {
  std::string out = "RIFF";
  out += std::string(4, '\0'); // chunk size, unchecked by sound_asset
  out += "WAVE";
  return out;
}

} // namespace

// ── sound_asset ───────────────────────────────────────────────────────────────

TEST_F(AudioClassesTest, SoundAssetHasStringPathField) {
  auto sound = dynamic::instantiate<genie::sound_asset>("genie"_key, "SoundAsset"_key);
  ASSERT_NE(sound, nullptr);
  EXPECT_TRUE((*sound)["path"_key].is<std::string>());
}

TEST_F(AudioClassesTest, SoundAssetClonePreservesConcreteType) {
  auto sound = dynamic::instantiate<genie::sound_asset>("genie"_key, "SoundAsset"_key);
  (*sound)["path"_key] = std::string{"audio/theme.wav"};

  dynamic_ptr cloned = sound->clone_ptr();
  auto* cloned_sound = dynamic_cast<genie::sound_asset*>(cloned.get());
  ASSERT_NE(cloned_sound, nullptr);
  EXPECT_EQ((*cloned_sound)["path"_key].as<std::string>(), "audio/theme.wav");
}

TEST_F(AudioClassesTest, LoadContentsAcceptsAWavFile) {
  auto sound = dynamic::instantiate<genie::sound_asset>("genie"_key, "SoundAsset"_key);
  auto path = std::filesystem::temp_directory_path() / "genie_sound_asset_test.wav";
  {
    std::ofstream out(path, std::ios::binary);
    auto wav = make_wav();
    out.write(wav.data(), static_cast<std::streamsize>(wav.size()));
  }
  EXPECT_TRUE(sound->load_contents(path));
  std::filesystem::remove(path);
}

TEST_F(AudioClassesTest, LoadContentsAcceptsAFlacFile) {
  auto sound = dynamic::instantiate<genie::sound_asset>("genie"_key, "SoundAsset"_key);
  auto path = std::filesystem::temp_directory_path() / "genie_sound_asset_test.flac";
  {
    std::ofstream out(path, std::ios::binary);
    std::string flac = "fLaC" + std::string(8, '\0');
    out.write(flac.data(), static_cast<std::streamsize>(flac.size()));
  }
  EXPECT_TRUE(sound->load_contents(path));
  std::filesystem::remove(path);
}

TEST_F(AudioClassesTest, LoadContentsAcceptsAnId3TaggedMp3File) {
  auto sound = dynamic::instantiate<genie::sound_asset>("genie"_key, "SoundAsset"_key);
  auto path = std::filesystem::temp_directory_path() / "genie_sound_asset_test_id3.mp3";
  {
    std::ofstream out(path, std::ios::binary);
    std::string mp3 = "ID3" + std::string(9, '\0');
    out.write(mp3.data(), static_cast<std::streamsize>(mp3.size()));
  }
  EXPECT_TRUE(sound->load_contents(path));
  std::filesystem::remove(path);
}

TEST_F(AudioClassesTest, LoadContentsAcceptsABareMpegFrameSyncMp3File) {
  auto sound = dynamic::instantiate<genie::sound_asset>("genie"_key, "SoundAsset"_key);
  auto path = std::filesystem::temp_directory_path() / "genie_sound_asset_test_sync.mp3";
  {
    std::ofstream out(path, std::ios::binary);
    unsigned char bytes[4] = {0xFF, 0xFB, 0x90, 0x00};
    out.write(reinterpret_cast<char*>(bytes), sizeof(bytes));
  }
  EXPECT_TRUE(sound->load_contents(path));
  std::filesystem::remove(path);
}

TEST_F(AudioClassesTest, LoadContentsAcceptsOggOnlyWithVorbisInIt) {
  auto sound = dynamic::instantiate<genie::sound_asset>("genie"_key, "SoundAsset"_key);
  auto path = std::filesystem::temp_directory_path() / "genie_sound_asset_test.ogg";
  std::vector<std::uint8_t> ogg = genie_test::make_vorbis_clip(8000, 1, 800);
  ASSERT_GT(ogg.size(), 36u);
  const auto write = [&] {
    std::ofstream out(path, std::ios::binary);
    out.write(reinterpret_cast<const char*>(ogg.data()), static_cast<std::streamsize>(ogg.size()));
  };
  write();
  EXPECT_TRUE(sound->load_contents(path));
  const std::string opus = "OpusHead"; // Opus shares the container
  std::copy(opus.begin(), opus.end(), ogg.begin() + 28);
  write();
  EXPECT_FALSE(sound->load_contents(path));
  std::filesystem::remove(path);
}

TEST_F(AudioClassesTest, LoadContentsRejectsGarbageOrEmptyFiles) {
  auto sound = dynamic::instantiate<genie::sound_asset>("genie"_key, "SoundAsset"_key);

  auto garbage_path = std::filesystem::temp_directory_path() / "genie_sound_asset_test_garbage.bin";
  {
    std::ofstream out(garbage_path, std::ios::binary);
    out << "this is not an audio file";
  }
  EXPECT_FALSE(sound->load_contents(garbage_path));
  std::filesystem::remove(garbage_path);

  auto empty_path = std::filesystem::temp_directory_path() / "genie_sound_asset_test_empty.bin";
  { std::ofstream out(empty_path, std::ios::binary); }
  EXPECT_FALSE(sound->load_contents(empty_path));
  std::filesystem::remove(empty_path);
}

// ── audio_source ──────────────────────────────────────────────────────────────

TEST_F(AudioClassesTest, AudioSourceFieldDefaults) {
  auto src = dynamic::instantiate<genie::audio_source>("genie"_key, "AudioSourceComponent"_key);
  ASSERT_NE(src, nullptr);
  EXPECT_EQ((*src)["sound_name"_key].as<std::string>(), "");
  EXPECT_FLOAT_EQ((*src)["volume"_key].as<float>(), 1.0f);
  EXPECT_FALSE((*src)["loop"_key].as<bool>());
  EXPECT_FALSE((*src)["autoplay"_key].as<bool>());
  EXPECT_EQ((*src)["attenuation_model"_key].as<bison::key_t>().id, "Inverse"_key.id);
  EXPECT_FLOAT_EQ((*src)["min_distance"_key].as<float>(), 1.0f);
  EXPECT_FLOAT_EQ((*src)["max_distance"_key].as<float>(), 1000.0f);
  EXPECT_EQ((*src)["play_state"_key].as<bison::key_t>().id, "stopped"_key.id);
  EXPECT_EQ((*src)["play_request_id"_key].as<std::int32_t>(), 0);

  EXPECT_FLOAT_EQ(src->volume(), 1.0f);
  EXPECT_FALSE(src->loop());
  EXPECT_FALSE(src->autoplay());
  EXPECT_EQ(src->attenuation_model().id, "Inverse"_key.id);
  EXPECT_FLOAT_EQ(src->min_distance(), 1.0f);
  EXPECT_FLOAT_EQ(src->max_distance(), 1000.0f);
  EXPECT_EQ(src->play_state().id, "stopped"_key.id);
  EXPECT_EQ(src->play_request_id(), 0);
}

TEST_F(AudioClassesTest, AudioSourceCachedAccessorsSurviveWritesAfterFirstRead) {
  auto src = dynamic::instantiate<genie::audio_source>("genie"_key, "AudioSourceComponent"_key);
  // Warm every cached field* -- mirrors audio_manager::start_or_update_source()'s
  // own read order -- before writing through a plain field.
  EXPECT_FLOAT_EQ(src->volume(), 1.0f);
  EXPECT_FALSE(src->loop());
  EXPECT_FALSE(src->autoplay());
  EXPECT_EQ(src->attenuation_model().id, "Inverse"_key.id);
  EXPECT_FLOAT_EQ(src->min_distance(), 1.0f);
  EXPECT_FLOAT_EQ(src->max_distance(), 1000.0f);

  (*src)["volume"_key] = 0.3f;
  (*src)["loop"_key] = true;
  (*src)["autoplay"_key] = true;
  (*src)["attenuation_model"_key] = "Linear"_key;
  (*src)["min_distance"_key] = 5.0f;
  (*src)["max_distance"_key] = 50.0f;

  EXPECT_FLOAT_EQ(src->volume(), 0.3f);
  EXPECT_TRUE(src->loop());
  EXPECT_TRUE(src->autoplay());
  EXPECT_EQ(src->attenuation_model().id, "Linear"_key.id);
  EXPECT_FLOAT_EQ(src->min_distance(), 5.0f);
  EXPECT_FLOAT_EQ(src->max_distance(), 50.0f);
}

TEST_F(AudioClassesTest, AudioSourceClonePreservesConcreteTypeAndFields) {
  auto src = dynamic::instantiate<genie::audio_source>("genie"_key, "AudioSourceComponent"_key);
  src->set_sound_name("sfx/explosion.wav");
  (*src)["volume"_key] = 0.5f;
  (*src)["loop"_key] = true;

  dynamic_ptr cloned = src->clone_ptr();
  auto* cloned_src = dynamic_cast<genie::audio_source*>(cloned.get());
  ASSERT_NE(cloned_src, nullptr);
  EXPECT_EQ((*cloned_src)["sound_name"_key].as<std::string>(), "sfx/explosion.wav");
  EXPECT_FLOAT_EQ((*cloned_src)["volume"_key].as<float>(), 0.5f);
  EXPECT_TRUE((*cloned_src)["loop"_key].as<bool>());
}

TEST_F(AudioClassesTest, PlayPauseStopDriveExpectedPlayState) {
  auto src = dynamic::instantiate<genie::audio_source>("genie"_key, "AudioSourceComponent"_key);

  src->play();
  EXPECT_EQ((*src)["play_state"_key].as<bison::key_t>().id, "playing"_key.id);
  EXPECT_EQ((*src)["play_request_id"_key].as<std::int32_t>(), 1);

  src->pause();
  EXPECT_EQ((*src)["play_state"_key].as<bison::key_t>().id, "paused"_key.id);

  src->stop();
  EXPECT_EQ((*src)["play_state"_key].as<bison::key_t>().id, "stopped"_key.id);
}

TEST_F(AudioClassesTest, RepeatedPlayCallsKeepBumpingTheRequestId) {
  auto src = dynamic::instantiate<genie::audio_source>("genie"_key, "AudioSourceComponent"_key);
  src->play();
  src->play();
  src->play();
  // Proves "restart an already-playing sound" is distinguishable at the
  // field level, ahead of audio_manager actually consuming it.
  EXPECT_EQ((*src)["play_request_id"_key].as<std::int32_t>(), 3);
  EXPECT_EQ((*src)["play_state"_key].as<bison::key_t>().id, "playing"_key.id);
}

TEST_F(AudioSourceTest, ResolvedSoundIsNullWhenNameIsEmpty) {
  auto src = dynamic::instantiate<genie::audio_source>("genie"_key, "AudioSourceComponent"_key);
  ASSERT_NE(src, nullptr);
  // Never calls asset_manager::find(): resolved_sound() must short-circuit
  // on an empty name before touching manager.
  EXPECT_EQ(src->resolved_sound(*manager), nullptr);
}

TEST_F(AudioSourceTest, TwoComponentsWithTheSameNameShareTheResolvedSound) {
  auto path = write_sandboxed_file("sfx/hit.wav", make_wav());
  auto sound = manager->load(path, "SoundAsset"_key);
  ASSERT_NE(sound, nullptr);

  auto src_a = dynamic::instantiate<genie::audio_source>("genie"_key, "AudioSourceComponent"_key);
  auto src_b = dynamic::instantiate<genie::audio_source>("genie"_key, "AudioSourceComponent"_key);
  src_a->set_sound_name(path);
  src_b->set_sound_name(path);

  auto* resolved_a = src_a->resolved_sound(*manager);
  auto* resolved_b = src_b->resolved_sound(*manager);
  ASSERT_NE(resolved_a, nullptr);
  EXPECT_EQ(resolved_a, resolved_b);
  EXPECT_EQ(resolved_a, sound.get());
}

TEST_F(AudioSourceTest, SetSoundNameInvalidatesTheCache) {
  auto path_a = write_sandboxed_file("sfx/a.wav", make_wav());
  auto path_b = write_sandboxed_file("sfx/b.wav", make_wav());
  manager->load(path_a, "SoundAsset"_key);
  auto second = manager->load(path_b, "SoundAsset"_key);

  auto src = dynamic::instantiate<genie::audio_source>("genie"_key, "AudioSourceComponent"_key);
  src->set_sound_name(path_a);
  ASSERT_NE(src->resolved_sound(*manager), nullptr);

  src->set_sound_name(path_b);
  EXPECT_EQ(src->resolved_sound(*manager), second.get());
}

// Drives set_sound_name() purely through dynamic::call() -- the same
// generic path RMI and MCP use
// (spec/18_architecture_migration/PLAN.md step 7).
TEST_F(AudioSourceTest, SetSoundNameReachableViaGenericBisonDispatch) {
  auto path_a = write_sandboxed_file("sfx/a.wav", make_wav());
  manager->load(path_a, "SoundAsset"_key);

  auto src = dynamic::instantiate<genie::audio_source>("genie"_key, "AudioSourceComponent"_key);
  dynamic& src_dyn = *src;
  dynamic params;
  params["name"_key] = path_a;
  src_dyn.call("set_sound_name"_key, params);

  EXPECT_EQ((*src)["sound_name"_key].as<std::string>(), path_a);
  EXPECT_NE(src->resolved_sound(*manager), nullptr);
}

// ── audio_listener ────────────────────────────────────────────────────────────

TEST_F(AudioClassesTest, AudioListenerMasterVolumeDefaultsToOne) {
  auto listener = dynamic::instantiate<genie::audio_listener>("genie"_key, "AudioListenerComponent"_key);
  ASSERT_NE(listener, nullptr);
  EXPECT_FLOAT_EQ((*listener)["master_volume"_key].as<float>(), 1.0f);
  EXPECT_FLOAT_EQ(listener->master_volume(), 1.0f);
}

TEST_F(AudioClassesTest, AudioListenerMasterVolumeCachedAccessorSurvivesAWriteAfterFirstRead) {
  auto listener = dynamic::instantiate<genie::audio_listener>("genie"_key, "AudioListenerComponent"_key);
  ASSERT_NE(listener, nullptr);
  EXPECT_FLOAT_EQ(listener->master_volume(), 1.0f); // Warm the cached field* before writing through it.
  (*listener)["master_volume"_key] = 0.5f;
  EXPECT_FLOAT_EQ(listener->master_volume(), 0.5f);
}

TEST_F(AudioClassesTest, AudioListenerClonePreservesConcreteTypeAndFields) {
  auto listener = dynamic::instantiate<genie::audio_listener>("genie"_key, "AudioListenerComponent"_key);
  (*listener)["master_volume"_key] = 0.25f;

  dynamic_ptr cloned = listener->clone_ptr();
  auto* cloned_listener = dynamic_cast<genie::audio_listener*>(cloned.get());
  ASSERT_NE(cloned_listener, nullptr);
  EXPECT_FLOAT_EQ((*cloned_listener)["master_volume"_key].as<float>(), 0.25f);
}

TEST_F(AudioClassesTest, ForwardAtIdentityPointsStraightDown) {
  genie::transform2d identity;
  auto fwd = genie::audio_listener::forward(identity);
  EXPECT_NEAR(fwd.x, 0.0f, 1e-5f);
  EXPECT_NEAR(fwd.y, -1.0f, 1e-5f);
}

TEST_F(AudioClassesTest, ForwardMatchesLightComponentsDirectionalDerivationAtNinetyDegrees) {
  // light_component derives a directional light's direction the same way:
  // world.apply_vector({0, -1}). Cross-checking against that exact formula
  // at a known rotation confirms audio_listener::forward() isn't a
  // divergent reimplementation.
  genie::transform2d world = genie::transform2d::from_trs({0.0f, 0.0f}, static_cast<float>(M_PI_2), {1.0f, 1.0f});
  auto fwd = genie::audio_listener::forward(world);
  auto expected = world.apply_vector({0.0f, -1.0f});
  EXPECT_NEAR(fwd.x, expected.x, 1e-5f);
  EXPECT_NEAR(fwd.y, expected.y, 1e-5f);
  // At a 90-degree rotation, {0,-1} should now point along +x.
  EXPECT_NEAR(fwd.x, 1.0f, 1e-4f);
  EXPECT_NEAR(fwd.y, 0.0f, 1e-4f);
}

TEST_F(AudioClassesTest, ForwardAtOneEightyDegreesPointsUp) {
  genie::transform2d world = genie::transform2d::from_trs({0.0f, 0.0f}, static_cast<float>(M_PI), {1.0f, 1.0f});
  auto fwd = genie::audio_listener::forward(world);
  EXPECT_NEAR(fwd.x, 0.0f, 1e-4f);
  EXPECT_NEAR(fwd.y, 1.0f, 1e-4f);
}
