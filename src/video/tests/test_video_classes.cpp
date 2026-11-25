// MIT License © 2026 Binary Dice Games
// Tests for video_asset and video_component -- the plain-data classes of
// genie's video subsystem (spec/16_video/DESIGN.md). video_manager's own
// behavior is tested separately in test_video_manager.cpp -- mirrors
// src/audio/tests/test_audio_classes.cpp's exact split for the audio subsystem.
#include <gtest/gtest.h>

#include "src/assets/asset_manager.hpp"
#include "src/assets/video_asset.hpp"
#include "src/scene/video_component.hpp"
#include "src/server/genie_registry.hpp"

#include <context/context.hpp>

#include <atomic>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>

using namespace bdg::bison;

namespace genie = bdg::genie;
namespace wish = bdg::wish;
namespace bison = bdg::bison;

namespace {

class VideoClassesTest : public ::testing::Test {
 protected:
  void SetUp() override { genie::register_engine_classes(); }
};

// One session's worth of state, mirroring test_audio_classes.cpp's
// AudioSourceTest -- needed by the video_component tests below, which
// resolve a real asset_manager cache entry.
struct VideoComponentTest : public ::testing::Test {
  wish::sync_context_ptr sync_sess;
  genie::asset_manager_ptr manager;
  std::filesystem::path resource_dir;

