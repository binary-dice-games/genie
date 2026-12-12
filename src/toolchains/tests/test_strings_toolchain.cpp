// MIT License © 2026 Binary Dice Games
#include <gtest/gtest.h>

#include "src/baked/baked_file.hpp"
#include "src/baked/baked_strings.hpp"
#include "src/toolchains/strings_toolchain.hpp"
#include "src/toolchains/tests/test_support.hpp"


#include <algorithm>
#include <fstream>

namespace toolchains = bdg::genie::toolchains;
namespace baked = bdg::genie::baked;

namespace {

class StringsToolchainTest : public ::testing::Test {
 protected:
  void SetUp() override {
    dir = toolchains::test::make_temp_dir("strings_src");
    output_dir = toolchains::test::make_temp_dir("strings_out");
  }
  void TearDown() override {
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    std::filesystem::remove_all(output_dir, ec);
  }

  std::filesystem::path write(const std::string& name, const std::string& text) {
    auto p = dir / name;
    std::filesystem::create_directories(p.parent_path());
    std::ofstream(p, std::ios::binary | std::ios::trunc) << text;
    return p;
  }

  bool bake(const std::string& meta_json, std::unordered_map<std::string, std::filesystem::path> sources) {
    auto meta = bdg::bison::extensions::from_json(meta_json);
    toolchains::toolchain_input input{"strings", meta, std::move(sources), output_dir};
    outputs.clear();
    error.clear();
    return toolchains::strings_toolchain{}.process(input, outputs, error);
  }

  baked::string_table_record table(const std::string& lang) {
    auto bytes = baked::read_file(output_dir / (lang + ".strings"));
    return baked::decode_string_table(bytes.data(), bytes.size());
  }
  baked::language_index_record index() {
    auto bytes = baked::read_file(output_dir / "strings.languages");
    return baked::decode_language_index(bytes.data(), bytes.size());
  }

  static bool has_warning(const baked::language_index_record& r, const std::string& part) {
    return std::any_of(r.warnings.begin(), r.warnings.end(),
        [&](const std::string& w) { return w.find(part) != std::string::npos; });
  }

  std::filesystem::path dir, output_dir;
  std::vector<std::filesystem::path> outputs;
  std::string error;
};

} // namespace

TEST_F(StringsToolchainTest, BakesOneTablePerLanguageAndAnIndex) {
  auto en = write("en.lang", "MENU_PLAY = Play\nMENU_HINT = Line 1\\nLine 2\n@textures/ui.atlas#logo = textures/ui.atlas#logo\n");
  auto es = write("es.lang", "# Spanish\nMENU_PLAY = Jugar\nMENU_HINT = Línea 1\\nLínea 2\n");
  ASSERT_TRUE(bake(R"({"default_language": "en", "languages": [{"code": "es", "name": "Español"},
                       {"code": "en", "name": "English"}]})",
      {{"en", en}, {"es", es}}))
      << error;
  EXPECT_EQ(outputs.size(), 3u);
  auto t = table("es");
  EXPECT_EQ(t.language, "es");
  ASSERT_EQ(t.entries.size(), 2u);
  EXPECT_EQ(t.entries[0], (std::pair<std::string, std::string>{"MENU_HINT", "Línea 1\nLínea 2"}));
  EXPECT_EQ(t.entries[1], (std::pair<std::string, std::string>{"MENU_PLAY", "Jugar"}));
  auto e = table("en");
  ASSERT_EQ(e.assets.size(), 1u);
  EXPECT_EQ(e.assets[0].first, "textures/ui.atlas#logo");
  EXPECT_EQ(e.entries.size(), 2u); // the asset override is not a string
  auto i = index();
  EXPECT_EQ(i.default_language, "en");
  ASSERT_EQ(i.languages.size(), 2u);
  EXPECT_EQ(i.languages[0].code, "en"); // the default first
  EXPECT_EQ(i.languages[1].name, "Español");
  EXPECT_TRUE(i.warnings.empty());
}

