// MIT License © 2026 Binary Dice Games
/// @file test_string_table_editor.cpp
/// @brief The Inspector's editor of localization strings
///        (spec/09_editor/DESIGN.md "Asset previews").
#include <gtest/gtest.h>

#include "src/assets/asset_manager.hpp"
#include "src/baked/baked_strings.hpp"
#include "src/editor/editor_manager.hpp"
#include "src/i18n/localization_manager.hpp"
#include "src/imgui/string_table_editor.hpp"
#include "src/server/genie_context.hpp"
#include "src/server/tests/genie_server_test_fixture.hpp"

#include <imgui.h>
#include <imgui/imgui_renderer.hpp>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

using namespace bdg::bison;
namespace fs = std::filesystem;
namespace genie = bdg::genie;
namespace wish = bdg::wish;
namespace test = bdg::genie::test;

namespace {

std::string read_text(const fs::path& file) {
  std::ifstream in(file, std::ios::binary);
  return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

void write_text(const fs::path& file, const std::string& text) {
  fs::create_directories(file.parent_path());
  std::ofstream(file, std::ios::binary) << text;
}

class StringTableEditorTest : public test::GenieSessionTest {
 protected:
  void SetUp() override {
    test::GenieSessionTest::SetUp();
    assets_ = ctx_->resource_dir / "sources";
    write_text(assets_ / "i18n/strings.meta", R"({"toolchain": "strings", "default_language": "en",
      "languages": [{"code": "en", "name": "English"}, {"code": "es", "name": "Espanol"}],
      "sources": [{"role": "en", "path": "en.lang"}, {"role": "es", "path": "es.lang"}]})");
    write_text(en(), "# Menu\nUI_PLAY = Play\nUI_QUIT = Quit\n");
    write_text(es(), "UI_PLAY = Jugar\n");
    ctx_->asset_manager->set_source_dir(assets_);
  }

  fs::path en() const { return assets_ / "i18n/en.lang"; }
  fs::path es() const { return assets_ / "i18n/es.lang"; }

  const std::vector<genie::string_table_editor::row>& rows_of(const std::string& path) {
    editor_.show(*ctx_, path);
    return editor_.rows();
  }

  fs::path assets_;
  genie::string_table_editor editor_;
};

TEST_F(StringTableEditorTest, ATranslationIsShownBesideTheDefaultLanguage) {
  const auto rows = rows_of("i18n/es.strings");
  ASSERT_EQ(rows.size(), 2u);
  EXPECT_EQ(rows[0].key, "UI_PLAY");
  EXPECT_EQ(rows[0].value, "Jugar");
  EXPECT_EQ(rows[0].base, "Play");
  EXPECT_EQ(rows[1].key, "UI_QUIT");
  EXPECT_FALSE(rows[1].value) << "not translated";
  EXPECT_EQ(rows[1].base, "Quit");
  EXPECT_TRUE(editor_.editable());
  EXPECT_EQ(editor_.languages().size(), 1u);
}

TEST_F(StringTableEditorTest, AnEditWritesTheSourceRebakesAndIsOneUndoStep) {
  rows_of("i18n/es.strings");
  const size_t steps = ctx_->editor_manager->undo_depth();
  editor_.set(*ctx_, "UI_PLAY", "Jugar");
  editor_.set(*ctx_, "UI_QUIT", "");
  EXPECT_EQ(ctx_->editor_manager->undo_depth(), steps) << "nothing changed";

  editor_.set(*ctx_, "UI_QUIT", "Salir\\nahora");
  EXPECT_EQ(ctx_->editor_manager->undo_depth(), steps + 1);
  EXPECT_EQ(read_text(es()), "UI_PLAY = Jugar\nUI_QUIT = Salir\\nahora\n");
  EXPECT_EQ(rows_of("i18n/es.strings")[1].value, "Salir\nahora");
  ctx_->localization_manager->set_language("es");
  EXPECT_EQ(ctx_->localization_manager->translate("$$UI_QUIT"), "Salir\nahora") << "baked and reloaded";

  ASSERT_TRUE(ctx_->editor_manager->undo(*ctx_));
  EXPECT_EQ(read_text(es()), "UI_PLAY = Jugar\n");
  EXPECT_FALSE(rows_of("i18n/es.strings")[1].value);
}

TEST_F(StringTableEditorTest, AddingNeedsANewValidKey) {
  rows_of("i18n/en.strings");
  EXPECT_NE(editor_.add(*ctx_, "", "x"), "");
  EXPECT_NE(editor_.add(*ctx_, "UI PLAY", "x"), "");
  EXPECT_NE(editor_.add(*ctx_, "UI_PLAY", "x"), "") << "it exists";
  EXPECT_EQ(read_text(en()), "# Menu\nUI_PLAY = Play\nUI_QUIT = Quit\n");
  EXPECT_EQ(editor_.add(*ctx_, "UI_NEW", "New"), "");
  EXPECT_EQ(read_text(en()), "# Menu\nUI_PLAY = Play\nUI_QUIT = Quit\nUI_NEW = New\n");
  EXPECT_EQ(rows_of("i18n/en.strings").size(), 3u);
}

TEST_F(StringTableEditorTest, AStringIsRemovedFromOneLanguageOrFromAll) {
  rows_of("i18n/es.strings");
  editor_.remove(*ctx_, "UI_PLAY", false);
  EXPECT_EQ(read_text(es()), "");
  EXPECT_NE(read_text(en()).find("UI_PLAY"), std::string::npos);
  ASSERT_TRUE(ctx_->editor_manager->undo(*ctx_));

  const size_t steps = ctx_->editor_manager->undo_depth();
  rows_of("i18n/es.strings");
  editor_.remove(*ctx_, "UI_PLAY", true);
  EXPECT_EQ(read_text(es()), "");
  EXPECT_EQ(read_text(en()), "# Menu\nUI_QUIT = Quit\n");
  EXPECT_EQ(ctx_->editor_manager->undo_depth(), steps + 1);
  ASSERT_TRUE(ctx_->editor_manager->undo(*ctx_));
  EXPECT_EQ(read_text(es()), "UI_PLAY = Jugar\n");
  EXPECT_EQ(read_text(en()), "# Menu\nUI_PLAY = Play\nUI_QUIT = Quit\n");
}

TEST_F(StringTableEditorTest, TheIndexOffersEveryLanguage) {
  rows_of("i18n/strings.languages");
  EXPECT_EQ(editor_.languages(), (std::vector<std::string>{"en", "es"}));
  EXPECT_EQ(editor_.language(), "en");
  editor_.set_language("es");
  EXPECT_EQ(rows_of("i18n/strings.languages")[0].value, "Jugar");
}

TEST_F(StringTableEditorTest, PluralFormsTheLanguageLacksAreNotMissing) {
  write_text(assets_ / "i18n/strings.meta", R"({"toolchain": "strings", "default_language": "en",
      "sources": [{"role": "en", "path": "en.lang"}, {"role": "ja", "path": "ja.lang"}]})");
  write_text(en(), "COINS.one = {0} coin\nCOINS.other = {0} coins\n");
  write_text(assets_ / "i18n/ja.lang", "");
  const auto rows = rows_of("i18n/ja.strings");
  ASSERT_EQ(rows.size(), 1u);
  EXPECT_EQ(rows[0].key, "COINS.other");
}

