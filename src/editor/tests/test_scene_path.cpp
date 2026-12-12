// MIT License © 2026 Binary Dice Games
#include <gtest/gtest.h>

#include "src/editor/scene_path.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/object.hpp"
#include "src/scene/scene.hpp"
#include "src/server/genie_context.hpp"
#include "src/server/scene_manager.hpp"
#include "src/server/tests/genie_server_test_fixture.hpp"

#include "src/rmi/rmi.hpp"

#include <memory>

using namespace bdg::bison;
using namespace bdg::bison::rmi;

namespace genie = bdg::genie;
namespace wish = bdg::wish;
namespace bison = bdg::bison;
namespace test = bdg::genie::test;

namespace {

// A headless genie::server session's genie::context (scene_manager/
// editor_manager wired up exactly as production code sees it --
// GenieSessionTest), with a "Demo" scene (one layer "L" containing
// one object created via object::create()) loaded through scene_manager --
// the same save-then-load round trip production code uses.
struct ScenePathTest : public test::GenieSessionTest {
  bison::key_t obj_id{0U};

  void SetUp() override {
    test::GenieSessionTest::SetUp();

    auto s = dynamic::instantiate<genie::scene>("genie"_key, "Scene"_key);
    auto lyr = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
    auto obj = genie::object::create("Solo");
    obj_id = (*obj)["id"_key].as<bison::key_t>();
    lyr->add_object("obj"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});
    s->add_layer("L"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(lyr)});
    s->save("scene.bin", ctx_->resource_dir);
    ctx_->scene_manager->load("scene.bin", "Demo"_key);
  }
};

} // namespace

// ── resolve_object() ─────────────────────────────────────────────────────────

TEST_F(ScenePathTest, ResolveObjectFindsAKnownObjectInALoadedScene) {
  auto* obj = genie::resolve_object(*ctx_, genie::object_ref{"Demo"_key, obj_id});
  ASSERT_NE(obj, nullptr);
  EXPECT_EQ((*obj)["name"_key].as<std::string>(), "Solo");
}

TEST_F(ScenePathTest, ResolveObjectReturnsNullForAnUnknownId) {
  auto* obj = genie::resolve_object(*ctx_, genie::object_ref{"Demo"_key, bison::key_t{999999u}});
  EXPECT_EQ(obj, nullptr);
}

TEST_F(ScenePathTest, ResolveObjectReturnsNullForAnUnknownScene) {
  auto* obj = genie::resolve_object(*ctx_, genie::object_ref{"NoSuchScene"_key, obj_id});
  EXPECT_EQ(obj, nullptr);
}

// ── resolve_layer() ──────────────────────────────────────────────────────────

TEST_F(ScenePathTest, ResolveLayerFindsAKnownLayerInALoadedScene) {
  auto* lyr = genie::resolve_layer(*ctx_, "Demo"_key, "L"_key);
  EXPECT_NE(lyr, nullptr);
}

TEST_F(ScenePathTest, ResolveLayerReturnsNullForAnUnknownKey) {
  auto* lyr = genie::resolve_layer(*ctx_, "Demo"_key, "NoSuchLayer"_key);
  EXPECT_EQ(lyr, nullptr);
}

TEST_F(ScenePathTest, ResolveLayerReturnsNullForAnUnknownScene) {
  auto* lyr = genie::resolve_layer(*ctx_, "NoSuchScene"_key, "L"_key);
  EXPECT_EQ(lyr, nullptr);
}
