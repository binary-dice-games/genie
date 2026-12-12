// MIT License © 2026 Binary Dice Games
//
// MCP localization tools (spec/44_game_ui PLAN step 12): list_strings,
// get_string, set_string and preview_language over a small .lang project.
#include <gtest/gtest.h>

#include "src/assets/asset_manager.hpp"
#include "src/editor/editor_manager.hpp"
#include "src/editor/string_sources.hpp"
#include "src/mcp/mcp_service.hpp"
#include "src/server/genie_context.hpp"
#include "src/server/tests/genie_server_test_fixture.hpp"

#include <filesystem>
#include <fstream>
#include <sstream>

using namespace bdg::bison;
namespace genie = bdg::genie;
namespace mcp = bdg::genie::mcp;
namespace test = bdg::genie::test;
using mcp::json;

namespace {

std::string read_text(const std::filesystem::path& file) {
  std::ifstream in(file, std::ios::binary);
  std::ostringstream ss;
  ss << in.rdbuf();
  return ss.str();
}

void write_text(const std::filesystem::path& file, const std::string& text) {
  std::filesystem::create_directories(file.parent_path());
  std::ofstream(file, std::ios::binary) << text;
}

class McpStringsTest : public test::GenieSessionTest {
 protected:
  void SetUp() override {
    test::GenieSessionTest::SetUp();
    assets_ = std::filesystem::temp_directory_path() /
        ("genie_mcp_strings_" + std::string{::testing::UnitTest::GetInstance()->current_test_info()->name()} + "_" +
            std::to_string(reinterpret_cast<uintptr_t>(this)));
    write_text(assets_ / "i18n/strings.meta", R"({"toolchain": "strings", "default_language": "en",
      "languages": [{"code": "en", "name": "English"}, {"code": "es", "name": "Espanol"}],
      "sources": [{"role": "en", "path": "en.lang"}, {"role": "es", "path": "es.lang"}]})");
    write_text(assets_ / "i18n/en.lang", "# Menu\nUI_PLAY = Play\nUI_QUIT = Quit\n");
    write_text(assets_ / "i18n/es.lang", "UI_PLAY = Jugar\n");
    with_context([&](genie::context& gs) {
      gs.asset_manager->set_source_dir(assets_);
      gs.editor_manager->mark_ui_attached();
      gs.editor_manager->enter_edit_mode(gs);
    });
    svc_ = std::make_unique<mcp::mcp_service>([this] { return session_; }, mcp::mcp_config{});
  }
  void TearDown() override {
    svc_.reset();
    test::GenieSessionTest::TearDown();
    std::error_code ec;
    std::filesystem::remove_all(assets_, ec);
  }
  json call(const std::string& tool, json args, bool expect_error = false) {
    json req = {{"jsonrpc", "2.0"}, {"id", ++id_}, {"method", "tools/call"},
        {"params", {{"name", tool}, {"arguments", std::move(args)}}}};
    json resp = json::parse(svc_->handle(req.dump()));
    EXPECT_TRUE(resp.contains("result")) << resp.dump();
    EXPECT_EQ(resp["result"]["isError"].get<bool>(), expect_error) << resp.dump();
    return resp["result"]["structuredContent"];
  }

  std::filesystem::path assets_;
  std::unique_ptr<mcp::mcp_service> svc_;
  int id_ = 0;
};

} // namespace

// ── .lang editing ─────────────────────────────────────────────────────────────

TEST(LangSources, SetEntryRewritesTheLastDefinitionAndKeepsComments) {
  const std::string text = "# c\nA = 1\nB = 2\nA = 3\n";
  EXPECT_EQ(genie::set_lang_entry(text, "A", std::string{"x\ny"}), "# c\nB = 2\nA = x\\ny\n");
  EXPECT_EQ(genie::set_lang_entry(text, "C", std::string{"new"}), text + "C = new\n");
  EXPECT_EQ(genie::set_lang_entry(text, "A", std::nullopt), "# c\nB = 2\n");
}

// ── MCP tools ─────────────────────────────────────────────────────────────────

TEST_F(McpStringsTest, ListShowsMissingKeysWithTheDefaultText) {
  json r = call("list_strings", {{"language", "es"}});
  ASSERT_EQ(r["strings"].size(), 2u) << r.dump();
  EXPECT_EQ(r["strings"][0]["key"], "UI_PLAY");
  EXPECT_EQ(r["strings"][0]["value"], "Jugar");
  EXPECT_EQ(r["strings"][1]["key"], "UI_QUIT");
  EXPECT_TRUE(r["strings"][1]["missing"].get<bool>());
  EXPECT_EQ(r["strings"][1]["default"], "Quit");
}

TEST_F(McpStringsTest, SetStringEditsTheSourceRebakesAndUndoes) {
  call("set_string", {{"key", "$$UI_QUIT"}, {"language", "es"}, {"value", "Salir"}});
  EXPECT_EQ(read_text(assets_ / "i18n/es.lang"), "UI_PLAY = Jugar\nUI_QUIT = Salir\n");
  EXPECT_TRUE(std::filesystem::exists(ctx_->resource_dir / "i18n/es.strings")) << "rebaked";

  json r = call("preview_language", {{"language", "es"}});
  EXPECT_EQ(r["language"], "es");
  json g = call("get_string", {{"key", "UI_QUIT"}});
  EXPECT_EQ(g["values"]["en"], "Quit");
  EXPECT_EQ(g["values"]["es"], "Salir");
  EXPECT_EQ(g["displayed"], "Salir") << "the session's tables were reloaded";

  with_context([&](genie::context& gs) { ASSERT_TRUE(gs.editor_manager->undo(gs)); });
  EXPECT_EQ(read_text(assets_ / "i18n/es.lang"), "UI_PLAY = Jugar\n");
  g = call("get_string", {{"key", "UI_QUIT"}});
  EXPECT_EQ(g["displayed"], "Quit") << "falls back to the default language";
}

TEST_F(McpStringsTest, UnknownLanguagesAndBadKeysAreRefused) {
  call("set_string", {{"key", "UI_PLAY"}, {"language", "de"}, {"value", "Spielen"}}, true);
  call("set_string", {{"key", "UI PLAY"}, {"value", "x"}}, true);
  call("preview_language", {{"language", "../x"}}, true);
}