TEST_F(StringTableEditorTest, ASourceWrittenByAnotherProgramIsReadAgain) {
  rows_of("i18n/en.strings");
  const auto time = fs::last_write_time(en());
  write_text(en(), "OTHER = x\n");
  fs::last_write_time(en(), time + std::chrono::seconds(5));
  const auto& rows = rows_of("i18n/en.strings");
  ASSERT_EQ(rows.size(), 1u);
  EXPECT_EQ(rows[0].key, "OTHER");
}

TEST_F(StringTableEditorTest, ABakedFileWithoutSourcesIsReadOnly) {
  genie::baked::string_table_record table;
  table.language = "fr";
  table.entries = {{"UI_PLAY", "Jouer"}};
  const auto bytes = genie::baked::encode_string_table(table);
  write_text(ctx_->resource_dir / "other/fr.strings", std::string(bytes.begin(), bytes.end()));
  const auto rows = rows_of("other/fr.strings");
  ASSERT_EQ(rows.size(), 1u);
  EXPECT_EQ(rows[0].value, "Jouer");
  EXPECT_FALSE(editor_.editable());
  const size_t steps = ctx_->editor_manager->undo_depth();
  editor_.set(*ctx_, "UI_PLAY", "x");
  editor_.remove(*ctx_, "UI_PLAY", true);
  EXPECT_NE(editor_.add(*ctx_, "NEW", "x"), "");
  EXPECT_EQ(ctx_->editor_manager->undo_depth(), steps);

  write_text(ctx_->resource_dir / "other/bad.strings", "bad");
  EXPECT_TRUE(rows_of("other/bad.strings").empty());
}

