// MIT License © 2026 Binary Dice Games
#include <gtest/gtest.h>

#include "src/baked/baked_file.hpp"
#include "src/baked/baked_strings.hpp"
#include "src/events/event_manager.hpp"
#include "src/i18n/localization_manager.hpp"
#include "src/packaging/vfs.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/sprite_component.hpp"
#include "src/scene/object.hpp"
#include "src/scene/scene.hpp"
#include "src/scene/text_component.hpp"
#include "src/server/genie_registry.hpp"

#include <filesystem>
#include <random>

using namespace bdg::genie;
using namespace bdg::bison;
namespace fs = std::filesystem;

namespace {

class LocalizationManagerTest : public ::testing::Test {
 protected:
  void SetUp() override {
    register_engine_classes();
    std::random_device rd;
    root = fs::temp_directory_path() /
        ("genie_l10n_" + std::string{::testing::UnitTest::GetInstance()->current_test_info()->name()} + "_" +
            std::to_string(rd()));
    fs::create_directories(root / "i18n");
    write_table("en", {{"MENU_PLAY", "Play"}, {"ITEMS.one", "{0} item"}, {"ITEMS.other", "{0} items"},
                          {"SCORE", "Score: {0:n}"}, {"GREETING", "Hello {0}"}, {"ONLY_EN", "English only"}},
        {}, {{"textures/logo.png", "textures/logo.png"}});
    write_table("es", {{"MENU_PLAY", "Jugar"}, {"ITEMS.one", "{0} objeto"}, {"ITEMS.other", "{0} objetos"},
                          {"SCORE", "Puntos: {0:n}"}, {"GREETING", "Hola {0}"}},
        {{"fonts/px.font", "fonts/noto.font"}}, {{"textures/ui.atlas", "textures/ui_es.atlas"}});
    write_table("pt-BR", {{"MENU_PLAY", "Jogar"}}, {}, {});
    baked::language_index_record index;
    index.default_language = "en";
    index.languages = {{"en", "English"}, {"es", "Español"}, {"pt-BR", "Português"}};
    std::string error;
    ASSERT_TRUE(baked::write_file(root / "i18n" / "strings.languages", baked::encode_language_index(index), error));
    files = std::make_shared<file_system>(root);
    events = event_manager::instantiate();
    mgr = localization_manager::instantiate(files, events);
  }
  void TearDown() override {
    mgr.reset();
    files.reset();
    std::error_code ec;
    fs::remove_all(root, ec);
  }

  void write_table(const std::string& lang, std::vector<std::pair<std::string, std::string>> entries,
      std::vector<std::pair<std::string, std::string>> fonts, std::vector<std::pair<std::string, std::string>> assets) {
    baked::string_table_record t;
    t.language = lang;
    t.entries = std::move(entries);
    t.fonts = std::move(fonts);
    t.assets = std::move(assets);
    std::string error;
    ASSERT_TRUE(baked::write_file(root / "i18n" / (lang + ".strings"), baked::encode_string_table(t), error));
  }

  fs::path root;
  std::shared_ptr<file_system> files;
  event_manager_ptr events;
  localization_manager_ptr mgr;
};

} // namespace

TEST_F(LocalizationManagerTest, DefaultLanguageWithoutAChoice) {
  EXPECT_EQ(mgr->language(), "en");
  EXPECT_EQ(mgr->translate("$$MENU_PLAY"), "Play");
  EXPECT_EQ(mgr->translate("plain text"), "plain text");
  ASSERT_EQ(mgr->languages().size(), 3u);
  EXPECT_EQ(mgr->languages()[1].name, "Español");
}

TEST_F(LocalizationManagerTest, SwitchesLanguageAndFallsBack) {
  mgr->set_language("es");
  EXPECT_EQ(mgr->language(), "es");
  EXPECT_EQ(mgr->translate("$$MENU_PLAY"), "Jugar");
  EXPECT_EQ(mgr->translate("$$ONLY_EN"), "English only"); // default language fallback
  EXPECT_EQ(mgr->translate("$$NOPE"), "NOPE");            // the bare key shows the gap
}

