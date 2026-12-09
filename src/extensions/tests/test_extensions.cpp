// MIT License © 2026 Binary Dice Games
// Project extensions (spec/41_project_extensions/PLAN.md): registry, server
// and scene hooks, missing extensions, and the platformer example from
// tests/fixtures/extensions built the way a project's src/ folder is.
#include <gtest/gtest.h>

#include "src/editor/editor_command.hpp"
#include "src/editor/editor_manager.hpp"
#include "src/extensions/extension_host.hpp"
#include "src/input/input_action_map.hpp"
#include "src/input/input_manager.hpp"
#include "src/math/field_vector_view.hpp"
#include "src/physics/physics_manager.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/object.hpp"
#include "src/scene/pose_component.hpp"
#include "src/scene/rigidbody_component.hpp"
#include "src/scene/scene.hpp"
#include "src/server/genie_registry.hpp"
#include "src/server/scene_manager.hpp"
#include "src/server/tests/genie_server_test_fixture.hpp"

#include <filesystem>
#include <stdexcept>
#include <string>
#include <vector>

using namespace bdg::bison;
namespace genie = bdg::genie;
namespace bison = bdg::bison;
namespace ext = bdg::genie::extension_registry;
namespace test = bdg::genie::test;
namespace wish = bdg::wish;

extern "C" genie::extension* genie_extension_create_platformer();

namespace {

constexpr float kDt = 1.0f / 60.0f;

/// Records every hook call; optionally throws.
struct recorder : genie::extension {
  explicit recorder(std::vector<std::string>& log, std::string label = "rec") : log_(log), label_(std::move(label)) {}

  const char* name() const override { return label_.c_str(); }
  void register_classes() override { ++registrations; }
  void on_app_init(const genie::extension_app_info& info) override {
    log_.push_back(label_ + (info.editor ? ":init-editor" : ":init"));
    if (throw_on_init)
      throw std::runtime_error("boom");
  }
  void on_app_close() override { log_.push_back(label_ + ":close"); }
  void on_session_created(genie::context& ctx) override {
    managers_present = ctx.scene_manager && ctx.input_manager && ctx.physics_manager;
    log_.push_back(label_ + ":session+");
  }
  void on_session_destroyed(genie::context&) override { log_.push_back(label_ + ":session-"); }
  void on_scene_start(genie::context&, genie::scene&) override { log_.push_back(label_ + ":start"); }
  void on_tick(genie::context&, genie::scene&, float dt) override {
    dts.push_back(dt);
    if (throw_on_tick)
      throw std::runtime_error("tick boom");
  }
  void on_scene_stop(genie::context&) override { log_.push_back(label_ + ":stop"); }

  std::vector<std::string>& log_;
  std::string label_;
  std::vector<float> dts;
  int registrations = 0;
  bool managers_present = false;
  bool throw_on_init = false;
  bool throw_on_tick = false;
};

recorder* install_recorder(std::vector<std::string>& log, const std::string& id) {
  auto owned = std::make_unique<recorder>(log, id);
  auto* raw = owned.get();
  EXPECT_TRUE(ext::install(id, std::move(owned)));
  return raw;
}

void install_platformer() {
  ext::install("platformer", std::unique_ptr<genie::extension>(genie_extension_create_platformer()));
  genie::register_engine_classes();
}

struct duplicate_extension : genie::extension {
  explicit duplicate_extension(bison::key_t klass) : klass_(klass) {}
  const char* name() const override { return "copycat"; }
  void register_classes() override {
    genie::register_component_class(dynamic_ptr{klass_, {}}, {});
  }
  bison::key_t klass_;
};

dynamic_ptr as_dynamic(const auto& p) {
  return dynamic_ptr{std::static_pointer_cast<dynamic>(p)};
}

} // namespace

// ── Registry ─────────────────────────────────────────────────────────────────

TEST(ExtensionRegistryTest, IdOrderedAndInstallingTwiceIsRejected) {
  std::vector<std::string> log;
  install_recorder(log, "b");
  install_recorder(log, "a");
  EXPECT_FALSE(ext::install("a", std::make_unique<recorder>(log)));
  std::vector<std::string> names;
  for (const auto& e : ext::installed())
    if (std::string{e->name()} == "a" || std::string{e->name()} == "b")
      names.emplace_back(e->name());
  EXPECT_EQ(names, (std::vector<std::string>{"a", "b"}));
  ext::remove("a");
  ext::remove("b");
}

TEST(ExtensionRegistryTest, ClassesRegisterOnceEvenWhenInstalledLate) {
  genie::register_engine_classes();
  std::vector<std::string> log;
  auto* rec = install_recorder(log, "late");
  genie::register_engine_classes();
  genie::register_engine_classes();
  EXPECT_EQ(rec->registrations, 1);
  ext::remove("late");
}