TEST_F(StringTableEditorTest, TypingInARowAndPressingEnterEditsTheString) {
  ImGuiContext* imgui = ImGui::CreateContext();
  ImGuiIO& io = ImGui::GetIO();
  io.IniFilename = nullptr;
  io.DisplaySize = {800.0f, 600.0f};
  io.DeltaTime = 1.0f / 60.0f;
  io.ConfigInputTrickleEventQueue = false;
  unsigned char* pixels;
  int w, h;
  io.Fonts->GetTexDataAsRGBA32(&pixels, &w, &h);
  io.Fonts->SetTexID(ImTextureID{1});
  wish::imgui_renderer renderer;
  auto node = dynamic::instantiate<wish::ui_element>("wish"_key, "StringTableEditor"_key);
  (*node)["asset"_key] = std::string{"i18n/en.strings"};
  const auto frame = [&] {
    ImGui::NewFrame();
    ImGui::SetNextWindowPos({0.0f, 0.0f});
    ImGui::SetNextWindowSize({600.0f, 500.0f});
    ImGui::Begin("TestWindow", nullptr, ImGuiWindowFlags_NoTitleBar);
    genie::render_string_table_editor(renderer, *node, *ctx_);
    ImGui::End();
    ImGui::Render();
  };
  const auto press = [&](ImGuiKey key) {
    io.AddKeyEvent(key, true);
    frame();
    io.AddKeyEvent(key, false);
    frame();
    frame();
  };
  frame();
  frame();
  // Click down the text column until the first row is hit.
  for (float y = 30.0f; y < 200.0f && ctx_->string_table_editor->active_key != "UI_PLAY"; y += 6.0f) {
    io.AddMousePosEvent(450.0f, y);
    frame();
    io.AddMouseButtonEvent(0, true);
    frame();
    io.AddMouseButtonEvent(0, false);
    frame();
  }
  ASSERT_EQ(ctx_->string_table_editor->active_key, "UI_PLAY");
  const std::string typed = "Start the game, a text longer than the string it replaces";
  io.AddKeyEvent(ImGuiMod_Ctrl, true);
  press(ImGuiKey_A);
  io.AddKeyEvent(ImGuiMod_Ctrl, false);
  frame();
  io.AddInputCharactersUTF8(typed.c_str()); // over the selected text
  frame();
  EXPECT_NE(read_text(en()).find("UI_PLAY = Play\n"), std::string::npos) << "not while typing";
  press(ImGuiKey_Enter);
  EXPECT_NE(read_text(en()).find("UI_PLAY = " + typed + "\n"), std::string::npos);
  EXPECT_EQ(ctx_->string_table_editor->rows()[0].value, typed);
  ImGui::DestroyContext(imgui);
}

} // namespace
