// MIT License © 2026 Binary Dice Games
#include <gtest/gtest.h>

#include "src/editor/editor_manager.hpp"
#include "src/editor/transform_toolbar.hpp"
#include "src/server/genie_context.hpp"
#include "src/server/genie_server.hpp"

#include "src/rmi/rmi.hpp"

#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

using namespace bdg::bison;
using namespace bdg::bison::rmi;
using namespace bdg::bison::rmi::transport;

namespace genie = bdg::genie;
namespace wish = bdg::wish;
namespace bison = bdg::bison;

namespace {

// Mirrors src/server/tests/test_genie_context.cpp's tracking_server.
class tracking_server : public genie::server {
 public:
  tracking_server(server_transport_iface& t, std::unique_ptr<wish::renderer> r) : genie::server(t, std::move(r)) {}

  std::mutex mtx;
  std::vector<genie::context*> sessions;

 protected:
  void on_session_created(wish::context& s) override {
    genie::server::on_session_created(s);
    std::lock_guard<std::mutex> lk(mtx);
    sessions.push_back(&static_cast<genie::context&>(s));
  }
};

// Finds the "__form_..." top-level root key in session.ui_objects (no dot --
// mirrors test_hierarchy_window.cpp's identical helper).
std::string find_form_root(const auto& objects) {
  for (const auto& [k, _] : objects) {
    if (k.rfind("__form_", 0) == 0 && k.find('.') == std::string::npos)
      return k;
  }
  return {};
}

// Real RMI client + genie::server over an in-process transport, with a
// TransformToolbar instantiated -- exercises the exact same instantiate()/
// init()/on_event() path production code goes through (mirrors
// HierarchyWindowTest).
class TransformToolbarTest : public ::testing::Test {
  using proxy_t = bison::rmi::proxy::dynamic;

 protected:
  void SetUp() override {
    srv_ = std::make_unique<tracking_server>(transport_, std::make_unique<wish::null_renderer>());
    srv_->start();
    client_ = std::make_unique<client>(transport_.connect());
    client_->connect();
    {
      std::lock_guard<std::mutex> lk(srv_->mtx);
      ASSERT_EQ(srv_->sessions.size(), 1u);
      ctx_ = srv_->sessions[0];
    }

    proxy_.emplace(client_->instantiate("genie"_key, "TransformToolbar"_key).get());
    ASSERT_TRUE(proxy_->valid());
    root_ = find_form_root(ctx_->ui_objects);
    ASSERT_FALSE(root_.empty());
  }

  void TearDown() override {
    proxy_.reset();
    client_->disconnect();
    client_.reset();
    srv_->stop();
    srv_.reset();
  }

  bison::key_t widget_id(const std::string& path) const {
    auto it = ctx_->ui_objects.find(root_ + "." + path);
    if (it == ctx_->ui_objects.end() || !it->second)
      return bison::key_t{};
    return (*it->second)["__wish_id"_key].as<bison::key_t>();
  }

  bool widget_active(const std::string& path) const {
    auto it = ctx_->ui_objects.find(root_ + "." + path);
    if (it == ctx_->ui_objects.end() || !it->second)
      return false;
    return (*it->second)["active"_key].as<bool>();
  }

  void fire(const std::string& widget_path, bison::key_t event_name, dynamic payload = dynamic{}) {
    auto id = widget_id(widget_path);
    auto h = ctx_->top_level_handlers.find(root_);
    ASSERT_NE(h, ctx_->top_level_handlers.end());
    h->second->on_event(id, event_name, std::move(payload));
  }

  memory_server_transport transport_;
  std::unique_ptr<tracking_server> srv_;
  std::unique_ptr<client> client_;
  std::optional<proxy_t> proxy_;
  std::string root_;
  genie::context* ctx_ = nullptr;
};

} // namespace

// ── Tree construction ────────────────────────────────────────────────────────

TEST_F(TransformToolbarTest, InstantiationBuildsExpectedWindowTree) {
  EXPECT_TRUE(ctx_->ui_objects.count(root_ + ".toolbar"));
  EXPECT_TRUE(ctx_->ui_objects.count(root_ + ".toolbar.tool_pan"));
  EXPECT_TRUE(ctx_->ui_objects.count(root_ + ".toolbar.tool_move"));
  EXPECT_TRUE(ctx_->ui_objects.count(root_ + ".toolbar.tool_rotate"));
  EXPECT_TRUE(ctx_->ui_objects.count(root_ + ".toolbar.tool_scale"));
}

