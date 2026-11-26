// MIT License © 2026 Binary Dice Games
#include <gtest/gtest.h>

#include "src/editor/editor_manager.hpp"
#include "src/editor/nav_mesh_editor_window.hpp"
#include "src/navigation/nav_manager.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/object.hpp"
#include "src/scene/pose_component.hpp"
#include "src/scene/rigidbody_component.hpp"
#include "src/scene/scene.hpp"
#include "src/server/genie_context.hpp"
#include "src/server/tests/genie_server_test_fixture.hpp"

#include "src/rmi/rmi.hpp"

#include <memory>
#include <optional>
#include <string>
#include <vector>

using namespace bdg::bison;
using namespace bdg::bison::rmi;

namespace genie = bdg::genie;
namespace wish = bdg::wish;
namespace bison = bdg::bison;
namespace test = bdg::genie::test;

namespace {

// A "Demo" scene (one Static 20x20 box obstacle at the origin, in layer "L")
// loaded and a NavMeshEditorWindow instantiated and pointed at it --
// exercises the exact same instantiate()/init()/on_event() path production
// code goes through: a genie::client instantiating it over RMI against a
// headless genie::server (GenieSessionTest, mirroring HierarchyWindowTest/
// TransformToolbarTest).
class NavMeshEditorWindowTest : public test::GenieSessionTest {
  using proxy_t = bison::rmi::proxy::dynamic;

 protected:
  void SetUp() override {
    test::GenieSessionTest::SetUp();

    auto s = dynamic::instantiate<genie::scene>("genie"_key, "Scene"_key);
    auto lyr = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);

    auto wall = genie::object::create("Wall");
    auto pose = dynamic::instantiate<genie::pose_component>("genie"_key, "PoseComponent"_key);
    pose->set_position(0.0f, 0.0f);
    wall->set_component("PoseComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(pose)});
    auto rb = dynamic::instantiate<genie::rigidbody_component>("genie"_key, "RigidbodyComponent"_key);
    (*rb)["body_type"_key] = "Static"_key;
    (*rb)["width"_key] = 20.0f;
    (*rb)["height"_key] = 20.0f;
    wall->set_component("RigidbodyComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(rb)});
    lyr->add_object("Wall"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(wall)});

    s->add_layer("L"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(lyr)});
    s->save("scene.bin", ctx_->resource_dir);
    ctx_->scene_manager->load("scene.bin", "Demo"_key);

    proxy_.emplace(
        client_->instantiate("genie"_key, "NavMeshEditorWindow"_key).get());
    ASSERT_TRUE(proxy_->valid());
    root_ = test::find_form_root(ctx_->ui_objects);
    ASSERT_FALSE(root_.empty());

    dynamic params;
    params["scene"_key] = std::string{"Demo"};
    proxy_->set(std::move(params)).get();
  }

  void TearDown() override {
    proxy_.reset();
    test::GenieSessionTest::TearDown();
  }

  bison::key_t widget_id(const std::string& path) const {
    auto it = ctx_->ui_objects.find(root_ + "." + path);
    if (it == ctx_->ui_objects.end() || !it->second)
      return bison::key_t{};
    return (*it->second)["__wish_id"_key].as<bison::key_t>();
  }

  // Simulates the client having already committed a value edit -- exactly
  // like TransformToolbarTest's ChangingRenderModeComboSetsDebugView test
  // relies on the payload being "already applied client-side" by the time
  // on_event() fires, this writes straight into the widget's own stored
  // field rather than routing through a real SetField RMI call.
  template <typename T>
  void set_widget_value(const std::string& path, T value) {
    auto it = ctx_->ui_objects.find(root_ + "." + path);
    ASSERT_NE(it, ctx_->ui_objects.end());
    (*it->second)["value"_key] = value;
  }

  std::string widget_text(const std::string& path) const {
    auto it = ctx_->ui_objects.find(root_ + "." + path);
    if (it == ctx_->ui_objects.end() || !it->second)
      return {};
    return (*it->second)["text"_key].as<std::string>();
  }

  void fire(const std::string& widget_path, bison::key_t event_name, dynamic payload = dynamic{}) {
    auto id = widget_id(widget_path);
    auto h = ctx_->top_level_handlers.find(root_);
    ASSERT_NE(h, ctx_->top_level_handlers.end());
    h->second->on_event(id, event_name, std::move(payload));
  }