TEST_F(StringsToolchainTest, MergesSeveralFilesOfOneLanguageAndRejectsCrossFileDuplicates) {
  auto en = write("en.lang", "A = a\n");
  auto en_menu = write("menu/en.lang", "B = b\n");
  ASSERT_TRUE(bake(R"({"default_language": "en"})", {{"en", en}, {"en/menu", en_menu}})) << error;
  EXPECT_EQ(table("en").entries.size(), 2u);

  auto dup = write("dup/en.lang", "A = again\n");
  EXPECT_FALSE(bake(R"({"default_language": "en"})", {{"en", en}, {"en/dup", dup}}));
  EXPECT_NE(error.find("key A"), std::string::npos) << error;
}

TEST_F(StringsToolchainTest, ReportsMissingExtraAndPlaceholderMismatches) {
  auto en = write("en.lang", "A = a\nN_FILES = {0} files\nONLY_EN = x\n");
  auto fr = write("fr.lang", "A = a\nN_FILES = fichiers\nONLY_FR = y\n");
  ASSERT_TRUE(bake(R"({"default_language": "en"})", {{"en", en}, {"fr", fr}})) << error;
  auto i = index();
  EXPECT_TRUE(has_warning(i, "fr: missing key ONLY_EN"));
  EXPECT_TRUE(has_warning(i, "fr: key ONLY_FR is not in the default language"));
  EXPECT_TRUE(has_warning(i, "fr: key N_FILES has different placeholders"));

  EXPECT_FALSE(bake(R"({"default_language": "en", "strict": true})", {{"en", en}, {"fr", fr}}));
  EXPECT_FALSE(error.empty());
}

TEST_F(StringsToolchainTest, ChecksPluralFormsPerLanguage) {
  auto en = write("en.lang", "ITEMS.one = {0} item\nITEMS.other = {0} items\n");
  auto pl = write("pl.lang", "ITEMS.one = {0} przedmiot\nITEMS.few = {0} przedmioty\nITEMS.other = {0} x\n");
  auto ja = write("ja.lang", "ITEMS.other = {0} 個\n");
  ASSERT_TRUE(bake(R"({"default_language": "en"})", {{"en", en}, {"pl", pl}, {"ja", ja}})) << error;
  auto i = index();
  EXPECT_TRUE(has_warning(i, "pl: plural key ITEMS lacks the \"many\" form"));
  EXPECT_FALSE(has_warning(i, "pl: key ITEMS.few is not in the default"));
  EXPECT_FALSE(has_warning(i, "ja: missing key ITEMS.one")); // ja has only "other"
}

TEST_F(StringsToolchainTest, ReadsPerLanguageFontMaps) {
  auto en = write("en.lang", "A = a\n");
  auto ja = write("ja.lang", "A = あ\n");
  auto fonts = write("ja.fonts", "fonts/GenieSpritePx.font = fonts/NotoSansJP.font\n");
  ASSERT_TRUE(bake(R"({"default_language": "en"})", {{"en", en}, {"ja", ja}, {"ja.fonts", fonts}})) << error;
  auto t = table("ja");
  ASSERT_EQ(t.fonts.size(), 1u);
  EXPECT_EQ(t.fonts[0].second, "fonts/NotoSansJP.font");
}

TEST_F(StringsToolchainTest, RejectsMissingDefaultLanguageAndBadCodes) {
  auto es = write("es.lang", "A = a\n");
  EXPECT_FALSE(bake(R"({"default_language": "en"})", {{"es", es}}));
  EXPECT_FALSE(bake(R"({"default_language": "en"})", {{"en", es}, {"../x", es}}));
}

TEST(BakedStrings, RejectsAWrongFormat) {
  auto bytes = baked::encode_language_index({});
  EXPECT_THROW(baked::decode_string_table(bytes.data(), bytes.size()), baked::baked_error);
}