TEST_F(LocalizationManagerTest, ResolvesRegionsAndUnknownLanguages) {
  mgr->set_language("es-MX");
  EXPECT_EQ(mgr->language(), "es");
  mgr->set_language("pt");
  EXPECT_EQ(mgr->language(), "pt-BR"); // the only variant of pt
  mgr->set_language("de");
  EXPECT_EQ(mgr->language(), "en");
  EXPECT_EQ(mgr->requested_language(), "de");
  EXPECT_THROW(mgr->set_language("../etc"), std::invalid_argument);
}

TEST_F(LocalizationManagerTest, FormatsArgumentsMessagesAndPlurals) {
  mgr->set_language("es");
  EXPECT_EQ(mgr->translate("$$SCORE", {"12345"}), "Puntos: 12.345");
  EXPECT_EQ(mgr->translate(bdg::wish::make_message("$$GREETING", {"$$MENU_PLAY"})), "Hola Jugar");
  EXPECT_EQ(mgr->translate_plural("$$ITEMS", 1), "1 objeto");
  EXPECT_EQ(mgr->translate_plural("ITEMS", 5), "5 objetos");
  mgr->set_language("en");
  EXPECT_EQ(mgr->translate_plural("ITEMS", 0), "0 items");
}

TEST_F(LocalizationManagerTest, PseudoLanguage) {
  mgr->set_language("qps");
  EXPECT_EQ(mgr->language(), "qps");
  const std::string p = mgr->translate("$$MENU_PLAY");
  EXPECT_EQ(p.front(), '[');
  EXPECT_EQ(p.find("Play"), std::string::npos);
  EXPECT_EQ(mgr->translate("untranslated"), "untranslated"); // no brackets: hard-coded text
}

TEST_F(LocalizationManagerTest, FontAndAssetOverridesFollowTheLanguage) {
  EXPECT_EQ(mgr->resolve_font("fonts/px.font"), "fonts/px.font");
  mgr->set_language("es");
  EXPECT_EQ(mgr->resolve_font("fonts/px.font"), "fonts/noto.font");
  EXPECT_EQ(mgr->resolve_asset("textures/ui.atlas#logo"), "textures/ui_es.atlas#logo");
  EXPECT_EQ(mgr->resolve_asset("textures/other.png"), "textures/other.png");
}

TEST_F(LocalizationManagerTest, EveryChangeBumpsTheRevisionAndPublishes) {
  const uint64_t before = mgr->revision();
  int seen = 0;
  std::string last;
  events->subscribe("language_changed"_key, [&](const event& e) {
    ++seen;
    last = e.params->get_as<std::string>("language"_key, std::string{});
  });
  mgr->set_language("es");
  events->dispatch();
  EXPECT_GT(mgr->revision(), before);
  EXPECT_EQ(seen, 1);
  EXPECT_EQ(last, "es");
}

TEST_F(LocalizationManagerTest, StartupUsesRequestThenSavedChoice) {
  std::string saved_now;
  mgr->set_saved_language([] { return std::string{"es"}; });
  mgr->set_on_language_chosen([&](const std::string& c) { saved_now = c; });
  mgr->startup_language("");
  EXPECT_EQ(mgr->language(), "es");
  mgr->startup_language("pt-BR");
  EXPECT_EQ(mgr->language(), "pt-BR");
  EXPECT_EQ(saved_now, "pt-BR");
}

TEST(LocalizationManagerNoTables, PassesKeysThrough) {
  register_engine_classes();
  auto mgr = localization_manager::instantiate(nullptr, nullptr);
  EXPECT_EQ(mgr->translate("$$MENU_PLAY"), "MENU_PLAY");
  EXPECT_EQ(mgr->default_language(), "en");
}

// ── TextComponent display text (spec/44_game_ui section 6.11) ──────────────

