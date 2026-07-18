// MIT License © 2026 Binary Dice Games
#include <gtest/gtest.h>

#include "src/editor/scene_path.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/object.hpp"
#include "src/scene/scene.hpp"
#include "src/server/genie_context.hpp"
#include "src/server/genie_server.hpp"

#include "src/rmi/rmi.hpp"

#include <memory>
#include <mutex>
#include <vector>

using namespace bdg::bison;
using namespace bdg::bison::rmi;
using namespace bdg::bison::rmi::transport;

namespace genie = bdg::genie;
namespace wish = bdg::wish;
namespace bison = bdg::bison;

namespace {

// Captures the real genie::context (with scene_manager/editor_manager
// wired up exactly as production code sees it) handed to on_session_created --
// mirrors src/server/tests/test_genie_context.cpp's tracking_server.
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

// One connected session's genie::context, with a "Demo" scene (one layer
// "L" containing one object created via object::create()) loaded through
// scene_manager -- the same save-then-load round trip production code uses.
struct ScenePathTest : public ::testing::Test {
  memory_server_transport transport;
  std::unique_ptr<tracking_server> srv;
  std::unique_ptr<client> conn;
  genie::context* ctx = nullptr;
  bison::key_t obj_id{0U};

  void SetUp() override {
    srv = std::make_unique<tracking_server>(transport, std::make_unique<wish::null_renderer>());
    srv->start();
    conn = std::make_unique<client>(transport.connect());
    conn->connect();

    {
      std::lock_guard<std::mutex> lk(srv->mtx);
      ASSERT_EQ(srv->sessions.size(), 1u);
      ctx = srv->sessions[0];
    }

    auto s = dynamic::instantiate<genie::scene>("genie"_key, "Scene"_key);
    auto lyr = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
    auto obj = genie::object::create("Solo");
    obj_id = (*obj)["id"_key].as<bison::key_t>();
    lyr->add_object("obj"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});
    s->add_layer("L"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(lyr)});
    s->save("scene.bin", ctx->resource_dir);
    ctx->scene_manager->load("scene.bin", "Demo"_key);
  }

  void TearDown() override {
    conn->disconnect();
    conn.reset();
    srv->stop();
  }
};

} // namespace

// ── resolve_object() ─────────────────────────────────────────────────────────

TEST_F(ScenePathTest, ResolveObjectFindsAKnownObjectInALoadedScene) {
  auto* obj = genie::resolve_object(*ctx, genie::object_ref{"Demo"_key, obj_id});
  ASSERT_NE(obj, nullptr);
  EXPECT_EQ((*obj)["name"_key].as<std::string>(), "Solo");
}

TEST_F(ScenePathTest, ResolveObjectReturnsNullForAnUnknownId) {
  auto* obj = genie::resolve_object(*ctx, genie::object_ref{"Demo"_key, bison::key_t{999999u}});
  EXPECT_EQ(obj, nullptr);
}

TEST_F(ScenePathTest, ResolveObjectReturnsNullForAnUnknownScene) {
  auto* obj = genie::resolve_object(*ctx, genie::object_ref{"NoSuchScene"_key, obj_id});
  EXPECT_EQ(obj, nullptr);
}

// ── resolve_layer() ──────────────────────────────────────────────────────────

TEST_F(ScenePathTest, ResolveLayerFindsAKnownLayerInALoadedScene) {
  auto* lyr = genie::resolve_layer(*ctx, "Demo"_key, "L"_key);
  EXPECT_NE(lyr, nullptr);
}

TEST_F(ScenePathTest, ResolveLayerReturnsNullForAnUnknownKey) {
  auto* lyr = genie::resolve_layer(*ctx, "Demo"_key, "NoSuchLayer"_key);
  EXPECT_EQ(lyr, nullptr);
}

TEST_F(ScenePathTest, ResolveLayerReturnsNullForAnUnknownScene) {
  auto* lyr = genie::resolve_layer(*ctx, "NoSuchScene"_key, "L"_key);
  EXPECT_EQ(lyr, nullptr);
}