  std::optional<proxy_t> proxy_;
  std::string root_;
};

} // namespace

// ── Tree construction ────────────────────────────────────────────────────

TEST_F(NavMeshEditorWindowTest, InstantiationBuildsExpectedWidgetTree) {
  EXPECT_TRUE(ctx_->ui_objects.count(root_ + ".vbox.bake.grid.cell_size_row.cell_size"));
  EXPECT_TRUE(ctx_->ui_objects.count(root_ + ".vbox.bake.grid.mode_row.mode"));
  EXPECT_TRUE(ctx_->ui_objects.count(root_ + ".vbox.bake.btn_bake"));
  EXPECT_TRUE(ctx_->ui_objects.count(root_ + ".vbox.test.grid.show_overlay_row.show_overlay"));
  EXPECT_TRUE(ctx_->ui_objects.count(root_ + ".vbox.test.btn_find_path"));
  EXPECT_TRUE(ctx_->ui_objects.count(root_ + ".vbox.status"));
}

TEST_F(NavMeshEditorWindowTest, ControlsRepopulateFromTheScenesOwnPersistedDefaults) {
  auto it = ctx_->ui_objects.find(root_ + ".vbox.bake.grid.cell_size_row.cell_size");
  ASSERT_NE(it, ctx_->ui_objects.end());
  EXPECT_FLOAT_EQ((*it->second)["value"_key].as<float>(), 32.0f); // scene::"nav_grid_cell_size"'s own default.
}

// ── Bake ──────────────────────────────────────────────────────────────────

TEST_F(NavMeshEditorWindowTest, ClickingBakeBakesTheSceneAndReportsCellCount) {
  set_widget_value("vbox.bake.grid.cell_size_row.cell_size", 10.0f);

  fire("vbox.bake.btn_bake", "clicked"_key);

  genie::scene_ptr sc = ctx_->scene_manager->find("Demo"_key);
  ASSERT_NE(sc, nullptr);
  ASSERT_TRUE(ctx_->nav_manager->debug_is_baked(*sc));
  EXPECT_GT(ctx_->nav_manager->debug_cell_count(*sc), 0u);
  EXPECT_NE(widget_text("vbox.status").find("Baked"), std::string::npos);
}

TEST_F(NavMeshEditorWindowTest, ClickingBakePersistsControlsBackOntoTheSceneFields) {
  set_widget_value("vbox.bake.grid.cell_size_row.cell_size", 8.0f);
  fire("vbox.bake.btn_bake", "clicked"_key);

  genie::scene_ptr sc = ctx_->scene_manager->find("Demo"_key);
  ASSERT_NE(sc, nullptr);
  EXPECT_FLOAT_EQ((*sc)["nav_grid_cell_size"_key].as<float>(), 8.0f);
}

// ── Find Path ─────────────────────────────────────────────────────────────

TEST_F(NavMeshEditorWindowTest, FindPathBeforeBakingReportsBakeFirst) {
  fire("vbox.test.btn_find_path", "clicked"_key);
  EXPECT_NE(widget_text("vbox.status").find("Bake"), std::string::npos);
}

TEST_F(NavMeshEditorWindowTest, FindPathAfterBakingRoutesAroundTheObstacleAndFeedsTheOverlay) {
  set_widget_value("vbox.bake.grid.cell_size_row.cell_size", 5.0f);
  fire("vbox.bake.btn_bake", "clicked"_key);

  set_widget_value("vbox.test.grid.start_row.start", std::vector<float>{-30.0f, 0.0f});
  set_widget_value("vbox.test.grid.end_row.end", std::vector<float>{30.0f, 0.0f});
  fire("vbox.test.btn_find_path", "clicked"_key);

  EXPECT_NE(widget_text("vbox.status").find("Path found"), std::string::npos);
  std::vector<genie::vec2> path = ctx_->editor_manager->nav_test_path();
  EXPECT_GE(path.size(), 2u);
}

// ── Show Nav Overlay checkbox ─────────────────────────────────────────────

TEST_F(NavMeshEditorWindowTest, ShowNavOverlayDefaultsFalseAndTracksTheCheckbox) {
  EXPECT_FALSE(ctx_->editor_manager->show_nav_overlay());

  dynamic payload;
  payload["value"_key] = true;
  fire("vbox.test.grid.show_overlay_row.show_overlay", "changed"_key, std::move(payload));
  EXPECT_TRUE(ctx_->editor_manager->show_nav_overlay());
}
