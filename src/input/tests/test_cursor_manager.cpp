// MIT License © 2026 Binary Dice Games
#include <gtest/gtest.h>

#include "src/assets/asset_manager.hpp"
#include "src/baked/baked_file.hpp"
#include "src/config/config.hpp"
#include "src/input/cursor_manager.hpp"
#include "src/server/genie_registry.hpp"

#include <context/context.hpp>

#include <filesystem>

using namespace std::chrono_literals;
namespace genie = bdg::genie;
namespace wish = bdg::wish;

namespace {

class CursorManagerTest : public ::testing::Test {
 protected:
  void SetUp() override {
    genie::register_engine_classes();
    sync_ = std::make_shared<wish::sync_context>(
        std::in_place, std::make_unique<wish::context>(bdg::bison::rmi::shared::generate_id()));
    res_ = wish::context_wlock{*sync_}->resource_dir;
    assets_ = genie::asset_manager::instantiate(res_, sync_);
    cursors_ = genie::cursor_manager::instantiate(assets_);
    write("wait.cursor", 2);
    write("hand.cursor", 1);
  }

  void write(const std::string& path, int frames) {
    genie::baked::cursor_data data;
    data.width = data.height = 1;
    data.frame_rate = 10.0f;
    data.frames.assign(static_cast<size_t>(frames), std::string(4, '\1'));
    std::string error;
    ASSERT_TRUE(genie::baked::write_file(res_ / path, genie::baked::encode_cursor(data), error)) << error;
  }

  /// Set @p path with its file loaded, as after a short wait.
  void set(const std::string& path) {
    assets_->load_sync(path, bdg::bison::key_t{"CursorAsset"});
    cursors_->set_cursor(path);
  }

  std::shared_ptr<wish::sync_context> sync_;
  std::filesystem::path res_;
  std::shared_ptr<genie::asset_manager> assets_;
  genie::cursor_manager_ptr cursors_;
  genie::cursor_manager::clock::time_point now_ = genie::cursor_manager::clock::now();
};

} // namespace

TEST_F(CursorManagerTest, StartsWithTheSystemCursor) {
  EXPECT_FALSE(cursors_->image(now_).custom());
  EXPECT_EQ(cursors_->cursor(), "");
}

TEST_F(CursorManagerTest, AnimationStartsWhenTheCursorFirstShows) {
  set("wait.cursor");
  EXPECT_EQ(cursors_->image(now_ + 10s).frame, 0u);
  EXPECT_EQ(cursors_->image(now_ + 10s + 150ms).frame, 1u);
  cursors_->set_cursor("wait.cursor"); // the current one: goes on
  EXPECT_EQ(cursors_->image(now_ + 10s + 160ms).frame, 1u);
}

TEST_F(CursorManagerTest, ResetGivesTheSystemCursorBack) {
  set("hand.cursor");
  ASSERT_TRUE(cursors_->image(now_).data);
  cursors_->set_cursor("");
  EXPECT_FALSE(cursors_->image(now_).custom());
}

TEST_F(CursorManagerTest, AMissingFileKeepsShowingTheLastCursor) {
  set("hand.cursor");
  const auto hand = cursors_->image(now_).data;
  cursors_->set_cursor("none.cursor");
  EXPECT_EQ(cursors_->image(now_).data, hand);
  EXPECT_THROW(cursors_->set_cursor("../none.cursor"), std::runtime_error);
}

TEST_F(CursorManagerTest, TheModeIsKeptApartFromTheCursor) {
  cursors_->set_mode(genie::cursor_mode::none);
  EXPECT_TRUE(cursors_->image(now_).custom());
  set("hand.cursor");
  EXPECT_EQ(cursors_->image(now_).mode, genie::cursor_mode::none);
  cursors_->set_mode(genie::cursor_mode::sprite);
  EXPECT_TRUE(cursors_->image(now_).in_picture());
  cursors_->reset_cursor(); // no picture to draw: the system's shows
  EXPECT_FALSE(cursors_->image(now_).in_picture());
  EXPECT_FALSE(cursors_->image(now_).custom());
  EXPECT_EQ(cursors_->mode(), genie::cursor_mode::sprite);
}

TEST_F(CursorManagerTest, TheProjectChoosesTheModeAGameStartsWith) {
  EXPECT_EQ(cursors_->mode(), genie::cursor_mode::system);
  const auto project = [](const char* mode) {
    genie::config::load_layers({bdg::bison::extensions::from_json(
        std::string{R"({"cursor": {"mode": ")"} + mode + R"("}})")});
  };
  project("Sprite");
  EXPECT_EQ(cursors_->mode(), genie::cursor_mode::sprite);
  cursors_->set_mode(genie::cursor_mode::none);
  EXPECT_EQ(cursors_->mode(), genie::cursor_mode::none);
  cursors_->reset();
  EXPECT_EQ(cursors_->mode(), genie::cursor_mode::sprite);
  project("Bent"); // no such mode
  EXPECT_EQ(cursors_->mode(), genie::cursor_mode::system);
  genie::config::load_layers({});
}