TEST(ExtensionRegistryTest, ExampleComponentIsAListedComponentAndClonesToItsType) {
  install_platformer();
  auto comp = dynamic::create_instance("genie"_key, "PlatformerPlayerController"_key);
  ASSERT_TRUE(comp);
  ASSERT_NE(dynamic_cast<genie::component*>(comp.get()), nullptr);
  auto clone = comp->clone_ptr();
  EXPECT_EQ(typeid(*clone), typeid(*comp));
  EXPECT_FLOAT_EQ(clone->get_as<float>("run_speed"_key, 0.0f), 100.0f);
}

TEST(ExtensionRegistryTest, TakenClassNameFailsNamingBothOwners) {
  install_platformer();
  for (const auto& [klass, owner] : std::vector<std::pair<bison::key_t, std::string>>{
           {"PlatformerPlayerController"_rkey, "'platformer'"}, {"PoseComponent"_rkey, "the engine"}}) {
    ext::install("copycat", std::make_unique<duplicate_extension>(klass));
    try {
      genie::register_engine_classes();
      ADD_FAILURE() << "expected a duplicate class error";
    } catch (const std::runtime_error& e) {
      EXPECT_NE(std::string{e.what()}.find("copycat"), std::string::npos) << e.what();
      EXPECT_NE(std::string{e.what()}.find(owner), std::string::npos) << e.what();
    }
    ext::remove("copycat");
  }
}

// ── Server and session hooks ─────────────────────────────────────────────────

TEST(ExtensionServerTest, HooksRunInOrderAndStopTwiceClosesOnce) {
  std::vector<std::string> log;
  auto* rec = install_recorder(log, "x");
  {
    test::session_host host{std::make_unique<wish::null_renderer>()};
    host.start();
    ASSERT_NE(host.ctx, nullptr);
    EXPECT_TRUE(rec->managers_present);
    host.stop();
    host.stop();
  }
  EXPECT_EQ(log, (std::vector<std::string>{"x:init", "x:session+", "x:session-", "x:close"}));
  ext::remove("x");
}

TEST(ExtensionServerTest, ServerStopEndsLiveSessions) {
  std::vector<std::string> log;
  install_recorder(log, "x");
  bison::rmi::transport::memory_server_transport transport;
  test::tracking_server server{transport, std::make_unique<wish::null_renderer>()};
  server.set_editor_mode(true);
  server.start();
  genie::client client{transport.connect()};
  client.connect();
  ASSERT_NE(server.wait_for_session(), nullptr);
  server.stop();
  EXPECT_EQ(log, (std::vector<std::string>{"x:init-editor", "x:session+", "x:session-", "x:close"}));
  client.disconnect();
  ext::remove("x");
}

TEST(ExtensionServerTest, ThrowingInitFailsStartAndClosesTheInitializedOnes) {
  std::vector<std::string> log;
  install_recorder(log, "a");
  install_recorder(log, "b")->throw_on_init = true;
  bison::rmi::transport::memory_server_transport transport;
  genie::server server{transport, std::make_unique<wish::null_renderer>()};
  try {
    server.start();
    ADD_FAILURE() << "start() should have thrown";
  } catch (const std::runtime_error& e) {
    EXPECT_NE(std::string{e.what()}.find("'b'"), std::string::npos) << e.what();
  }
  server.stop();
  EXPECT_EQ(log, (std::vector<std::string>{"a:init", "b:init", "a:close"}));
  ext::remove("a");
  ext::remove("b");
}

// ── Scene and tick hooks ─────────────────────────────────────────────────────

class ExtensionSceneTest : public test::GenieSessionTest {
 protected:
  genie::scene_ptr make_scene(bison::key_t name) {
    auto sc = ctx_->scene_manager->create(name);
    auto layer = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
    sc->add_layer("L"_key, as_dynamic(layer));
    return sc;
  }
};

TEST_F(ExtensionSceneTest, StartAndStopArePairedAndDtIsCapped) {
  std::vector<std::string> log;
  auto* rec = install_recorder(log, "s");
  auto first = make_scene("First"_key);
  auto second = make_scene("Second"_key);
  auto& host = *ctx_->extensions;

  host.stop_scene(*ctx_); // nothing started: no call
  host.debug_step(*ctx_, first, kDt);
  host.debug_step(*ctx_, first, 5.0f);
  host.debug_step(*ctx_, second, kDt); // switch
  host.stop_scene(*ctx_);
  host.stop_scene(*ctx_);
  EXPECT_EQ(log, (std::vector<std::string>{"s:start", "s:stop", "s:start", "s:stop"}));
  ASSERT_EQ(rec->dts.size(), 3u);
  EXPECT_FLOAT_EQ(rec->dts[1], genie::extension_host::kMaxDtSeconds);
  ext::remove("s");
}