TEST_F(LocalizationManagerTest, TextComponentShowsTheTranslationAndFollowsTheLanguage) {
  auto text = dynamic::instantiate<text_component>("genie"_key, "TextComponent"_key);
  (*text)["text"_key] = std::string{"$$MENU_PLAY"};
  EXPECT_EQ(text->display_text(nullptr), "$$MENU_PLAY"); // no manager: as is
  EXPECT_EQ(text->display_text(mgr.get()), "Play");
  const uint64_t rev = text->display_revision();
  EXPECT_EQ(text->display_text(mgr.get()), "Play");
  EXPECT_EQ(text->display_revision(), rev); // cached
  mgr->set_language("es");
  EXPECT_EQ(text->display_text(mgr.get()), "Jugar");
  EXPECT_GT(text->display_revision(), rev);
  EXPECT_EQ(text->text(), "$$MENU_PLAY"); // the stored field keeps the key
}

TEST_F(LocalizationManagerTest, TextComponentFormatsArgumentsPluralsAndCase) {
  auto text = dynamic::instantiate<text_component>("genie"_key, "TextComponent"_key);
  (*text)["text"_key] = std::string{"$$GREETING"};
  (*text)["text_args"_key] = std::string{"Ana"};
  EXPECT_EQ(text->display_text(mgr.get()), "Hello Ana");
  text->set_runtime_args({"Bo"});
  EXPECT_EQ(text->display_text(mgr.get()), "Hello Bo");
  text->clear_runtime_args();
  (*text)["uppercase"_key] = true;
  EXPECT_EQ(text->display_text(mgr.get()), "HELLO ANA");
  (*text)["uppercase"_key] = false;
  (*text)["text"_key] = std::string{"$$ITEMS"};
  (*text)["text_args"_key] = std::string{};
  (*text)["plural_count"_key] = int32_t{1};
  EXPECT_EQ(text->display_text(mgr.get()), "1 item");
  text->set_runtime_plural_count(5);
  EXPECT_EQ(text->display_text(mgr.get()), "5 items");
}

// ── Localized assets (spec/44_game_ui section 7.7) ──────────────────────────

TEST_F(LocalizationManagerTest, AssetOverridesSwapMeshImagesLive) {
  auto sc = dynamic::instantiate<scene>("genie"_key, "Scene"_key);
  auto lyr = dynamic::instantiate<layer>("genie"_key, "Layer"_key);
  sc->add_layer("L"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(lyr)});
  auto obj = object::create("Logo");
  auto mesh = dynamic::instantiate<sprite_component>("genie"_key, "SpriteComponent"_key);
  mesh->set_image("textures/ui.atlas#logo");
  obj->set_component("SpriteComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(mesh)});
  lyr->add_object("Logo"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});

  localize_mesh_images(*sc, *mgr); // en: no overrides
  EXPECT_EQ(mesh->current_image(), "textures/ui.atlas#logo");
  mgr->set_language("es"); // @textures/ui.atlas = textures/ui_es.atlas
  localize_mesh_images(*sc, *mgr);
  EXPECT_EQ(mesh->current_image(), "textures/ui_es.atlas#logo");
  EXPECT_EQ(mesh->image(), "textures/ui.atlas#logo"); // the field is untouched
  mesh->set_image("textures/other.atlas#x");           // a new image: override dropped
  EXPECT_EQ(mesh->current_image(), "textures/other.atlas#x");
  mesh->set_image("textures/ui.atlas#logo");
  mgr->set_language("pt-BR"); // no overrides
  localize_mesh_images(*sc, *mgr);
  EXPECT_EQ(mesh->current_image(), "textures/ui.atlas#logo");
}

TEST_F(LocalizationManagerTest, LanguageFontMapSwapsTheTextFont) {
  EXPECT_EQ(mgr->resolve_font("fonts/px.font"), "fonts/px.font");
  mgr->set_language("es");
  EXPECT_EQ(mgr->resolve_font("fonts/px.font"), "fonts/noto.font");
}
