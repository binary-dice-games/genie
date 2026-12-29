// MIT License © 2026 Binary Dice Games
/// @file test_sdl3_cursor.cpp
/// @brief The window's mouse cursor follows the game's (spec/12_input
///        "Mouse cursors"), without a display.
#include "src/render/sdl3_cursor.hpp"

#include <gtest/gtest.h>
#include <imgui.h>

namespace genie = bdg::genie;

namespace {

class Sdl3CursorTest : public ::testing::Test {
 protected:
  void SetUp() override {
    SDL_SetHintWithPriority(SDL_HINT_VIDEO_DRIVER, "dummy", SDL_HINT_OVERRIDE);
    if (!SDL_InitSubSystem(SDL_INIT_VIDEO))
      GTEST_SKIP() << "no dummy video driver: " << SDL_GetError();
    started_ = true;
    ImGui::CreateContext();
    system_ = SDL_GetCursor();
  }
  void TearDown() override {
    SDL_ResetHint(SDL_HINT_VIDEO_DRIVER);
    if (!started_)
      return;
    cursor_.release();
    ImGui::DestroyContext();
    SDL_QuitSubSystem(SDL_INIT_VIDEO);
  }

  static std::shared_ptr<const genie::baked::cursor_data> data(int frames) {
    genie::baked::cursor_data d;
    d.width = d.height = 2;
    d.frames.assign(static_cast<size_t>(frames), std::string(16, '\x7f'));
    return std::make_shared<const genie::baked::cursor_data>(std::move(d));
  }

  /// The window's cursor after a frame that asked for @p image.
  SDL_Cursor* frame(const genie::cursor_image& image) {
    cursor_.request(image);
    cursor_.apply();
    return SDL_GetCursor();
  }

  static bool imgui_may_change() {
    return !(ImGui::GetIO().ConfigFlags & ImGuiConfigFlags_NoMouseCursorChange);
  }

  bool started_ = false;
  SDL_Cursor* system_ = nullptr;
  genie::sdl3_cursor cursor_;
};

} // namespace

TEST_F(Sdl3CursorTest, EachFrameOfAnAnimationIsItsOwnCursor) {
  const auto wait = data(2);
  SDL_Cursor* first = frame({wait, 0});
  EXPECT_NE(first, system_);
  EXPECT_FALSE(imgui_may_change());
  SDL_Cursor* second = frame({wait, 1});
  EXPECT_NE(second, first);
  EXPECT_EQ(frame({wait, 0}), first); // made once
}

TEST_F(Sdl3CursorTest, AFrameWithoutARequestGivesTheCursorBack) {
  frame({data(1), 0});
  cursor_.apply();
  EXPECT_EQ(SDL_GetCursor(), system_);
  EXPECT_TRUE(imgui_may_change());
}

TEST_F(Sdl3CursorTest, HiddenCursorShowsAgainOutsideTheGame) {
  frame({nullptr, 0, genie::cursor_mode::none});
  EXPECT_FALSE(SDL_CursorVisible());
  cursor_.apply();
  EXPECT_TRUE(SDL_CursorVisible());
  EXPECT_EQ(SDL_GetCursor(), system_);
}

TEST_F(Sdl3CursorTest, ACursorInThePictureHidesTheWindows) {
  const auto hand = data(1);
  frame({hand, 0, genie::cursor_mode::sprite});
  EXPECT_FALSE(SDL_CursorVisible());
  EXPECT_NE(frame({hand, 0, genie::cursor_mode::system}), system_);
  EXPECT_TRUE(SDL_CursorVisible());
  frame({nullptr, 0, genie::cursor_mode::sprite}); // nothing to draw
  EXPECT_TRUE(SDL_CursorVisible());
  EXPECT_EQ(SDL_GetCursor(), system_);
}

TEST_F(Sdl3CursorTest, AnotherCursorReplacesTheFirst) {
  const SDL_Cursor* hand = frame({data(1), 0});
  const SDL_Cursor* wait = frame({data(2), 1});
  EXPECT_NE(wait, system_);
  EXPECT_NE(wait, hand);
  cursor_.release();
  EXPECT_EQ(SDL_GetCursor(), system_);
}