TEST_F(ExtensionSceneTest, SwitchingTheActiveSceneStopsIt) {
  std::vector<std::string> log;
  install_recorder(log, "s");
  make_scene("First"_key);
  make_scene("Second"_key);
  ctx_->scene_manager->set_active("First"_key);
  ctx_->extensions->debug_step(*ctx_, ctx_->begin_scene_frame(), kDt);
  ctx_->scene_manager->set_active("Second"_key);
  ctx_->begin_scene_frame();
  EXPECT_EQ(log, (std::vector<std::string>{"s:start", "s:stop"}));
  ext::remove("s");
}

TEST_F(ExtensionSceneTest, ResetClockGivesTheFixedStepAndThrowingTickIsContained) {
  std::vector<std::string> log;
  auto* rec = install_recorder(log, "s");
  rec->throw_on_tick = true;
  auto sc = make_scene("First"_key);
  ctx_->extensions->reset_clock(kDt);
  EXPECT_NO_THROW(ctx_->extensions->tick(*ctx_, sc));
  ctx_->extensions->reset_clock(0.0f);
  EXPECT_NO_THROW(ctx_->extensions->tick(*ctx_, sc));
  ASSERT_EQ(rec->dts.size(), 2u);
  EXPECT_FLOAT_EQ(rec->dts[0], kDt);
  EXPECT_LT(rec->dts[1], genie::extension_host::kMaxDtSeconds);
  ext::remove("s");
}

TEST_F(ExtensionSceneTest, SessionStateIsKeptPerExtensionAndType) {
  std::vector<std::string> log;
  recorder a{log}, b{log};
  ctx_->extensions->state<int>(a) = 7;
  EXPECT_EQ(ctx_->extensions->state<int>(a), 7);
  EXPECT_EQ(ctx_->extensions->state<int>(b), 0);
  genie::extension_host other;
  EXPECT_EQ(other.state<int>(a), 0);
}

// ── Missing extension ────────────────────────────────────────────────────────

TEST(ExtensionMissingTest, UnknownComponentIsInactiveButSurvivesSaveAndLoad) {
  genie::register_engine_classes();
  const auto dir = std::filesystem::temp_directory_path() / "genie_ext_missing";
  std::filesystem::create_directories(dir);

  auto sc = dynamic::instantiate<genie::scene>("genie"_key, "Scene"_key);
  auto layer = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
  sc->add_layer("L"_key, as_dynamic(layer));
  auto obj = genie::object::create("hero");
  dynamic_ptr comp{std::make_shared<dynamic>(dynamic::instantiate("genie"_key, "NotBuiltComponent"_rkey))};
  (*comp)["power"_rkey] = 42.0f;
  obj->set_component("NotBuiltComponent"_key, comp);
  layer->add_object("hero"_key, as_dynamic(obj));
  sc->save("a.scene", dir);

  for (const auto& [from, to] : std::vector<std::pair<std::string, std::string>>{
           {"a.scene", "b.scene"}, {"b.scene", "c.scene"}}) {
    auto loaded = genie::scene::load(from, dir);
    genie::object* hero = nullptr;
    loaded->for_each_layer_ordered([&](bison::key_t, genie::layer& l) {
      l.for_each_descendant([&](genie::object& o) { hero = &o; });
    });
    ASSERT_NE(hero, nullptr);
    EXPECT_EQ(hero->find_component("NotBuiltComponent"_key), nullptr);
    auto* comps = hero->findField<dynamic_ptr>("components"_key);
    ASSERT_TRUE(comps && *comps);
    auto* kept = (*comps)->findField<dynamic_ptr>("NotBuiltComponent"_key);
    ASSERT_TRUE(kept && *kept);
    EXPECT_FLOAT_EQ((*kept)->get_as<float>("power"_key, 0.0f), 42.0f);
    loaded->save(to, dir);
  }
  std::filesystem::remove_all(dir);
}

// ── The platformer example ───────────────────────────────────────────────────

class PlatformerTest : public ExtensionSceneTest {
 protected:
  void SetUp() override {
    install_platformer();
    ExtensionSceneTest::SetUp();
    add_input();
    sc_ = make_scene("Main"_key);
    sc_->for_each_layer_ordered([&](bison::key_t, genie::layer& l) { layer_ = &l; });
    add_body("ground", "Static"_key, 0.0f, 10.0f, 400.0f, 20.0f); // top at y = 0
  }

  void TearDown() override {
    ExtensionSceneTest::TearDown();
    ext::remove("platformer");
  }

