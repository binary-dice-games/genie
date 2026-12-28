// MIT License © 2026 Binary Dice Games
/// @file test_file_preview.cpp
/// @brief Which preview a file gets (spec/09_editor/DESIGN.md "Asset
///        previews").
#include <gtest/gtest.h>

#include "src/editor/file_preview.hpp"

#include <filesystem>
#include <fstream>
#include <string>

namespace genie = bdg::genie;
using genie::file_preview;

namespace {

class FilePreviewTest : public ::testing::Test {
 protected:
  void SetUp() override {
    dir_ = std::filesystem::path{::testing::TempDir()} /
        ("genie_file_preview_" + std::to_string(::testing::UnitTest::GetInstance()->random_seed()) + "_" +
            ::testing::UnitTest::GetInstance()->current_test_info()->name());
    std::filesystem::remove_all(dir_);
    std::filesystem::create_directories(dir_);
  }
  void TearDown() override { std::filesystem::remove_all(dir_); }

  std::filesystem::path write(const std::string& name, const std::string& content) {
    std::ofstream(dir_ / name, std::ios::binary) << content;
    return dir_ / name;
  }

  std::filesystem::path dir_;
};

TEST_F(FilePreviewTest, TheExtensionChoosesThePreview) {
  EXPECT_EQ(genie::file_preview_of("a/f.TTF"), file_preview::font);
  EXPECT_EQ(genie::file_preview_of("f.otf"), file_preview::font);
  EXPECT_EQ(genie::file_preview_of("s.wav"), file_preview::audio);
  EXPECT_EQ(genie::file_preview_of("s.mp3"), file_preview::audio);
  EXPECT_EQ(genie::file_preview_of("v.ogv"), file_preview::video);
  EXPECT_EQ(genie::file_preview_of("l.scene"), file_preview::thumbnail);
  EXPECT_EQ(genie::file_preview_of("p.prefab"), file_preview::thumbnail);
  EXPECT_EQ(genie::file_preview_of("w.world"), file_preview::world);
  EXPECT_EQ(genie::file_preview_of("es.strings"), file_preview::strings);
  EXPECT_EQ(genie::file_preview_of("strings.languages"), file_preview::strings);
  EXPECT_EQ(genie::file_preview_of("input/player.inputmap"), file_preview::input_map);
  EXPECT_EQ(genie::file_preview_of(write("e.postfx", "{}")), file_preview::none) << "it has its own";
}

TEST_F(FilePreviewTest, AnyOtherTextFileIsShownAsText) {
  EXPECT_EQ(genie::file_preview_of(write("a.py", "print('hi')\n")), file_preview::text);
  EXPECT_EQ(genie::file_preview_of(write("LICENSE", "MIT")), file_preview::text);
  EXPECT_EQ(genie::file_preview_of(write("baked.bin", std::string("\0\1", 2))), file_preview::none);
  EXPECT_EQ(genie::file_preview_of(dir_ / "missing.txt"), file_preview::none);
}

TEST_F(FilePreviewTest, TextIsUtf8WithoutControlCharacters) {
  EXPECT_TRUE(genie::is_text_file(write("empty", "")));
  EXPECT_TRUE(genie::is_text_file(write("utf8", "\xc3\xb1 \xe2\x82\xac \xf0\x9f\x98\x80\r\n\t")));
  EXPECT_TRUE(genie::is_text_file(write("cut", std::string(4095, 'a') + "\xc3\xb1"))) << "a character over the edge";
  EXPECT_FALSE(genie::is_text_file(write("latin1", "\xf1 a")));
  EXPECT_FALSE(genie::is_text_file(write("short", "a\xc3")));
  EXPECT_FALSE(genie::is_text_file(write("null_byte", std::string("a\0b", 3))));
}

TEST_F(FilePreviewTest, TheLanguageFollowsTheExtension) {
  EXPECT_EQ(genie::text_language("a.PY"), "python");
  EXPECT_EQ(genie::text_language("a.json"), "json");
  EXPECT_EQ(genie::text_language("a.meta"), "json");
  EXPECT_EQ(genie::text_language("a.txt"), "none");
}

} // namespace