  void SetUp() override {
    genie::register_engine_classes();
    static std::atomic<uint32_t> next_id{1};
    sync_sess = std::make_shared<wish::sync_context>(
        std::in_place, std::make_unique<wish::context>(bison::key_t{next_id.fetch_add(1)}));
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

std::string make_mp4() {
  // A minimal ISO base media file box header: 4-byte size (unchecked by
  // video_asset), then the "ftyp" box type at offset 4.
  std::string out(4, '\0');
  out += "ftypisom";
  return out;
}

} // namespace

// ── video_asset ───────────────────────────────────────────────────────────────

TEST_F(VideoClassesTest, VideoAssetHasStringPathField) {
  auto video = dynamic::instantiate<genie::video_asset>("genie"_key, "VideoAsset"_key);
  ASSERT_NE(video, nullptr);
  EXPECT_TRUE((*video)["path"_key].is<std::string>());
}

TEST_F(VideoClassesTest, VideoAssetClonePreservesConcreteType) {
  auto video = dynamic::instantiate<genie::video_asset>("genie"_key, "VideoAsset"_key);
  (*video)["path"_key] = std::string{"video/intro.mp4"};

  dynamic_ptr cloned = video->clone_ptr();
  auto* cloned_video = dynamic_cast<genie::video_asset*>(cloned.get());
  ASSERT_NE(cloned_video, nullptr);
  EXPECT_EQ((*cloned_video)["path"_key].as<std::string>(), "video/intro.mp4");
}

TEST_F(VideoClassesTest, LoadContentsAcceptsAnMp4File) {
  auto video = dynamic::instantiate<genie::video_asset>("genie"_key, "VideoAsset"_key);
  auto path = std::filesystem::temp_directory_path() / "genie_video_asset_test.mp4";
  {
    std::ofstream out(path, std::ios::binary);
    auto mp4 = make_mp4();
    out.write(mp4.data(), static_cast<std::streamsize>(mp4.size()));
  }
  EXPECT_TRUE(video->load_contents(path));
  std::filesystem::remove(path);
}

TEST_F(VideoClassesTest, LoadContentsAcceptsAWebmFile) {
  auto video = dynamic::instantiate<genie::video_asset>("genie"_key, "VideoAsset"_key);
  auto path = std::filesystem::temp_directory_path() / "genie_video_asset_test.webm";
  {
    std::ofstream out(path, std::ios::binary);
    unsigned char bytes[8] = {0x1A, 0x45, 0xDF, 0xA3, 0x00, 0x00, 0x00, 0x00};
    out.write(reinterpret_cast<char*>(bytes), sizeof(bytes));
  }
  EXPECT_TRUE(video->load_contents(path));
  std::filesystem::remove(path);
}

TEST_F(VideoClassesTest, LoadContentsAcceptsAnOggFile) {
  auto video = dynamic::instantiate<genie::video_asset>("genie"_key, "VideoAsset"_key);
  auto path = std::filesystem::temp_directory_path() / "genie_video_asset_test.ogv";
  {
    std::ofstream out(path, std::ios::binary);
    std::string ogg = "OggS" + std::string(4, '\0');
    out.write(ogg.data(), static_cast<std::streamsize>(ogg.size()));
  }
  EXPECT_TRUE(video->load_contents(path));
  std::filesystem::remove(path);
}

TEST_F(VideoClassesTest, LoadContentsAcceptsAnAviFile) {
  auto video = dynamic::instantiate<genie::video_asset>("genie"_key, "VideoAsset"_key);
  auto path = std::filesystem::temp_directory_path() / "genie_video_asset_test.avi";
  {
    std::ofstream out(path, std::ios::binary);
    std::string avi = "RIFF" + std::string(4, '\0') + "AVI ";
    out.write(avi.data(), static_cast<std::streamsize>(avi.size()));
  }
  EXPECT_TRUE(video->load_contents(path));
  std::filesystem::remove(path);
}

TEST_F(VideoClassesTest, LoadContentsRejectsGarbageOrEmptyFiles) {
  auto video = dynamic::instantiate<genie::video_asset>("genie"_key, "VideoAsset"_key);

  auto garbage_path = std::filesystem::temp_directory_path() / "genie_video_asset_test_garbage.bin";
  {
    std::ofstream out(garbage_path, std::ios::binary);
    out << "this is not a video file";
  }
  EXPECT_FALSE(video->load_contents(garbage_path));
  std::filesystem::remove(garbage_path);

  auto empty_path = std::filesystem::temp_directory_path() / "genie_video_asset_test_empty.bin";
  { std::ofstream out(empty_path, std::ios::binary); }
  EXPECT_FALSE(video->load_contents(empty_path));
  std::filesystem::remove(empty_path);
}

// ── video_component ───────────────────────────────────────────────────────────

TEST_F(VideoClassesTest, VideoComponentFieldDefaults) {
  auto comp = dynamic::instantiate<genie::video_component>("genie"_key, "VideoComponent"_key);
  ASSERT_NE(comp, nullptr);
  EXPECT_EQ((*comp)["video_name"_key].as<std::string>(), "");
  EXPECT_FALSE((*comp)["loop"_key].as<bool>());
  EXPECT_FALSE((*comp)["autoplay"_key].as<bool>());
  EXPECT_FLOAT_EQ((*comp)["volume"_key].as<float>(), 1.0f);
  EXPECT_FALSE((*comp)["muted"_key].as<bool>());
  EXPECT_EQ((*comp)["attenuation_model"_key].as<bison::key_t>().id, "Inverse"_key.id);
  EXPECT_FLOAT_EQ((*comp)["min_distance"_key].as<float>(), 1.0f);
  EXPECT_FLOAT_EQ((*comp)["max_distance"_key].as<float>(), 1000.0f);
  EXPECT_EQ((*comp)["channel_layout"_key].as<bison::key_t>().id, "None"_key.id);
  EXPECT_EQ((*comp)["play_state"_key].as<bison::key_t>().id, "stopped"_key.id);
  EXPECT_EQ((*comp)["play_request_id"_key].as<std::int32_t>(), 0);

  EXPECT_FALSE(comp->loop());
  EXPECT_FALSE(comp->autoplay());
  EXPECT_FLOAT_EQ(comp->volume(), 1.0f);
  EXPECT_FALSE(comp->muted());
  EXPECT_EQ(comp->attenuation_model().id, "Inverse"_key.id);
  EXPECT_FLOAT_EQ(comp->min_distance(), 1.0f);
  EXPECT_FLOAT_EQ(comp->max_distance(), 1000.0f);
  EXPECT_EQ(comp->channel_layout().id, "None"_key.id);
  EXPECT_EQ(comp->play_state().id, "stopped"_key.id);
  EXPECT_EQ(comp->play_request_id(), 0);
}

TEST_F(VideoClassesTest, VideoComponentCachedAccessorsSurviveWritesAfterFirstRead) {
  auto comp = dynamic::instantiate<genie::video_component>("genie"_key, "VideoComponent"_key);
  // Warm every cached field* -- mirrors video_manager::start_or_update_track()'s
  // own read order -- before writing through a plain field.
  EXPECT_FALSE(comp->loop());
  EXPECT_FALSE(comp->autoplay());
  EXPECT_FLOAT_EQ(comp->volume(), 1.0f);
  EXPECT_FALSE(comp->muted());
  EXPECT_EQ(comp->attenuation_model().id, "Inverse"_key.id);
  EXPECT_FLOAT_EQ(comp->min_distance(), 1.0f);
  EXPECT_FLOAT_EQ(comp->max_distance(), 1000.0f);
  EXPECT_EQ(comp->channel_layout().id, "None"_key.id);

  (*comp)["loop"_key] = true;
  (*comp)["autoplay"_key] = true;
  (*comp)["volume"_key] = 0.2f;
  (*comp)["muted"_key] = true;
  (*comp)["attenuation_model"_key] = "Exponential"_key;
  (*comp)["min_distance"_key] = 2.0f;
  (*comp)["max_distance"_key] = 20.0f;
  (*comp)["channel_layout"_key] = "Grid2x2"_key;

  EXPECT_TRUE(comp->loop());
  EXPECT_TRUE(comp->autoplay());
  EXPECT_FLOAT_EQ(comp->volume(), 0.2f);
  EXPECT_TRUE(comp->muted());
  EXPECT_EQ(comp->attenuation_model().id, "Exponential"_key.id);
  EXPECT_FLOAT_EQ(comp->min_distance(), 2.0f);
  EXPECT_FLOAT_EQ(comp->max_distance(), 20.0f);
  EXPECT_EQ(comp->channel_layout().id, "Grid2x2"_key.id);
}

TEST_F(VideoClassesTest, VideoComponentClonePreservesConcreteTypeAndFields) {
  auto comp = dynamic::instantiate<genie::video_component>("genie"_key, "VideoComponent"_key);
  comp->set_video_name("clips/intro.mp4");
  (*comp)["loop"_key] = true;
  (*comp)["channel_layout"_key] = "Grid2x2"_key;

  dynamic_ptr cloned = comp->clone_ptr();
  auto* cloned_comp = dynamic_cast<genie::video_component*>(cloned.get());
  ASSERT_NE(cloned_comp, nullptr);
  EXPECT_EQ((*cloned_comp)["video_name"_key].as<std::string>(), "clips/intro.mp4");
  EXPECT_TRUE((*cloned_comp)["loop"_key].as<bool>());
  EXPECT_EQ((*cloned_comp)["channel_layout"_key].as<bison::key_t>().id, "Grid2x2"_key.id);
}

TEST_F(VideoClassesTest, PlayPauseStopDriveExpectedPlayState) {
  auto comp = dynamic::instantiate<genie::video_component>("genie"_key, "VideoComponent"_key);

  comp->play();
  EXPECT_EQ((*comp)["play_state"_key].as<bison::key_t>().id, "playing"_key.id);
  EXPECT_EQ((*comp)["play_request_id"_key].as<std::int32_t>(), 1);

  comp->pause();
  EXPECT_EQ((*comp)["play_state"_key].as<bison::key_t>().id, "paused"_key.id);

  comp->stop();
  EXPECT_EQ((*comp)["play_state"_key].as<bison::key_t>().id, "stopped"_key.id);
}

TEST_F(VideoClassesTest, RepeatedPlayCallsKeepBumpingTheRequestId) {
  auto comp = dynamic::instantiate<genie::video_component>("genie"_key, "VideoComponent"_key);
  comp->play();
  comp->play();
  comp->play();
  EXPECT_EQ((*comp)["play_request_id"_key].as<std::int32_t>(), 3);
  EXPECT_EQ((*comp)["play_state"_key].as<bison::key_t>().id, "playing"_key.id);
}

TEST_F(VideoComponentTest, ResolvedVideoIsNullWhenNameIsEmpty) {
  auto comp = dynamic::instantiate<genie::video_component>("genie"_key, "VideoComponent"_key);
  ASSERT_NE(comp, nullptr);
  // Never calls asset_manager::find(): resolved_video() must short-circuit
  // on an empty name before touching manager.
  EXPECT_EQ(comp->resolved_video(*manager), nullptr);
}

TEST_F(VideoComponentTest, TwoComponentsWithTheSameNameShareTheResolvedVideo) {
  auto path = write_sandboxed_file("clips/hit.mp4", make_mp4());
  auto video = manager->load(path, "VideoAsset"_key);
  ASSERT_NE(video, nullptr);

  auto comp_a = dynamic::instantiate<genie::video_component>("genie"_key, "VideoComponent"_key);
  auto comp_b = dynamic::instantiate<genie::video_component>("genie"_key, "VideoComponent"_key);
  comp_a->set_video_name(path);
  comp_b->set_video_name(path);

  auto* resolved_a = comp_a->resolved_video(*manager);
  auto* resolved_b = comp_b->resolved_video(*manager);
  ASSERT_NE(resolved_a, nullptr);
  EXPECT_EQ(resolved_a, resolved_b);
  EXPECT_EQ(resolved_a, video.get());
}

TEST_F(VideoComponentTest, SetVideoNameInvalidatesTheCache) {
  auto path_a = write_sandboxed_file("clips/a.mp4", make_mp4());
  auto path_b = write_sandboxed_file("clips/b.mp4", make_mp4());
  manager->load(path_a, "VideoAsset"_key);
  auto second = manager->load(path_b, "VideoAsset"_key);

  auto comp = dynamic::instantiate<genie::video_component>("genie"_key, "VideoComponent"_key);
  comp->set_video_name(path_a);
  ASSERT_NE(comp->resolved_video(*manager), nullptr);

  comp->set_video_name(path_b);
  EXPECT_EQ(comp->resolved_video(*manager), second.get());
}

// Drives set_video_name() purely through dynamic::call() -- the same
// generic path a future C ABI (step 12) will use
// (spec/18_architecture_migration/PLAN.md step 7).
TEST_F(VideoComponentTest, SetVideoNameReachableViaGenericBisonDispatch) {
  auto path_a = write_sandboxed_file("clips/a.mp4", make_mp4());
  manager->load(path_a, "VideoAsset"_key);

  auto comp = dynamic::instantiate<genie::video_component>("genie"_key, "VideoComponent"_key);
  dynamic& comp_dyn = *comp;
  dynamic params;
  params["name"_key] = path_a;
  comp_dyn.call("set_video_name"_key, params);

  EXPECT_EQ((*comp)["video_name"_key].as<std::string>(), path_a);
  EXPECT_NE(comp->resolved_video(*manager), nullptr);
}