  void add_input() {
    auto map = dynamic::instantiate<genie::input_action_map>("genie"_key, "InputActionMap"_key);
    (*map)["name"_key] = std::string{"Player"};
    const auto action = [&](const std::string& name, bison::key_t kind, bison::key_t control) {
      auto a = dynamic::instantiate<genie::input_action>("genie"_key, "InputAction"_key);
      (*a)["name"_key] = name;
      (*a)["kind"_key] = kind;
      auto binding = dynamic::instantiate<genie::input_binding>("genie"_key, "InputBinding"_key);
      (*binding)["device"_key] = "keyboard"_key;
      (*binding)["control"_key] = control;
      (*binding)["axis_role"_key] = "none"_key;
      (*binding)["scale"_key] = 1.0f;
      a->add_binding(bison::key_t{0U}, as_dynamic(binding));
      map->add_action(as_dynamic(a));
    };
    action("move", "axis1d"_key, bison::key_t{"d"});
    action("jump", "button"_key, bison::key_t{"space"});
    ctx_->input_manager->add_action_map(as_dynamic(map));
    ctx_->input_manager->enable_action_map("Player");
  }

  std::shared_ptr<genie::object> add_body(const std::string& name, bison::key_t type, float x, float y, float w, float h) {
    auto obj = genie::object::create(name);
    auto pose = dynamic::instantiate<genie::pose_component>("genie"_key, "PoseComponent"_key);
    pose->set_position(x, y);
    obj->set_component("PoseComponent"_key, as_dynamic(pose));
    auto body = dynamic::instantiate<genie::rigidbody_component>("genie"_key, "RigidbodyComponent"_key);
    (*body)["body_type"_key] = type;
    (*body)["width"_key] = w;
    (*body)["height"_key] = h;
    (*body)["fixed_rotation"_key] = true;
    obj->set_component("RigidbodyComponent"_key, as_dynamic(body));
    layer_->add_object(bison::key_t{name}, as_dynamic(obj));
    sc_->reindex_objects();
    return obj;
  }

  static genie::vec2 position(genie::object& obj) {
    auto* pose = dynamic_cast<genie::pose_component*>(obj.find_component("PoseComponent"_key));
    return static_cast<genie::vec2>(genie::vec2_field_view((*pose)["position"_key]));
  }

  /// The engine's frame order: input, extensions, physics.
  void frames(int n) {
    for (int i = 0; i < n; ++i) {
      ctx_->input_manager->debug_tick();
      ctx_->extensions->debug_step(*ctx_, sc_, kDt);
      ctx_->physics_manager->debug_step(*sc_, kDt);
    }
  }

  genie::scene_ptr sc_;
  genie::layer* layer_ = nullptr;
};

TEST_F(PlatformerTest, EditorAddsTheComponentAndItRunsAndJumpsOnlyWhenGrounded) {
  auto hero = add_body("hero", "Dynamic"_key, 0.0f, -5.0f, 10.0f, 10.0f);
  const genie::object_ref ref{"Main"_key, hero->id()};
  ctx_->editor_manager->execute(
      *ctx_, std::make_unique<genie::add_component_command>(ref, "PlatformerPlayerController"_key));
  ASSERT_NE(hero->find_component("PlatformerPlayerController"_key), nullptr);
  ASSERT_TRUE(ctx_->editor_manager->undo(*ctx_));
  EXPECT_EQ(hero->find_component("PlatformerPlayerController"_key), nullptr);
  ASSERT_TRUE(ctx_->editor_manager->redo(*ctx_));
  auto* controller = hero->find_component("PlatformerPlayerController"_key);
  ASSERT_NE(controller, nullptr);
  (*controller)["run_speed"_key] = 30.0f;
  (*controller)["jump_speed"_key] = 20.0f;

  frames(30); // settle
  const genie::vec2 rest = position(*hero);

  ctx_->input_manager->debug_set_key_down(bison::key_t{"d"}, true);
  frames(10);
  EXPECT_GT(position(*hero).x, rest.x + 2.0f);
  ctx_->input_manager->debug_set_key_down(bison::key_t{"d"}, false);

  ctx_->input_manager->debug_set_key_down(bison::key_t{"space"}, true);
  frames(30);
  const float risen = position(*hero).y;
  EXPECT_LT(risen, rest.y - 5.0f); // up is -y
  // Still held in mid-air: gravity (10/s2) only slows the rise, no new jump
  // resets the speed, so the peak stays near v^2 / 2g = 20 units.
  frames(240);
  ctx_->input_manager->debug_set_key_down(bison::key_t{"space"}, false);
  frames(600);
  EXPECT_GT(position(*hero).y, rest.y - 1.0f);

  ctx_->input_manager->debug_set_key_down(bison::key_t{"space"}, true);
  float highest = rest.y;
  for (int i = 0; i < 120; ++i) {
    frames(1);
    highest = std::min(highest, position(*hero).y);
  }
  EXPECT_GT(highest, rest.y - 25.0f) << "jumped again while airborne";
}
