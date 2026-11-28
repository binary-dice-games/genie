// MIT License © 2026 Binary Dice Games
/**
 * @file test_genie_app.cpp
 * @brief End-to-end test of the genie app's client half (app/demo_client)
 *        against a headless genie::server over memory_transport.
 */
#include <gtest/gtest.h>

#include "app/demo_client.hpp"
#include "src/assets/material_asset.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/object.hpp"
#include "src/scene/scene.hpp"
#include "src/server/tests/genie_server_test_fixture.hpp"

#include <ui/ui_element.hpp>

#include <memory>
#include <string>

using namespace bdg::bison;

namespace genie = bdg::genie;
namespace test = bdg::genie::test;

namespace {

class GenieAppTest : public test::GenieServerTest {
 protected:
  std::unique_ptr<genie::client> make_client(
      rmi::transport::memory_client_transport transport) override {
    return std::make_unique<genie::app::demo_client>(
        std::move(transport), GENIE_RESOURCES_DIR, [] { return true; });
  }

  void SetUp() override {
    test::GenieServerTest::SetUp();
    static_cast<genie::app::demo_client&>(*client_).setup();
  }

  // Number of rows in the Hierarchy window's table.
  // One TreeNode per addressable Hierarchy row (layers and objects), at
  // "<hierarchy root>.vbox.tree.rows.<index>".
  static size_t hierarchy_rows(genie::context& gs) {
    size_t n = 0;
    for (const auto& [path, elem] : gs.ui_objects) {
      if (path.rfind("__form_hierarchy_window_", 0) != 0)
        continue;
      auto at = path.find(".vbox.tree.rows.");
      if (at != std::string::npos && path.find('.', at + 16) == std::string::npos)
        ++n;
    }
    return n;
  }
};

} // namespace

TEST_F(GenieAppTest, ClientBuildsTheDemoSceneOnTheServer) {
  with_context([](genie::context& gs) {
    auto sc = gs.scene_manager->find(
        bdg::bison::key_t{genie::app::demo_client::kSceneName});
    ASSERT_NE(sc, nullptr);
    size_t objects = 0;
    sc->for_each_layer_ordered([&](bdg::bison::key_t, genie::layer& lyr) {
      if (auto* of = lyr.findField<dynamic_ptr>("objects"_key); of && *of) {
        (*of)->forEachChild<genie::object>(
            [&](bdg::bison::key_t, genie::object& o) {
              ++objects;
              // Every RMI-created object is addressable by the editor.
              EXPECT_NE(o.id(), bdg::bison::key_t{0U});
              EXPECT_EQ(sc->find_object(o.id()), &o);
            });
      }
    });
    EXPECT_EQ(objects, genie::app::demo_client::object_count());
  });
}

TEST_F(GenieAppTest, DemoMaterialsAreBakedFilesTheComponentsLoad) {
  // The demo uploads the baked assets/materials/*.mat; a Material component
  // loads its file the first time something resolves it (the renderer, here
  // an explicit resolve).
  ASSERT_TRUE(wait_until([](genie::context& gs) {
    auto a = gs.asset_manager->load("materials/Genie.mat", "MaterialAsset"_key);
    return a && a->state() == "loaded"_key;
  }));
  with_context([](genie::context& gs) {
    auto mat = std::dynamic_pointer_cast<genie::material_asset>(
        gs.asset_manager->find("materials/Genie.mat", "MaterialAsset"_key));
    ASSERT_NE(mat, nullptr);
    EXPECT_EQ(mat->atlas_path(), "textures/demo.atlas");
    EXPECT_EQ(mat->image_name(), "Genie");
    // The atlas itself was uploaded too, so it resolves.
    EXPECT_NE(mat->resolved_atlas(*gs.asset_manager), nullptr);
  });
}

TEST_F(GenieAppTest, ClientBuildsTheEditorUi) {
  with_context([](genie::context& gs) {
    bool has_viewport = false;
    for (const auto& [path, elem] : gs.ui_objects)
      if (elem &&
          elem->get_as<bdg::bison::key_t>(
              dynamic::CLASS, bdg::bison::key_t{}) == "Viewport"_key)
        has_viewport = true;
    EXPECT_TRUE(has_viewport);
    // Every layer row plus every object in them.
    EXPECT_EQ(hierarchy_rows(gs),
        genie::app::demo_client::layer_count() + genie::app::demo_client::object_count());
  });
}
