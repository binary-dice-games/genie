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
// "Demo" scene (one Static 20x20 box obstacle at the origin, in layer "L")
// loaded and a NavMeshEditorWindow instantiated and pointed at it --
// exercises the exact same instantiate()/init()/on_event() path production
// code goes through, mirroring HierarchyWindowTest/TransformToolbarTest.
class NavMeshEditorWindowTest : public ::testing::Test {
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

    auto s = dynamic::instantiate<genie::scene>("genie"_key, "Scene"_key);
    auto lyr = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);

    auto wall = genie::object::create("Wall");
    auto pose = dynamic::instantiate<genie::pose_component>("genie"_key, "PoseComponent"_key);
    (*pose)["position_x"_key] = 0.0f;
    (*pose)["position_y"_key] = 0.0f;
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

    proxy_.emplace(client_->instantiate("genie"_key, "NavMeshEditorWindow"_key).get());
    ASSERT_TRUE(proxy_->valid());
    root_ = find_form_root(ctx_->ui_objects);
    ASSERT_FALSE(root_.empty());

    dynamic params;
    params["scene"_key] = std::string{"Demo"};
    proxy_->set(std::move(params)).get();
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

  memory_server_transport transport_;
  std::unique_ptr<tracking_server> srv_;
  std::unique_ptr<client> client_;
  std::optional<proxy_t> proxy_;
  std::string root_;
  genie::context* ctx_ = nullptr;
};

} // namespace

// ── Tree construction ────────────────────────────────────────────────────

TEST_F(NavMeshEditorWindowTest, InstantiationBuildsExpectedWidgetTree) {
  EXPECT_TRUE(ctx_->ui_objects.count(root_ + ".vbox.cell_size"));
  EXPECT_TRUE(ctx_->ui_objects.count(root_ + ".vbox.mode"));
  EXPECT_TRUE(ctx_->ui_objects.count(root_ + ".vbox.btn_bake"));
  EXPECT_TRUE(ctx_->ui_objects.count(root_ + ".vbox.show_overlay"));
  EXPECT_TRUE(ctx_->ui_objects.count(root_ + ".vbox.btn_find_path"));
  EXPECT_TRUE(ctx_->ui_objects.count(root_ + ".vbox.status"));
}

TEST_F(NavMeshEditorWindowTest, ControlsRepopulateFromTheScenesOwnPersistedDefaults) {
  auto it = ctx_->ui_objects.find(root_ + ".vbox.cell_size");
  ASSERT_NE(it, ctx_->ui_objects.end());
  EXPECT_FLOAT_EQ((*it->second)["value"_key].as<float>(), 32.0f); // scene::"nav_grid_cell_size"'s own default.
}

// ── Bake ──────────────────────────────────────────────────────────────────

TEST_F(NavMeshEditorWindowTest, ClickingBakeBakesTheSceneAndReportsCellCount) {
  set_widget_value("vbox.cell_size", 10.0f);

  fire("vbox.btn_bake", "clicked"_key);

  genie::scene_ptr sc = ctx_->scene_manager->find("Demo"_key);
  ASSERT_NE(sc, nullptr);
  ASSERT_TRUE(ctx_->nav_manager->debug_is_baked(*sc));
  EXPECT_GT(ctx_->nav_manager->debug_cell_count(*sc), 0u);
  EXPECT_NE(widget_text("vbox.status").find("Baked"), std::string::npos);
}

TEST_F(NavMeshEditorWindowTest, ClickingBakePersistsControlsBackOntoTheSceneFields) {
  set_widget_value("vbox.cell_size", 8.0f);
  fire("vbox.btn_bake", "clicked"_key);

  genie::scene_ptr sc = ctx_->scene_manager->find("Demo"_key);
  ASSERT_NE(sc, nullptr);
  EXPECT_FLOAT_EQ((*sc)["nav_grid_cell_size"_key].as<float>(), 8.0f);
}

// ── Find Path ─────────────────────────────────────────────────────────────

TEST_F(NavMeshEditorWindowTest, FindPathBeforeBakingReportsBakeFirst) {
  fire("vbox.btn_find_path", "clicked"_key);
  EXPECT_NE(widget_text("vbox.status").find("Bake"), std::string::npos);
}

TEST_F(NavMeshEditorWindowTest, FindPathAfterBakingRoutesAroundTheObstacleAndFeedsTheOverlay) {
  set_widget_value("vbox.cell_size", 5.0f);
  fire("vbox.btn_bake", "clicked"_key);

  set_widget_value("vbox.start_x", -30.0f);
  set_widget_value("vbox.start_y", 0.0f);
  set_widget_value("vbox.end_x", 30.0f);
  set_widget_value("vbox.end_y", 0.0f);
  fire("vbox.btn_find_path", "clicked"_key);

  EXPECT_NE(widget_text("vbox.status").find("Path found"), std::string::npos);
  std::vector<genie::vec2> path = ctx_->editor_manager->nav_test_path();
  EXPECT_GE(path.size(), 2u);
}

// ── Show Nav Overlay checkbox ─────────────────────────────────────────────

TEST_F(NavMeshEditorWindowTest, ShowNavOverlayDefaultsFalseAndTracksTheCheckbox) {
  EXPECT_FALSE(ctx_->editor_manager->show_nav_overlay());

  dynamic payload;
  payload["value"_key] = true;
  fire("vbox.show_overlay", "changed"_key, std::move(payload));
  EXPECT_TRUE(ctx_->editor_manager->show_nav_overlay());
}
