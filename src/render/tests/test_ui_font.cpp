// MIT License © 2026 Binary Dice Games
//
// The UI's default font (ui_font.hpp). Needs an ImGui context, no window.
#include <gtest/gtest.h>

#include "src/render/ui_font.hpp"

#include <imgui.h>

#include <string>

namespace genie = bdg::genie;

TEST(UiFontTest, EmbeddedFontBecomesTheDefaultAtTheRequestedSize) {
  ImGui::CreateContext();
  ImFont* font = genie::add_ui_font(20.0f);
  ASSERT_NE(font, nullptr);

  ImFontAtlas* atlas = ImGui::GetIO().Fonts;
  EXPECT_EQ(atlas->Fonts[0], font);
  // Not the fallback, which is named after ImGui's built-in font.
  ASSERT_EQ(atlas->Sources.Size, 1);
  EXPECT_EQ(std::string{atlas->Sources[0].Name}, "fonts/default.ttf");
  EXPECT_FLOAT_EQ(font->LegacySize, 20.0f);

  // Accented and non-ASCII text the editor shows has glyphs.
  EXPECT_TRUE(font->IsGlyphInFont(ImWchar{0x00E9})); // e acute
  EXPECT_TRUE(font->IsGlyphInFont(ImWchar{0x00B7})); // middle dot
  ImGui::DestroyContext();
}
