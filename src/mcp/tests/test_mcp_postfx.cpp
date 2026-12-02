// MIT License © 2026 Binary Dice Games
//
// MCP post-processing tools (spec/34_post_processing PLAN step 10):
// list_post_effects / describe_post_effect over the baked built-in library.
#include <gtest/gtest.h>

#include "src/editor/editor_manager.hpp"
#include "src/mcp/mcp_service.hpp"
#include "src/server/genie_context.hpp"
#include "src/server/tests/genie_server_test_fixture.hpp"

using namespace bdg::bison;
namespace genie = bdg::genie;
namespace mcp = bdg::genie::mcp;
namespace test = bdg::genie::test;
using mcp::json;

namespace {

class McpPostfxTest : public test::GenieSessionTest {
 protected:
  void SetUp() override {
    test::GenieSessionTest::SetUp();
    // The demo project's effects, as this session's project.
    std::filesystem::copy(std::filesystem::path{GENIE_DEMO_RESOURCES} / "postfx", ctx_->resource_dir / "postfx",
        std::filesystem::copy_options::recursive);
    with_context([&](genie::context& gs) {
      gs.editor_manager->mark_ui_attached();
      gs.editor_manager->enter_edit_mode(gs);
    });
    svc_ = std::make_unique<mcp::mcp_service>([this] { return session_; }, mcp::mcp_config{});
  }
  void TearDown() override {
    svc_.reset();
    test::GenieSessionTest::TearDown();
  }
  json call(const std::string& tool, json args, bool& is_error) {
    json req = {{"jsonrpc", "2.0"}, {"id", ++id_}, {"method", "tools/call"},
        {"params", {{"name", tool}, {"arguments", std::move(args)}}}};
    json resp = json::parse(svc_->handle(req.dump()));
    EXPECT_TRUE(resp.contains("result")) << resp.dump();
    is_error = resp["result"]["isError"].get<bool>();
    return resp["result"]["structuredContent"];
  }

  std::unique_ptr<mcp::mcp_service> svc_;
  int id_ = 0;
};

} // namespace

TEST_F(McpPostfxTest, ListsTheProjectEffects) {
  bool is_error = true;
  json r = call("list_post_effects", json::object(), is_error);
  ASSERT_FALSE(is_error) << r.dump();
  bool found_crt = false, found_preset = false;
  for (const json& e : r["effects"]) {
    if (e["path"] == "postfx/crt.postfx.json") {
      found_crt = true;
      EXPECT_EQ(e["category"], "Retro");
      EXPECT_EQ(e["stage"], "Final");
    }
    if (e["path"] == "postfx/crt_mono_amber.postfx.json") {
      found_preset = true;
      EXPECT_EQ(e["preset_of"], "postfx/crt.postfx.json");
      EXPECT_EQ(e["stage"], "Final"); // the base's
    }
  }
  EXPECT_TRUE(found_crt);
  EXPECT_TRUE(found_preset);
}

TEST_F(McpPostfxTest, DescribesAnEffectAndAPreset) {
  bool is_error = true;
  json crt = call("describe_post_effect", {{"path", "postfx/crt.postfx.json"}}, is_error);
  ASSERT_FALSE(is_error) << crt.dump();
  EXPECT_TRUE(crt["feedback"].get<bool>());
  bool has_mask_type = false;
  for (const json& p : crt["params"])
    if (p["name"] == "mask_type") {
      has_mask_type = true;
      EXPECT_EQ(p["kind"], "Enum");
      EXPECT_EQ(p["options"].size(), 4u);
    }
  EXPECT_TRUE(has_mask_type);
  EXPECT_EQ(crt["passes"].size(), 2u);
  EXPECT_EQ(crt["passes"][1]["scale"], "viewport");

  json amber = call("describe_post_effect", {{"path", "postfx/crt_mono_amber.postfx.json"}}, is_error);
  ASSERT_FALSE(is_error) << amber.dump();
  EXPECT_EQ(amber["preset_of"], "postfx/crt.postfx.json");
  for (const json& p : amber["params"])
    if (p["name"] == "monochrome")
      EXPECT_FLOAT_EQ(p["default"][0].get<float>(), 1.0f);

  call("describe_post_effect", {{"path", "postfx/no_such.postfx.json"}}, is_error);
  EXPECT_TRUE(is_error);
  call("describe_post_effect", {{"path", "genie:../escape.postfx.json"}}, is_error);
  EXPECT_TRUE(is_error);
}