TEST_F(TransformToolbarTest, PanStartsActiveAndOthersDoNot) {
  EXPECT_TRUE(widget_active("toolbar.tool_pan"));
  EXPECT_FALSE(widget_active("toolbar.tool_move"));
  EXPECT_FALSE(widget_active("toolbar.tool_rotate"));
  EXPECT_FALSE(widget_active("toolbar.tool_scale"));
  EXPECT_EQ(ctx_->editor_manager->current_tool(), genie::transform_tool::none);
}

// ── Mutual exclusivity + editor_manager wiring ───────────────────────────────

TEST_F(TransformToolbarTest, ClickingMoveActivatesOnlyMoveAndSetsTheTool) {
  fire("toolbar.tool_move", "clicked"_key);
  EXPECT_FALSE(widget_active("toolbar.tool_pan"));
  EXPECT_TRUE(widget_active("toolbar.tool_move"));
  EXPECT_FALSE(widget_active("toolbar.tool_rotate"));
  EXPECT_FALSE(widget_active("toolbar.tool_scale"));
  EXPECT_EQ(ctx_->editor_manager->current_tool(), genie::transform_tool::move);
}

TEST_F(TransformToolbarTest, ClickingRotateThenScaleLeavesExactlyOneActive) {
  fire("toolbar.tool_rotate", "clicked"_key);
  EXPECT_TRUE(widget_active("toolbar.tool_rotate"));
  EXPECT_EQ(ctx_->editor_manager->current_tool(), genie::transform_tool::rotate);

  fire("toolbar.tool_scale", "clicked"_key);
  EXPECT_FALSE(widget_active("toolbar.tool_pan"));
  EXPECT_FALSE(widget_active("toolbar.tool_move"));
  EXPECT_FALSE(widget_active("toolbar.tool_rotate"));
  EXPECT_TRUE(widget_active("toolbar.tool_scale"));
  EXPECT_EQ(ctx_->editor_manager->current_tool(), genie::transform_tool::scale);
}

TEST_F(TransformToolbarTest, ClickingPanAgainReturnsToNoTool) {
  fire("toolbar.tool_move", "clicked"_key);
  fire("toolbar.tool_pan", "clicked"_key);
  EXPECT_TRUE(widget_active("toolbar.tool_pan"));
  EXPECT_FALSE(widget_active("toolbar.tool_move"));
  EXPECT_EQ(ctx_->editor_manager->current_tool(), genie::transform_tool::none);
}

// ── Render mode combo + grid checkbox ────────────────────────────────────────

TEST_F(TransformToolbarTest, InstantiationBuildsRenderModeAndShowGridWidgets) {
  EXPECT_TRUE(ctx_->ui_objects.count(root_ + ".render_mode"));
  EXPECT_TRUE(ctx_->ui_objects.count(root_ + ".show_grid"));
}

TEST_F(TransformToolbarTest, DebugViewDefaultsToNormal) {
  EXPECT_EQ(ctx_->editor_manager->current_debug_view(), genie::viewport_debug_view::normal);
}

TEST_F(TransformToolbarTest, ChangingRenderModeComboSetsDebugView) {
  dynamic payload;
  payload["value"_key] = int32_t{1}; // "Wireframe", kToolbarLayout's item order.
  fire("render_mode", "changed"_key, payload);
  EXPECT_EQ(ctx_->editor_manager->current_debug_view(), genie::viewport_debug_view::wireframe);

  payload["value"_key] = int32_t{3}; // "Normal Buffer"
  fire("render_mode", "changed"_key, payload);
  EXPECT_EQ(ctx_->editor_manager->current_debug_view(), genie::viewport_debug_view::normal_buffer);
}

TEST_F(TransformToolbarTest, OutOfRangeRenderModeIndexFallsBackToNormal) {
  dynamic payload;
  payload["value"_key] = int32_t{2}; // "Color Buffer" first, to prove the fallback below actually changes it.
  fire("render_mode", "changed"_key, payload);
  ASSERT_EQ(ctx_->editor_manager->current_debug_view(), genie::viewport_debug_view::color_buffer);

  payload["value"_key] = int32_t{99};
  fire("render_mode", "changed"_key, payload);
  EXPECT_EQ(ctx_->editor_manager->current_debug_view(), genie::viewport_debug_view::normal);
}

TEST_F(TransformToolbarTest, ShowGridDefaultsToFalse) {
  EXPECT_FALSE(ctx_->editor_manager->show_grid());
}

TEST_F(TransformToolbarTest, TogglingShowGridCheckboxSetsShowGrid) {
  dynamic payload;
  payload["value"_key] = true;
  fire("show_grid", "changed"_key, payload);
  EXPECT_TRUE(ctx_->editor_manager->show_grid());

  payload["value"_key] = false;
  fire("show_grid", "changed"_key, payload);
  EXPECT_FALSE(ctx_->editor_manager->show_grid());
}
