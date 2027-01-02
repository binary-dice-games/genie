// MIT License © 2026 Binary Dice Games
// End-to-end tests for script_manager: script assets attached through
// ScriptComponent, lifecycle callbacks, the bison bridge, engine event
// routing, generator coroutines and the genie API
// (spec/23_scripting/DESIGN.md sections 6-9, PLAN steps 3-10).
#include "src/scene/animation_component.hpp"
#include "src/server/package_manager.hpp"
#include "src/server/prefab_manager.hpp"
#include "src/assets/asset_manager.hpp"
#include "src/assets/script_asset.hpp"
#include "src/config/config.hpp"
#include "src/platform/platform.hpp"
#include "src/baked/baked_file.hpp"
#include "src/baked/baked_strings.hpp"
#include "src/baked/world_definition.hpp"
#include "src/input/cursor_manager.hpp"
#include "src/input/input_manager.hpp"
#include "src/events/event_manager.hpp"
#include "src/game_ui/ui_manager.hpp"
#include "src/persistence/settings_store.hpp"
#include "src/i18n/localization_manager.hpp"
#include "src/logging/genie_log.hpp"
#include "src/math/field_vector_view.hpp"
#include "src/navigation/nav_manager.hpp"
#include "src/physics/physics_manager.hpp"
#include "src/scene/camera_component.hpp"
#include "src/scene/component.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/text_component.hpp"
#include "src/scene/object.hpp"
#include "src/scene/path_mover.hpp"
#include "src/scene/pose_component.hpp"
#include "src/scene/tile_sprite_component.hpp"
#include "src/scene/tilemap_component.hpp"
#include "src/assets/tileset_asset.hpp"
#include "src/scene/rigidbody_component.hpp"
#include "src/loading/scene_loader.hpp"
#include "src/scene/scene.hpp"
#include "src/scene/script_component.hpp"
#include "src/scene/trigger_component.hpp"
#include "src/scene/vision_component.hpp"
#include "src/scene/vision_map_component.hpp"
#include "src/vision/vision_manager.hpp"
#include "src/scripting/coroutine_manager.hpp"
#include "src/scripting/script_attributes.hpp"
#include "src/scripting/script_manager.hpp"
#include "src/server/genie_registry.hpp"
#include "src/server/scene_manager.hpp"

#include "context/context.hpp"
#include "src/rmi/shared/ids.hpp"
#include "ui/ui_elements/object_inspector.hpp"

#include "tests/bake_fixture.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <regex>
#include <thread>

using namespace bdg::bison;
namespace genie = bdg::genie;
namespace wish = bdg::wish;
namespace fs = std::filesystem;

namespace {

constexpr float kDt = 1.0f / 60.0f;

class ScriptManagerTest : public ::testing::Test {
 protected:
  void SetUp() override {
    genie::register_engine_classes();
    // A fresh id per fixture: resource_dir is /tmp/wish_<id>, and parallel
    // test processes must not share it.
    sync_ = std::make_shared<wish::sync_context>(
        std::in_place,
        std::make_unique<wish::context>(
            bdg::bison::rmi::shared::generate_id()));
    res_ = wish::context_wlock {
      *sync_
    } -> resource_dir;
    assets_ = genie::asset_manager::instantiate(res_, sync_);
    scenes_ = genie::scene_manager::instantiate(res_);
    events_ = genie::event_manager::instantiate();
    coroutines_ = genie::coroutine_manager::instantiate();
    physics_ = genie::physics_manager::instantiate(events_);
    prefabs_ = genie::prefab_manager::instantiate(res_, assets_, scenes_, events_);
    // Loose-file mode with one declared package, "cave".
    write("assets/cave/cave.package.meta", "{}");
    genie::project loose;
    loose.assets_dir = res_ / "assets";
    loose.resources_dir = res_;
    packages_ = genie::package_manager::instantiate(std::make_shared<genie::file_system>(res_));
    packages_->configure(loose);
    localization_ = make_localization();
    make_manager();
    scene_ = scenes_->create("Main"_key);
    layer_ = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
    scene_->add_layer(
        "L"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(layer_)});
  }

  // Generous limits by default: tests run in parallel (and under Node for
  // wasm). Tests about timeouts pass their own limits.
  static genie::script_limits relaxed_limits() {
    genie::script_limits limits;
    limits.callback_ms = 2000;
    limits.frame_ms = 10000;
    return limits;
  }

  void make_manager(genie::script_limits limits = relaxed_limits()) {
    genie::script_services svc;
    svc.scenes = scenes_;
    svc.events = events_;
    svc.assets = assets_;
    svc.coroutines = coroutines_;
    svc.physics = physics_;
    vision_ = genie::vision_manager::instantiate(events_);
    vision_->set_scene_manager(scenes_);
    svc.vision = vision_;
    svc.nav = genie::nav_manager::instantiate(events_);
    svc.packages = packages_;
    cursor_ = genie::cursor_manager::instantiate(assets_);
    svc.cursor = cursor_;
    svc.localization = localization_;
    svc.ui = ui_;
    svc.time = time_;
    svc.settings = settings_;
    svc.resource_dir = res_;
    svc.make_prefab_instance = [p = prefabs_](const std::string& path) { return p->make_instance(path); };
    svc.request_quit = [this] { ++quit_requests_; };
    svc.open_url = [this](const std::string& url) {
      opened_urls_.push_back(url);
      return true;
    };
    scripts_ = genie::script_manager::instantiate(svc, limits);
  }

  /// English and Spanish string tables baked under res_/i18n.
  genie::localization_manager_ptr make_localization() {
    namespace baked = genie::baked;
    std::string error;
    fs::create_directories(res_ / "i18n");
    baked::string_table_record en;
    en.language = "en";
    en.entries = {{"HELLO", "Hello {0}"}, {"COINS.one", "{0} coin"}, {"COINS.other", "{0} coins"}};
    baked::string_table_record es;
    es.language = "es";
    es.entries = {{"HELLO", "Hola {0}"}, {"COINS.one", "{0} moneda"}, {"COINS.other", "{0} monedas"}};
    baked::language_index_record index;
    index.languages = {{"en", "English"}, {"es", "Espa\xC3\xB1ol"}};
    baked::write_file(res_ / "i18n/en.strings", baked::encode_string_table(en), error);
    baked::write_file(res_ / "i18n/es.strings", baked::encode_string_table(es), error);
    baked::write_file(res_ / "i18n/strings.languages", baked::encode_language_index(index), error);
    return genie::localization_manager::instantiate(std::make_shared<genie::file_system>(res_), events_);
  }

  void write(const std::string& rel, const std::string& text) {
    auto full = res_ / rel;
    fs::create_directories(full.parent_path());
    std::ofstream out(full, std::ios::binary | std::ios::trunc);
    out << text;
  }

  std::shared_ptr<genie::object> add_object(
      const std::string& name,
      float x,
      float y,
      std::vector<std::string> scripts = {}) {
    auto obj = genie::object::create(name);
    auto pose = dynamic::instantiate<genie::pose_component>(
        "genie"_key, "PoseComponent"_key);
    pose->set_position(x, y);
    obj->set_component(
        "PoseComponent"_key,
        dynamic_ptr{std::static_pointer_cast<dynamic>(pose)});
    if (!scripts.empty()) {
      auto sc = dynamic::instantiate<genie::script_component>(
          "genie"_key, "ScriptComponent"_key);
      for (const auto& s : scripts)
        sc->add_slot(s);
      obj->set_component(
          "ScriptComponent"_key,
          dynamic_ptr{std::static_pointer_cast<dynamic>(sc)});
    }
    layer_->add_object(
        bdg::bison::key_t{name},
        dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});
    scene_->reindex_objects();
    return obj;
  }

  void frames(int n, bool with_physics = false) {
    for (int i = 0; i < n; ++i) {
      scripts_->tick(kDt);
      coroutines_->debug_step(kDt);
      if (with_physics)
        physics_->debug_step(*scene_, kDt);
      scripts_->late_tick(kDt);
    }
  }

  dynamic_ptr state(const genie::object& obj, int slot = 0) {
    return scripts_->runtime()->script_state(obj.id().id, slot);
  }

  template <typename T>
  T var(
      const genie::object& obj,
      const char* name,
      T dflt = T{},
      int slot = 0) {
    auto s = state(obj, slot);
    return s ? s->get_as<T>(bdg::bison::key_t{name}, dflt) : dflt;
  }

  std::string slot_state(const genie::object& obj, int slot = 0) {
    for (const auto& s : scripts_->runtime()->status())
      if (s.object_id == obj.id().id && s.slot == slot)
        return s.state;
    return "none";
  }

  std::string slot_error(const genie::object& obj, int slot = 0) {
    for (const auto& s : scripts_->runtime()->status())
      if (s.object_id == obj.id().id && s.slot == slot)
        return s.error;
    return {};
  }

  static genie::vec2 position(genie::object& obj) {
    auto* pose = dynamic_cast<genie::pose_component*>(
        obj.find_component("PoseComponent"_key));
    return static_cast<genie::vec2>(
        genie::vec2_field_view((*pose)["position"_key]));
  }

  wish::sync_context_ptr sync_;
  fs::path res_;
  genie::asset_manager_ptr assets_;
  genie::cursor_manager_ptr cursor_;
  genie::scene_manager_ptr scenes_;
  genie::event_manager_ptr events_;
  genie::coroutine_manager_ptr coroutines_;
  genie::physics_manager_ptr physics_;
  genie::prefab_manager_ptr prefabs_;
  genie::package_manager_ptr packages_;
  genie::localization_manager_ptr localization_;
  genie::ui_manager_ptr ui_ = genie::ui_manager::instantiate();
  genie::game_time_ptr time_ = std::make_shared<genie::game_time>();
  genie::settings_store_ptr settings_ = genie::settings_store::instantiate({});
  genie::script_manager_ptr scripts_;
  genie::scene_ptr scene_;
  std::shared_ptr<genie::layer> layer_;
  genie::vision_manager_ptr vision_;
  std::vector<std::string> opened_urls_; ///< genie.open_url() calls
  int quit_requests_ = 0; ///< genie.app.quit() calls (script_services::request_quit)
};

} // namespace

// ── Lifecycle (DESIGN 8.1) ───────────────────────────────────────────────────

TEST_F(ScriptManagerTest, ScriptsDriveTheAnimationComponent) {
  write("scripts/anim.py", R"(
from genie import Behaviour
class Anim(Behaviour):
    def on_start(self):
        self.object.animation.play('jump', 0.25, False)
        self.now = self.object.animation.current()
)");
  auto obj = add_object("Hero", 0, 0, {"scripts/anim.py"});
  obj->set_component("AnimationComponent"_key, dynamic::create_instance("genie"_key, "AnimationComponent"_key));
  frames(2);
  EXPECT_EQ(slot_state(*obj), "ok") << slot_error(*obj);
  EXPECT_EQ(var<std::string>(*obj, "now"), "jump");
  auto* animation = dynamic_cast<genie::animation_component*>(obj->find_component("AnimationComponent"_key));
  const auto requests = animation->take_requests();
  ASSERT_EQ(requests.size(), 1u);
  EXPECT_EQ(requests[0].name, "jump");
  EXPECT_FLOAT_EQ(requests[0].seconds, 0.25f);
  EXPECT_EQ(requests[0].loop, std::optional<bool>{false});
}

TEST_F(ScriptManagerTest, SightCallbacksAndQueries) {
  write("assets/scripts/seen.py",
      "import genie\n"
      "class Seen(genie.Behaviour):\n"
      "    def on_create(self):\n"
      "        self.shown = 0\n"
      "        self.near = False\n"
      "        self.why = ''\n"
      "    def on_became_visible(self):\n"
      "        self.shown += 1\n"
      "    def on_tick(self, dt):\n"
      "        self.near = genie.vision.can_see(10.0, 0.0)\n"
      "        self.why = genie.vision.why(500.0, 0.0)\n"
      "        genie.vision.reveal(genie.scene.find('Fog'), [3, 4])\n");
  scenes_->set_active("Main"_key);
  auto viewer = add_object("Viewer", 0, 0);
  auto eye = dynamic::instantiate<genie::vision_component>("genie"_key, "VisionComponent"_key);
  viewer->set_component("VisionComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(eye)});
  auto enemy = add_object("Enemy", 100, 0, {"assets/scripts/seen.py"});
  auto target = dynamic::instantiate<genie::sight_target_component>("genie"_key, "SightTargetComponent"_key);
  enemy->set_component("SightTargetComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(target)});

  auto fog = add_object("Fog", 0, 0);
  auto map = dynamic::instantiate<genie::vision_map_component>("genie"_key, "VisionMapComponent"_key);
  fog->set_component("VisionMapComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(map)});

  frames(1);
  vision_->tick(*scene_, kDt);
  frames(1);
  EXPECT_TRUE(map->is_explored({3, 4})) << slot_error(*enemy);
  EXPECT_EQ(var<int64_t>(*enemy, "shown"), 1) << slot_state(*enemy);
  EXPECT_TRUE(var<bool>(*enemy, "near"));
  EXPECT_EQ(var<std::string>(*enemy, "why"), "out_of_range");
}

TEST_F(ScriptManagerTest, LevelChangedReachesOnLevelChanged) {
  write("scripts/climber.py", R"(
from genie import Behaviour
class Climber(Behaviour):
    def on_create(self):
        self.level = -1
    def on_level_changed(self, level):
        self.level = level
)");
  auto obj = add_object("Climber", 0, 0, {"scripts/climber.py"});
  frames(1);
  auto params = std::make_shared<dynamic>();
  (*params)["value"_rkey] = int32_t{2};
  events_->send("level_changed"_key, obj->id(), dynamic_ptr{params});
  events_->dispatch(); // physics_manager's dispatch, in the engine
  frames(1);
  EXPECT_EQ(slot_state(*obj), "ok") << slot_error(*obj);
  EXPECT_EQ(var<int64_t>(*obj, "level"), 2);
}

TEST_F(ScriptManagerTest, FallEventsReachOnFallingAndOnLanded) {
  write("scripts/faller.py", R"(
from genie import Behaviour
class Faller(Behaviour):
    def on_create(self):
        self.falls = 0
        self.fallen = 0.0
    def on_falling(self):
        self.falls += 1
    def on_landed(self, height):
        self.fallen = height
)");
  auto obj = add_object("Faller", 0, 0, {"scripts/faller.py"});
  frames(1);
  events_->send("falling"_key, obj->id(), dynamic_ptr{std::make_shared<dynamic>()});
  auto params = std::make_shared<dynamic>();
  (*params)["value"_rkey] = 48.0f;
  events_->send("landed"_key, obj->id(), dynamic_ptr{params});
  events_->dispatch(); // physics_manager's dispatch, in the engine
  frames(1);
  EXPECT_EQ(slot_state(*obj), "ok") << slot_error(*obj);
  EXPECT_EQ(var<int64_t>(*obj, "falls"), 1);
  EXPECT_FLOAT_EQ(var<float>(*obj, "fallen"), 48.0f);
}

TEST_F(ScriptManagerTest, WorldsConvertBetweenSceneCoordinates) {
  std::string error;
  fs::create_directories(res_ / "worlds");
  ASSERT_TRUE(genie::baked::write_file(res_ / "worlds/main.world",
      genie::encode_world(genie::world_from_json(R"({"scenes": [
        {"scene": "scenes/town.scene", "position": [0, 0], "size": [320, 180]},
        {"scene": "scenes/cave.scene", "position": [320, 0], "size": [640, 180], "origin": [-100, 0]}]})")),
      error)) << error;
  write("scripts/travel.py", R"(
import genie
from genie import Behaviour, vec2, vec3
class Travel(Behaviour):
    def on_start(self):
        world = genie.world('worlds/main.world')
        here = vec3(330, 50, 7)
        self.next = world.neighbour('scenes/town.scene', here) or ''
        p = world.convert(here, 'scenes/town.scene', self.next)
        self.x, self.y, self.z = p.x, p.y, p.z
        q = world.to_world('scenes/cave.scene', vec2(-100, 5))
        self.wx, self.wy = q.x, q.y
        self.left = float(world.bounds('scenes/cave.scene')[0])
        self.count = len(world.scenes)
        self.outside = world.scene_at(vec2(-1, 0)) is None
        self.failed = ''
        try:
            world.to_world('scenes/none.scene', here)
        except RuntimeError:
            self.failed = 'raised'
)");
  auto obj = add_object("Player", 0, 0, {"scripts/travel.py"});
  frames(1);
  ASSERT_EQ(slot_state(*obj), "ok") << slot_error(*obj);
  EXPECT_EQ(var<std::string>(*obj, "next"), "scenes/cave.scene");
  EXPECT_FLOAT_EQ(var<float>(*obj, "x"), -90.0f);
  EXPECT_FLOAT_EQ(var<float>(*obj, "y"), 50.0f);
  EXPECT_FLOAT_EQ(var<float>(*obj, "z"), 7.0f);
  EXPECT_FLOAT_EQ(var<float>(*obj, "wx"), 320.0f);
  EXPECT_FLOAT_EQ(var<float>(*obj, "wy"), 5.0f);
  EXPECT_FLOAT_EQ(var<float>(*obj, "left"), -100.0f);
  EXPECT_EQ(var<int32_t>(*obj, "count"), 2);
  EXPECT_TRUE(var<bool>(*obj, "outside"));
  EXPECT_EQ(var<std::string>(*obj, "failed"), "raised");
}

TEST_F(ScriptManagerTest, AppQuitCallsTheQuitService) {
  write("scripts/quit.py", R"(
import genie
from genie import Behaviour
class Quitter(Behaviour):
    def on_start(self):
        genie.app.quit()
)");
  auto obj = add_object("Quitter", 0, 0, {"scripts/quit.py"});
  frames(2);
  EXPECT_EQ(slot_state(*obj), "ok") << slot_error(*obj);
  EXPECT_EQ(quit_requests_, 1);
}

TEST_F(ScriptManagerTest, ScriptsSeeThePlatformAndItsSettings) {
  genie::platform::set_current(genie::platform::with_tags(genie::platform::detect(), "android,low"));
  genie::config::load_layers({extensions::from_json(
      R"({"game": {"enemies": 12, "ratio": 0.5, "name": "x"}, "mcp": {"token": "secret"}})")});
  write("scripts/platform.py", R"(
import genie
from genie import Behaviour
p = genie.platform
class Reader(Behaviour):
    def on_start(self):
        assert p.os == 'android' and p.mobile and p.touch and p.quality == 'low'
        assert p.tags == ['mobile', 'android', 'touch', 'low']
        assert p.has('touch') and not p.has('browser')
        assert p.setting('game.enemies') == 12 and p.setting('game.ratio') == 0.5
        assert p.setting('game.name') == 'x' and p.setting('game.none', 7) == 7
        for bad in [lambda: p.has('phone'), lambda: p.setting('mcp.token')]:
            try:
                bad()
            except ValueError:
                continue
            assert False
        genie.app.quit()
)");
  auto obj = add_object("Reader", 0, 0, {"scripts/platform.py"});
  frames(2);
  EXPECT_EQ(slot_state(*obj), "ok") << slot_error(*obj);
  EXPECT_EQ(quit_requests_, 1);
  genie::config::load_layers({});
  genie::platform::set_current(genie::platform::detect());
}

TEST_F(ScriptManagerTest, OpenUrlTakesWebAddressesOnly) {
  write("scripts/link.py", R"(
import genie
from genie import Behaviour
class Link(Behaviour):
    def on_start(self):
        self.opened = genie.open_url('https://example.com/a?b=1#c')
        self.refused = 0
        for bad in ['file:///etc/passwd', 'example.com', 'https://', '--help', 'javascript:alert(1)',
                    'https://example.com/a b', 'https://example.com/"', 'https://example.com/\n']:
            try:
                genie.open_url(bad)
            except ValueError:
                self.refused += 1
)");
  auto obj = add_object("Link", 0, 0, {"scripts/link.py"});
  frames(2);
  EXPECT_EQ(slot_state(*obj), "ok") << slot_error(*obj);
  EXPECT_TRUE(var<bool>(*obj, "opened"));
  EXPECT_EQ(var<int32_t>(*obj, "refused"), 8);
  EXPECT_EQ(opened_urls_, (std::vector<std::string>{"https://example.com/a?b=1#c"}));
}

TEST_F(ScriptManagerTest, UntimedMethodsDoNotCountForTheLimits) {
  genie::script_limits limits;
  limits.stuck_ms = 400;
  make_manager(limits);
  auto proto = dynamic_ptr{"SlowTestComponent"_rkey, {}};
  const auto work = [](dynamic&, const dynamic&) -> dynamic {
    std::this_thread::sleep_for(std::chrono::milliseconds(500));
    return {};
  };
  proto->addMethod("untimed"_rkey, method{work, attr<genie::Scriptable>(), attr<genie::ScriptUntimed>()});
  proto->addMethod("timed"_rkey, method{work, attr<genie::Scriptable>()});
  dynamic::addClass("genie"_key, std::move(proto), "Component"_key,
      dynamic::make_factory<genie::component>("genie"_key, "SlowTestComponent"_key));
  write("scripts/slow.py", R"(
from genie import Behaviour
class Slow(Behaviour):
    def on_start(self):
        slow = self.object.get_component('SlowTestComponent')
        slow.untimed()
        self.object.name = 'went on'
        slow.timed()
        for i in range(1000):  # the time is only checked every so many steps
            pass
        self.object.name = 'not stopped'
)");
  auto obj = add_object("Slow", 0, 0, {"scripts/slow.py"});
  obj->set_component("SlowTestComponent"_key, dynamic::create_instance("genie"_key, "SlowTestComponent"_key));
  frames(1);
  EXPECT_EQ(obj->get_as<std::string>("name"_key), "went on") << slot_error(*obj);
  EXPECT_NE(slot_state(*obj), "ok") << "the limit still counts the other method";
}

TEST_F(ScriptManagerTest, TimeLeftLetsLongWorkStopBeforeItsLimit) {
  genie::script_limits limits;
  limits.callback_ms = 400;
  limits.frame_ms = 10000;
  make_manager(limits);
  write("scripts/worker.py", R"(
import genie
from genie import Behaviour
class Worker(Behaviour):
    def on_create(self):
        self.first = genie.time.left
        self.rounds = 0
        self.start(self.work())
    def work(self):
        for i in range(3):
            while genie.time.left > 0.3:
                pass
            self.last = genie.time.left
            self.rounds += 1
            yield genie.next_frame()
)");
  auto obj = add_object("Worker", 0, 0, {"scripts/worker.py"});
  frames(5);
  EXPECT_EQ(slot_state(*obj), "ok") << slot_error(*obj);
  EXPECT_GT(var<float>(*obj, "first"), 0.0f);
  EXPECT_LE(var<float>(*obj, "first"), 0.4f);
  EXPECT_LE(var<float>(*obj, "last"), 0.3f);
  EXPECT_EQ(var<int32_t>(*obj, "rounds"), 3) << "each step has its own time";
}

TEST_F(ScriptManagerTest, LifecycleOrder) {
  write("scripts/life.py", R"(
from genie import Behaviour
class Life(Behaviour):
    def on_create(self):
        self.trace = 'create'
        self.ticks = 0
    def on_enable(self):
        self.trace += ',enable'
    def on_start(self):
        self.trace += ',start'
    def on_tick(self, dt):
        self.ticks += 1
        if self.ticks == 1:
            self.trace += ',tick'
    def on_late_tick(self, dt):
        if self.ticks == 1:
            self.trace += ',late'
)");
  auto obj = add_object("Hero", 0, 0, {"scripts/life.py"});
  frames(3);
  EXPECT_EQ(slot_state(*obj), "ok") << slot_error(*obj);
  EXPECT_EQ(var<std::string>(*obj, "trace"), "create,enable,start,tick,late");
  EXPECT_EQ(var<int32_t>(*obj, "ticks"), 3);
}

TEST_F(ScriptManagerTest, DisabledSlotGetsNoTickAndReEnables) {
  write("scripts/count.py", R"(
from genie import Behaviour
class Count(Behaviour):
    def on_create(self):
        self.ticks = 0
        self.disables = 0
    def on_tick(self, dt):
        self.ticks += 1
    def on_disable(self):
        self.disables += 1
)");
  auto obj = add_object("A", 0, 0, {"scripts/count.py"});
  frames(2);
  auto* sc = dynamic_cast<genie::script_component*>(
      obj->find_component("ScriptComponent"_key));
  sc->set_enabled(0, false);
  frames(3);
  EXPECT_EQ(var<int32_t>(*obj, "ticks"), 2);
  EXPECT_EQ(var<int32_t>(*obj, "disables"), 1);
  EXPECT_EQ(slot_state(*obj), "disabled");
  sc->set_enabled(0, true);
  frames(1);
  EXPECT_EQ(var<int32_t>(*obj, "ticks"), 3);
}

TEST_F(ScriptManagerTest, ParamsOverlayDefaults) {
  write("scripts/params.py", R"(
from genie import Behaviour, vec2, SoundRef
class Mover(Behaviour):
    speed: float = 5.0
    label: str = 'default'
    jump: SoundRef = SoundRef('sfx/jump.wav')
    def on_create(self):
        self.seen_speed = self.speed
        self.seen_label = self.label
        self.seen_jump = str(self.jump)
)");
  auto obj = add_object("A", 0, 0, {"scripts/params.py"});
  auto* sc = dynamic_cast<genie::script_component*>(
      obj->find_component("ScriptComponent"_key));
  sc->set_param(0, "speed"_key, field{7.5f});
  frames(1);
  EXPECT_FLOAT_EQ(var<float>(*obj, "seen_speed"), 7.5f);
  EXPECT_EQ(var<std::string>(*obj, "seen_label"), "default");
  EXPECT_EQ(var<std::string>(*obj, "seen_jump"), "sfx/jump.wav");

  std::string error;
  auto schema =
      scripts_->runtime()->param_schema("scripts/params.py", "", &error);
  ASSERT_TRUE(schema) << error;
  EXPECT_FLOAT_EQ(schema->get_as<float>("speed"_key, 0.0f), 5.0f);
  auto kinds = schema->get_as<dynamic_ptr>("__kind"_key, dynamic_ptr{nullptr});
  ASSERT_TRUE(kinds);
  EXPECT_EQ(kinds->get_as<std::string>("jump"_key), "sound");
  EXPECT_EQ(kinds->get_as<std::string>("speed"_key), "float");
}

TEST_F(ScriptManagerTest, AParamChangedWhileRunningReachesTheScript) {
  write("scripts/live.py", R"(
from genie import Behaviour, Param, vec2, SoundRef
class Live(Behaviour):
    speed: float = Param(5.0)
    label: str = 'default'
    way: vec2 = vec2(1, 2)
    jump: SoundRef = SoundRef('sfx/jump.wav')
    def on_create(self):
        self.told = ''
        self.ticks = 0
    def on_param_changed(self, name):
        self.told += name + '=' + str(getattr(self, name)) + ' ' + self.label + ';'
    def on_tick(self, dt):
        self.ticks += 1
        self.x = self.way.x
        self.sound = str(self.jump)
)");
  auto obj = add_object("A", 0, 0, {"scripts/live.py"});
  auto* sc = dynamic_cast<genie::script_component*>(obj->find_component("ScriptComponent"_key));
  sc->set_param(0, "speed"_key, field{7.5f});
  frames(2);
  EXPECT_EQ(var<std::string>(*obj, "told"), "");

  // All are set before the first is told, and the script goes on as it was.
  sc->set_param(0, "speed"_key, field{int32_t{9}});
  sc->set_param(0, "label"_key, field{std::string{"new"}});
  frames(1);
  EXPECT_FLOAT_EQ(var<float>(*obj, "speed"), 9.0f);
  EXPECT_EQ(var<std::string>(*obj, "told"), "speed=9.0 new;label=new new;");
  EXPECT_EQ(var<int32_t>(*obj, "ticks"), 3);

  sc->set_param(0, "way"_key, field{std::vector<float>{3.0f, 4.0f}});
  sc->set_param(0, "jump"_key, field{std::string{"sfx/high.wav"}});
  frames(1);
  EXPECT_FLOAT_EQ(var<float>(*obj, "x"), 3.0f);
  EXPECT_EQ(var<std::string>(*obj, "sound"), "sfx/high.wav");

  // Without a value in the slot, and with one of a wrong type: the default.
  auto params = sc->slot(0)->get_as<dynamic_ptr>("params"_key);
  (*params)["speed"_key] = field{std::string{"fast"}};
  frames(1);
  EXPECT_FLOAT_EQ(var<float>(*obj, "speed"), 5.0f);
  EXPECT_EQ(slot_state(*obj), "ok");
  sc->set_param(0, "speed"_key, field{6.0f});
  frames(1);
  (*sc->slot(0))["params"_key] = dynamic_ptr{std::make_shared<dynamic>()};
  frames(1);
  EXPECT_FLOAT_EQ(var<float>(*obj, "speed"), 5.0f);
  EXPECT_EQ(var<std::string>(*obj, "label"), "default");
}

TEST_F(ScriptManagerTest, AnUnchangedParamDoesNotOverwriteTheScript) {
  write("scripts/own.py", R"(
from genie import Behaviour
class Own(Behaviour):
    speed: float = 5.0
    limit: float = 1.0
    def on_tick(self, dt):
        self.speed += 1.0
)");
  auto obj = add_object("A", 0, 0, {"scripts/own.py"});
  auto* sc = dynamic_cast<genie::script_component*>(obj->find_component("ScriptComponent"_key));
  frames(2);
  EXPECT_FLOAT_EQ(var<float>(*obj, "speed"), 7.0f);
  sc->set_param(0, "limit"_key, field{2.0f});
  frames(1);
  EXPECT_FLOAT_EQ(var<float>(*obj, "speed"), 8.0f);
  EXPECT_FLOAT_EQ(var<float>(*obj, "limit"), 2.0f);

  // Also when the code is reloaded in the same frame.
  sc->set_param(0, "limit"_key, field{3.0f});
  auto asset = std::dynamic_pointer_cast<genie::script_asset>(assets_->find("scripts/own.py", "ScriptAsset"_key));
  ASSERT_TRUE(asset);
  ASSERT_TRUE(asset->set_source(R"(
from genie import Behaviour
class Own(Behaviour):
    speed: float = 5.0
    limit: float = 1.0
    def on_tick(self, dt):
        self.speed += 10.0
)"));
  frames(1);
  EXPECT_FLOAT_EQ(var<float>(*obj, "speed"), 18.0f);
  EXPECT_FLOAT_EQ(var<float>(*obj, "limit"), 3.0f);
}

TEST_F(ScriptManagerTest, ADisabledSlotGetsAChangedParamWhenItIsEnabled) {
  write("scripts/off.py", R"(
from genie import Behaviour
class Off(Behaviour):
    speed: float = 5.0
    def on_create(self):
        self.seen = 0.0
    def on_enable(self):
        self.seen = self.speed
)");
  auto obj = add_object("A", 0, 0, {"scripts/off.py"});
  auto* sc = dynamic_cast<genie::script_component*>(obj->find_component("ScriptComponent"_key));
  frames(1);
  sc->set_enabled(0, false);
  frames(1);
  sc->set_param(0, "speed"_key, field{8.0f});
  frames(1);
  EXPECT_FLOAT_EQ(var<float>(*obj, "seen"), 5.0f);
  sc->set_enabled(0, true);
  frames(1);
  EXPECT_FLOAT_EQ(var<float>(*obj, "seen"), 8.0f);
}

TEST_F(ScriptManagerTest, ParamAttributesReachTheSchema) {
  write("scripts/decorated.py", R"(
from genie import Behaviour, Param, SoundRef, vec3
class Base(Behaviour):
    speed: float = Param(70.0, 'Walk Speed', hint='Units per second',
                         category='Movement', range=(0, 500), step=5)
    mode: str = Param('Idle', options=['Idle', 'Walk'])
class Mover(Base):
    speed = 90.0
    team: int = Param(2, options={'Red': 1, 'Blue': 2})
    tint: vec3 = Param(vec3(1, 0.5, 0), color=True)
    note: str = Param('', multiline=3)
    turn: float = Param(0.0, angle=True)
    secret: int = Param(4, hidden=True)
    jump: SoundRef = Param(SoundRef('sfx/jump.wav'), 'Jump Sound')
    plain: int = 3
    def on_create(self):
        self.seen_speed = self.speed
        self.seen_class_mode = Mover.mode
        self.seen_jump = self.jump
)");
  auto obj = add_object("A", 0, 0, {"scripts/decorated.py"});
  auto* sc = dynamic_cast<genie::script_component*>(
      obj->find_component("ScriptComponent"_key));
  (*sc->slot(0))["class_name"_key] = std::string{"Mover"};
  frames(1);
  ASSERT_EQ(slot_state(*obj), "ok") << slot_error(*obj);
  // Scripts see plain values.
  EXPECT_FLOAT_EQ(var<float>(*obj, "seen_speed"), 90.0f);
  EXPECT_EQ(var<std::string>(*obj, "seen_class_mode"), "Idle");
  EXPECT_EQ(var<std::string>(*obj, "seen_jump"), "sfx/jump.wav");

  std::string error;
  auto schema = scripts_->runtime()->param_schema(
      "scripts/decorated.py", "Mover", &error);
  ASSERT_TRUE(schema) << error;
  // The subclass overrides the value and keeps the attributes.
  const field& speed = *schema->findField("speed"_key);
  EXPECT_FLOAT_EQ(speed.as<float>(), 90.0f);
  EXPECT_EQ(speed.findAttribute<DisplayName>()->name(), "Walk Speed");
  EXPECT_EQ(speed.findAttribute<Description>()->text(), "Units per second");
  EXPECT_EQ(speed.findAttribute<Category>()->name(), "Movement");
  ASSERT_TRUE(speed.findAttribute<Range>());
  EXPECT_EQ(speed.findAttribute<Range>()->max(), 500.0);
  ASSERT_TRUE(speed.findAttribute<Step>());
  EXPECT_EQ(speed.findAttribute<Step>()->step(), 5.0);
  ASSERT_TRUE(schema->findField("mode"_key)->findAttribute<Enum>());
  const auto* team = schema->findField("team"_key)->findAttribute<Enum>();
  ASSERT_TRUE(team);
  EXPECT_EQ(team->entries(), (Enum::table{{"Red", 1}, {"Blue", 2}}));
  EXPECT_TRUE(schema->findField("tint"_key)->findAttribute<ColorField>());
  EXPECT_TRUE(schema->findField("turn"_key)->findAttribute<bdg::wish::Angle>());
  EXPECT_TRUE(schema->findField("secret"_key)->findAttribute<Hidden>());
  ASSERT_TRUE(schema->findField("note"_key)->findAttribute<Multiline>());
  EXPECT_EQ(
      schema->findField("note"_key)->findAttribute<Multiline>()->lines(), 3);
  EXPECT_EQ(schema->get_as<std::string>("jump"_key), "sfx/jump.wav");
  const field& plain = *schema->findField("plain"_key);
  EXPECT_EQ(plain.findAttribute<DisplayName>()->name(), "plain");
  // Declaration order, base class first.
  int32_t order = 0;
  for (const char* name : {"speed", "mode", "team", "tint", "note", "turn",
                           "secret", "jump", "plain"})
    EXPECT_EQ(
        schema->findField(bdg::bison::key_t{name})
            ->findAttribute<Order>()
            ->priority(),
        order++)
        << name;
}

TEST_F(ScriptManagerTest, AWrongParamIsAnErrorNamingIt) {
  const std::vector<std::pair<std::string, std::string>> cases = {
      {"bad: str = Param('a', range=(0, 1))", "range needs"},
      {"bad: float = Param(1.0, range=(5, 1))", "min < max"},
      {"bad: int = Param(1, step=2)", "step needs"},
      {"bad: str = Param('c', options=['a', 'b'])", "not one of options"},
      {"bad: float = Param(1.0, options=['a'])", "options needs"},
      {"bad: float = Param(1.0, color=True)", "color needs"},
      {"bad: float = Param(None)", "unsupported default"},
      {"bad = Param(1.0)", "declare it as"},
  };
  int i = 0;
  for (const auto& [line, message] : cases) {
    const std::string path = "scripts/bad" + std::to_string(i++) + ".py";
    write(
        path,
        "from genie import Behaviour, Param\nclass Bad(Behaviour):\n    " +
            line + "\n");
    // Twice: a failed class is looked up again on every Inspector refresh.
    for (int attempt = 0; attempt < 2; ++attempt) {
      std::string error;
      EXPECT_FALSE(scripts_->runtime()->param_schema(path, "", &error)) << line;
      EXPECT_NE(error.find("Param bad"), std::string::npos) << error;
      EXPECT_NE(error.find(message), std::string::npos) << error;
    }
  }
}

// A wrong Param only shows up as an error in the slot of the demo object.
TEST_F(ScriptManagerTest, EveryDemoScriptDeclaresValidParams) {
  const fs::path source = GENIE_DEMO_SCRIPTS_DIR;
  std::vector<std::pair<std::string, std::string>> scripts; // (path, source)
  for (const auto& entry : fs::recursive_directory_iterator(source)) {
    if (entry.path().extension() != ".py")
      continue;
    std::ifstream in(entry.path());
    std::string text{std::istreambuf_iterator<char>{in}, {}};
    const std::string path =
        "scripts/" + fs::relative(entry.path(), source).generic_string();
    write(path, text);
    scripts.emplace_back(path, std::move(text));
  }
  const std::regex behaviour{"class (\\w+)\\(\\w*Behaviour\\):"};
  int classes = 0;
  for (const auto& [path, text] : scripts) {
    for (std::sregex_iterator it{text.begin(), text.end(), behaviour}, end;
         it != end;
         ++it, ++classes) {
      std::string error;
      EXPECT_TRUE(scripts_->runtime()->param_schema(path, (*it)[1], &error))
          << path << " " << (*it)[1] << ": " << error;
    }
  }
  EXPECT_GT(classes, 20);
}

TEST_F(ScriptManagerTest, ExceptionFaultsOnlyThatSlot) {
  write(
      "scripts/bad.py",
      "from genie import Behaviour\nclass Bad(Behaviour):\n    def on_tick(self, dt):\n        raise ValueError('boom')\n");
  write(
      "scripts/good.py",
      "from genie import Behaviour\nclass Good(Behaviour):\n    def on_create(self):\n        self.ticks = 0\n    def on_tick(self, dt):\n        self.ticks += 1\n");
  auto obj = add_object("A", 0, 0, {"scripts/bad.py", "scripts/good.py"});
  frames(3);
  EXPECT_EQ(slot_state(*obj, 0), "faulted");
  EXPECT_NE(slot_error(*obj, 0).find("boom"), std::string::npos);
  EXPECT_EQ(slot_state(*obj, 1), "ok");
  EXPECT_EQ(var<int32_t>(*obj, "ticks", 0, 1), 3);
}

TEST_F(ScriptManagerTest, CompileErrorIsReported) {
  write("scripts/broken.py", "def oops(:\n");
  auto obj = add_object("A", 0, 0, {"scripts/broken.py"});
  frames(1);
  EXPECT_EQ(slot_state(*obj), "compile_error");
  EXPECT_NE(slot_error(*obj).find("SyntaxError"), std::string::npos);
}

TEST_F(ScriptManagerTest, InfiniteLoopFaultsWithoutStoppingOthers) {
  genie::script_limits limits;
  limits.stuck_ms = 50;
  make_manager(limits);
  write(
      "scripts/spin.py",
      "from genie import Behaviour\nclass Spin(Behaviour):\n    def on_tick(self, dt):\n        while True:\n            pass\n");
  write(
      "scripts/good.py",
      "from genie import Behaviour\nclass Good(Behaviour):\n    def on_create(self):\n        self.ticks = 0\n    def on_tick(self, dt):\n        self.ticks += 1\n");
  auto spinner = add_object("Spinner", 0, 0, {"scripts/spin.py"});
  auto good = add_object("Good", 0, 0, {"scripts/good.py"});
  frames(3);
  EXPECT_EQ(slot_state(*spinner), "faulted");
  EXPECT_NE(slot_error(*spinner).find("TimeoutError"), std::string::npos);
  EXPECT_EQ(var<int32_t>(*good, "ticks"), 3);
}

// The budgets are for the pace: who runs when they are used up still runs, in
// full, and is not stopped.
TEST_F(ScriptManagerTest, ASlowScriptCostsNoOtherItsFrame) {
  genie::script_limits limits;
  limits.callback_ms = 1;
  limits.frame_ms = 1;
  limits.stuck_ms = 60000;
  make_manager(limits);
  auto proto = dynamic_ptr{"SlowFrameTestComponent"_rkey, {}};
  proto->addMethod("work"_rkey, method{[](dynamic&, const dynamic&) -> dynamic {
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
    return {};
  }, attr<genie::Scriptable>()});
  dynamic::addClass("genie"_key, std::move(proto), "Component"_key,
      dynamic::make_factory<genie::component>("genie"_key, "SlowFrameTestComponent"_key));
  write("scripts/slow_frame.py", R"(
import genie
from genie import Behaviour
class SlowFrame(Behaviour):
    def on_create(self):
        self.ticks = 0
        self.steps = 0
        self.late = 0
        self.start(self.count())
    def on_tick(self, dt):
        self.object.get_component('SlowFrameTestComponent').work()
        self.ticks += 1
    def on_late_tick(self, dt):
        self.late += 1
    def count(self):
        while True:
            self.steps += 1
            yield genie.next_frame()
)");
  std::vector<std::shared_ptr<genie::object>> objects;
  for (int i = 0; i < 3; ++i) {
    objects.push_back(add_object("Slow" + std::to_string(i), 0, 0, {"scripts/slow_frame.py"}));
    objects.back()->set_component(
        "SlowFrameTestComponent"_key, dynamic::create_instance("genie"_key, "SlowFrameTestComponent"_key));
  }
  frames(4);
  for (const auto& obj : objects) {
    EXPECT_EQ(slot_state(*obj), "ok") << slot_error(*obj);
    EXPECT_EQ(var<int32_t>(*obj, "ticks"), 4);
    EXPECT_EQ(var<int32_t>(*obj, "late"), 4);
    EXPECT_GE(var<int32_t>(*obj, "steps"), 4);
  }
}

// Each object of an endless loop would hold up the game as long again.
TEST_F(ScriptManagerTest, AScriptStuckInSeveralObjectsStopsInAll) {
  genie::script_limits limits;
  limits.callback_ms = 1;
  limits.stuck_ms = 50;
  make_manager(limits);
  write("scripts/stuck.py", R"(
from genie import Behaviour
class Stuck(Behaviour):
    def on_create(self):
        self.ticks = 0
    def on_tick(self, dt):
        self.ticks += 1
        while True:
            pass
)");
  std::vector<std::shared_ptr<genie::object>> objects;
  for (int i = 0; i < 6; ++i)
    objects.push_back(add_object("Stuck" + std::to_string(i), 0, 0, {"scripts/stuck.py"}));
  frames(1);
  int stuck = 0;
  for (const auto& obj : objects) {
    EXPECT_EQ(slot_state(*obj), "faulted");
    stuck += slot_error(*obj).find("TimeoutError") != std::string::npos ? 1 : 0;
  }
  EXPECT_EQ(stuck, 2);
  auto late = add_object("Late", 0, 0, {"scripts/stuck.py"});
  frames(1);
  EXPECT_EQ(slot_state(*late), "faulted") << "a new object neither";
  // Mended, the script runs in the next play session.
  auto asset = std::dynamic_pointer_cast<genie::script_asset>(assets_->find("scripts/stuck.py", "ScriptAsset"_key));
  ASSERT_TRUE(asset);
  ASSERT_TRUE(asset->set_source(R"(
from genie import Behaviour
class Stuck(Behaviour):
    def on_create(self):
        self.ticks = 0
    def on_tick(self, dt):
        self.ticks += 1
)"));
  scripts_->clear();
  frames(2);
  for (const auto& obj : objects)
    EXPECT_EQ(slot_state(*obj), "ok") << slot_error(*obj);
}

TEST_F(ScriptManagerTest, ClearCallsOnDestroy) {
  write("scripts/bye.py", R"(
import genie
from genie import Behaviour
class Bye(Behaviour):
    def on_destroy(self):
        genie.storage.set('destroyed', self.object.name)
)");
  add_object("A", 0, 0, {"scripts/bye.py"});
  frames(1);
  EXPECT_EQ(scripts_->runtime()->instance_count(), 1u);
  scripts_->clear();
  EXPECT_EQ(scripts_->runtime()->instance_count(), 0u);
  // The instance is recreated on the next tick (a new play session).
  frames(1);
  EXPECT_EQ(scripts_->runtime()->instance_count(), 1u);
}

// ── Bridge (DESIGN 7) ────────────────────────────────────────────────────────

TEST_F(ScriptManagerTest, ScriptsReadAndWriteComponentsByReflection) {
  write("scripts/bridge.py", R"(
from genie import Behaviour, vec2
class Bridge(Behaviour):
    def on_start(self):
        pose = self.object.pose
        self.cls = pose.class_name
        self.name = self.object.name
        self.x0 = pose.position.x
        pose.position = vec2(3, 4)
        pose.rotation = 0.5
        self.is_component = pose.is_a('Component')
        self.same = self.object.get_component('PoseComponent') == pose
        try:
            self.object.no_such_field = 1
            self.add_denied = False
        except AttributeError:
            self.add_denied = True
        try:
            pose.position = 'left'
            self.type_denied = False
        except TypeError:
            self.type_denied = True
        try:
            self.object.id = 5
            self.readonly_denied = False
        except AttributeError:
            self.readonly_denied = True
)");
  auto obj = add_object("Hero", 1.5f, 2.0f, {"scripts/bridge.py"});
  frames(1);
  ASSERT_EQ(slot_state(*obj), "ok") << slot_error(*obj);
  EXPECT_EQ(var<std::string>(*obj, "cls"), "PoseComponent");
  EXPECT_EQ(var<std::string>(*obj, "name"), "Hero");
  EXPECT_FLOAT_EQ(var<float>(*obj, "x0"), 1.5f);
  EXPECT_FLOAT_EQ(position(*obj).x, 3.0f);
  EXPECT_FLOAT_EQ(position(*obj).y, 4.0f);
  auto* pose = dynamic_cast<genie::pose_component*>(
      obj->find_component("PoseComponent"_key));
  EXPECT_FLOAT_EQ(pose->get_as<float>("rotation"_key, 0.0f), 0.5f);
  EXPECT_TRUE(var<bool>(*obj, "is_component"));
  EXPECT_TRUE(var<bool>(*obj, "same"));
  EXPECT_TRUE(var<bool>(*obj, "add_denied"));
  EXPECT_TRUE(var<bool>(*obj, "type_denied"));
  EXPECT_TRUE(var<bool>(*obj, "readonly_denied"));
}

TEST_F(ScriptManagerTest, AVec2PositionKeepsTheHeightAndAVec3SetsIt) {
  write("scripts/height.py", R"(
from genie import Behaviour, vec2, vec3
class Height(Behaviour):
    def on_start(self):
        pose = self.object.pose
        pose.set_position(1, 2, 30)
        pose.position = vec2(3, 4)
        self.kept = pose.position.z
        pose.set_position(5, 6)
        self.kept_by_call = pose.position.z
        pose.position = vec3(7, 8, 9)
        self.xy = pose.position.xy.x
)");
  auto obj = add_object("Hero", 0.0f, 0.0f, {"scripts/height.py"});
  frames(1);
  ASSERT_EQ(slot_state(*obj), "ok") << slot_error(*obj);
  EXPECT_FLOAT_EQ(var<float>(*obj, "kept"), 30.0f);
  EXPECT_FLOAT_EQ(var<float>(*obj, "kept_by_call"), 30.0f);
  EXPECT_FLOAT_EQ(var<float>(*obj, "xy"), 7.0f);
  auto* pose = dynamic_cast<genie::pose_component*>(obj->find_component("PoseComponent"_key));
  EXPECT_FLOAT_EQ(pose->z(), 9.0f);
}

// spec/64_directional_sprites/DESIGN.md section 7.
TEST_F(ScriptManagerTest, PoseFacesTheNearestDirection) {
  write("scripts/face.py", R"(
from genie import Behaviour
class Face(Behaviour):
    def on_start(self):
        pose = self.object.pose
        self.first = str(pose.facing)
        pose.face(5, 1)
        self.east = str(pose.facing)
        pose.face(0, 0)
        self.kept = str(pose.facing)
        pose.facing = 'NorthWest'
)");
  auto obj = add_object("Hero", 0.0f, 0.0f, {"scripts/face.py"});
  frames(1);
  ASSERT_EQ(slot_state(*obj), "ok") << slot_error(*obj);
  EXPECT_EQ(var<std::string>(*obj, "first"), "South");
  EXPECT_EQ(var<std::string>(*obj, "east"), "East");
  EXPECT_EQ(var<std::string>(*obj, "kept"), "East");
  EXPECT_EQ(obj->pose()->facing(), genie::facing::north_west);
}

TEST_F(ScriptManagerTest, MethodsTakePositionalAndKeywordArguments) {
  write("scripts/calls.py", R"(
from genie import Behaviour
class Calls(Behaviour):
    def on_start(self):
        self.object.pose.set_position(7, 8)
        self.object.pose.set_scale(x=2.0, y=3.0)
        self.tagged = self.object.has_tag('player')
        try:
            self.object.pose.set_position(1, 2, 3, 4)
            self.too_many = False
        except TypeError:
            self.too_many = True
)");
  auto obj = add_object("Hero", 0, 0, {"scripts/calls.py"});
  (*obj)["tags"_key] = std::string{"enemy, player"};
  frames(1);
  ASSERT_EQ(slot_state(*obj), "ok") << slot_error(*obj);
  EXPECT_FLOAT_EQ(position(*obj).x, 7.0f);
  EXPECT_FLOAT_EQ(position(*obj).y, 8.0f);
  EXPECT_TRUE(var<bool>(*obj, "tagged"));
  EXPECT_TRUE(var<bool>(*obj, "too_many"));
}

TEST_F(ScriptManagerTest, RemoveComponentTakesTheClassPositionally) {
  write("scripts/strip.py", R"(
from genie import Behaviour
class Strip(Behaviour):
    def on_start(self):
        self.object.remove_component('AnimationComponent')
        self.gone = self.object.get_component('AnimationComponent') is None
)");
  auto obj = add_object("Hero", 0, 0, {"scripts/strip.py"});
  obj->set_component("AnimationComponent"_key, dynamic::instantiate("genie"_key, "AnimationComponent"_key));
  frames(1);
  ASSERT_EQ(slot_state(*obj), "ok") << slot_error(*obj);
  EXPECT_TRUE(var<bool>(*obj, "gone"));
  EXPECT_EQ(obj->find_component("AnimationComponent"_key), nullptr);
}

TEST_F(ScriptManagerTest, ManagersExposeOnlyScriptableMembers) {
  write("scripts/mgr.py", R"(
import genie
from genie import Behaviour
class Mgr(Behaviour):
    def on_start(self):
        try:
            genie.assets.unload('x', 'ScriptAsset')
            self.unload_denied = False
        except AttributeError:
            self.unload_denied = True
        a = genie.assets.find('scripts/mgr.py', 'ScriptAsset')
        self.found_class = a.class_name
)");
  auto obj = add_object("A", 0, 0, {"scripts/mgr.py"});
  frames(1);
  ASSERT_EQ(slot_state(*obj), "ok") << slot_error(*obj);
  EXPECT_TRUE(var<bool>(*obj, "unload_denied"));
  EXPECT_EQ(var<std::string>(*obj, "found_class"), "ScriptAsset");
}

TEST_F(ScriptManagerTest, ScriptsMountAndUnmountPackages) {
  write("scripts/pkg.py", R"(
import genie
from genie import Behaviour
class Pkg(Behaviour):
    def on_start(self):
        genie.packages.mount('cave')
        genie.packages.mount('cave')
        genie.packages.unmount('cave')
        rows = genie.packages.mounted()
        self.first = rows[0]['name']
        self.refs = rows[0]['references']
        try:
            genie.packages.unmount('nope')
            self.unmount_error = ''
        except RuntimeError as e:
            self.unmount_error = str(e)
        try:
            genie.packages.mount('nope')
            self.mount_error = ''
        except RuntimeError as e:
            self.mount_error = str(e)
)");
  auto obj = add_object("A", 0, 0, {"scripts/pkg.py"});
  frames(1);
  ASSERT_EQ(slot_state(*obj), "ok") << slot_error(*obj);
  EXPECT_EQ(var<std::string>(*obj, "first"), "cave");
  EXPECT_EQ(var<int32_t>(*obj, "refs"), 1);
  EXPECT_NE(var<std::string>(*obj, "unmount_error").find("not mounted"), std::string::npos);
  EXPECT_NE(var<std::string>(*obj, "mount_error").find("unknown package"), std::string::npos);
  EXPECT_EQ(packages_->references("cave"), 1); // loose mode: counted only
}

TEST_F(ScriptManagerTest, ScriptsTranslateAndSwitchLanguage) {
  write("scripts/l10n.py", R"(
import genie
from genie import Behaviour
class L10n(Behaviour):
    def on_start(self):
        self.hello = genie.i18n.tr('$$HELLO', 'Ana')
        self.plain = genie.i18n.tr('not a key')
        self.coins = genie.i18n.trn('COINS', 3)
        self.codes = ','.join([l['code'] for l in genie.i18n.languages()])
        self.changed = ''
        genie.i18n.set_language('es')
        self.now = genie.i18n.language
        self.hola = genie.i18n.tr('$$HELLO', 'Ana')
        self.moneda = genie.i18n.trn('$$COINS', 1)
    def on_language_changed(self, language):
        self.changed = language
)");
  auto obj = add_object("A", 0, 0, {"scripts/l10n.py"});
  frames(1);
  frames(1); // delivers language_changed
  ASSERT_EQ(slot_state(*obj), "ok") << slot_error(*obj);
  EXPECT_EQ(var<std::string>(*obj, "hello"), "Hello Ana");
  EXPECT_EQ(var<std::string>(*obj, "plain"), "not a key");
  EXPECT_EQ(var<std::string>(*obj, "coins"), "3 coins");
  EXPECT_EQ(var<std::string>(*obj, "codes"), "en,es");
  EXPECT_EQ(var<std::string>(*obj, "now"), "es");
  EXPECT_EQ(var<std::string>(*obj, "hola"), "Hola Ana");
  EXPECT_EQ(var<std::string>(*obj, "moneda"), "1 moneda");
  EXPECT_EQ(var<std::string>(*obj, "changed"), "es");
}

TEST_F(ScriptManagerTest, GarbageOfTicksIsCollected) {
  write("scripts/litter.py", R"(
from genie import Behaviour, vec3
class Litter(Behaviour):
    def on_tick(self, dt):
        for i in range(50):
            p = self.object.pose.position + vec3(i, i, 0)
            self.label = 'at ' + str(p.x) + ', ' + str(p.y)
)");
  auto obj = add_object("A", 0, 0, {"scripts/litter.py"});
  frames(50);
  ASSERT_EQ(slot_state(*obj), "ok") << slot_error(*obj);
  auto vm = scripts_->runtime()->vm();
  ASSERT_NE(vm, nullptr);
  vm->collect_garbage();
  const auto live = vm->heap_bytes();
  const auto allowed = live + std::max(genie::script_vm::kMinGcGrowth, live / 2) + (1 << 19);
  std::int64_t peak = 0;
  for (int i = 0; i < 600; ++i) {
    frames(1);
    peak = std::max(peak, vm->heap_bytes());
  }
  ASSERT_EQ(slot_state(*obj), "ok") << slot_error(*obj);
  EXPECT_LE(peak, allowed);
}

TEST_F(ScriptManagerTest, MemoryUsageCoversTheHeapAndEachScript) {
  write("scripts/big.py", R"(
from genie import Behaviour
class Big(Behaviour):
    def on_create(self):
        self.text = 'x' * 100000
)");
  auto a = add_object("A", 0, 0, {"scripts/big.py"});
  auto b = add_object("B", 0, 0, {"scripts/big.py"});
  frames(2);
  ASSERT_EQ(slot_state(*a), "ok") << slot_error(*a);
  std::vector<genie::perf::memory_item> items;
  scripts_->runtime()->memory_usage(items);
  auto find = [&](const std::string& name) {
    return std::find_if(items.begin(), items.end(), [&](const auto& i) { return i.name == name; });
  };
  for (const auto& i : items) {
    EXPECT_EQ(i.category, genie::perf::memory_category::scripts) << i.name;
    EXPECT_EQ(i.domain, genie::perf::memory_domain::system) << i.name;
  }
  auto heap = find("Python heap");
  ASSERT_NE(heap, items.end());
  EXPECT_GT(heap->bytes, static_cast<uint64_t>(scripts_->runtime()->heap_bytes())) << "block headers count too";
  auto script = find("scripts/big.py");
  ASSERT_NE(script, items.end());
  EXPECT_EQ(script->detail, "2 instances");
  EXPECT_GT(script->bytes, 0u);
  EXPECT_LT(script->bytes, 100000u) << "what the objects hold is in the heap, not copied";
  EXPECT_NE(find("Object index"), items.end());
}

TEST_F(ScriptManagerTest, RefToDestroyedObjectIsDead) {
  write("scripts/hunter.py", R"(
import genie
from genie import Behaviour
class Hunter(Behaviour):
    def on_start(self):
        self.target = genie.scene.find('Prey')
        self.found = bool(self.target)
        genie.scene.destroy(self.target)
        self.frames = 0
    def on_tick(self, dt):
        self.frames += 1
        if self.frames == 2:
            self.alive_after = bool(self.target)
            try:
                self.target.name
                self.dead_raises = False
            except RuntimeError:
                self.dead_raises = True
)");
  auto hunter = add_object("Hunter", 0, 0, {"scripts/hunter.py"});
  auto prey = add_object("Prey", 5, 5);
  std::weak_ptr<genie::object> prey_weak = prey;
  prey.reset();
  frames(3);
  ASSERT_EQ(slot_state(*hunter), "ok") << slot_error(*hunter);
  EXPECT_TRUE(var<bool>(*hunter, "found"));
  EXPECT_FALSE(var<bool>(*hunter, "alive_after", true));
  EXPECT_TRUE(var<bool>(*hunter, "dead_raises"));
  EXPECT_TRUE(prey_weak.expired())
      << "scripts must not keep destroyed objects alive";
}

// ── Engine events (DESIGN 8.6) ───────────────────────────────────────────────

TEST_F(ScriptManagerTest, TriggerEnterExitReachBothSides) {
  write("scripts/zone.py", R"(
from genie import Behaviour
class Zone(Behaviour):
    def on_create(self):
        self.enters = 0
        self.exits = 0
        self.other = ''
    def on_enter(self, other):
        self.enters += 1
        self.other = other.name
    def on_exit(self, other):
        self.exits += 1
)");
  auto zone = add_object("Zone", 0, 0, {"scripts/zone.py"});
  auto tr = dynamic::instantiate<genie::trigger_component>(
      "genie"_key, "TriggerComponent"_key);
  (*tr)["width"_key] = 10.0f;
  (*tr)["height"_key] = 10.0f;
  zone->set_component(
      "TriggerComponent"_key,
      dynamic_ptr{std::static_pointer_cast<dynamic>(tr)});
  auto visitor = add_object("Visitor", 0, 0, {"scripts/zone.py"});
  auto rb = dynamic::instantiate<genie::rigidbody_component>(
      "genie"_key, "RigidbodyComponent"_key);
  (*rb)["body_type"_key] = "Static"_key;
  visitor->set_component(
      "RigidbodyComponent"_key,
      dynamic_ptr{std::static_pointer_cast<dynamic>(rb)});
  frames(2, /*with_physics=*/true);
  EXPECT_EQ(var<int32_t>(*zone, "enters"), 1);
  EXPECT_EQ(var<std::string>(*zone, "other"), "Visitor");
  EXPECT_EQ(var<int32_t>(*visitor, "enters"), 1);
  EXPECT_EQ(var<std::string>(*visitor, "other"), "Zone");
  // Move the trigger away: one exit per side.
  dynamic_cast<genie::pose_component*>(
      zone->find_component("PoseComponent"_key))
      ->set_position(500, 500);
  frames(3, /*with_physics=*/true);
  EXPECT_EQ(var<int32_t>(*zone, "exits"), 1);
  EXPECT_EQ(var<int32_t>(*visitor, "exits"), 1);
}

TEST_F(ScriptManagerTest, CollisionReachesScripts) {
  write("scripts/crash.py", R"(
from genie import Behaviour
class Crash(Behaviour):
    def on_create(self):
        self.hits = 0
    def on_collide(self, other):
        self.hits += 1
        self.with_ = other.name
    def on_contact(self, contact):
        self.contact_with = contact['other'].name
        self.speed = contact['speed']
        self.normal_y = contact['normal'].y
        self.point_y = contact['point'].y
)");
  auto ground = add_object("Ground", 0, 10, {"scripts/crash.py"});
  auto grb = dynamic::instantiate<genie::rigidbody_component>(
      "genie"_key, "RigidbodyComponent"_key);
  (*grb)["body_type"_key] = "Static"_key;
  ground->set_component(
      "RigidbodyComponent"_key,
      dynamic_ptr{std::static_pointer_cast<dynamic>(grb)});
  auto box = add_object("Box", 0, -4, {"scripts/crash.py"});
  auto brb = dynamic::instantiate<genie::rigidbody_component>(
      "genie"_key, "RigidbodyComponent"_key);
  (*brb)["body_type"_key] = "Dynamic"_key;
  box->set_component(
      "RigidbodyComponent"_key,
      dynamic_ptr{std::static_pointer_cast<dynamic>(brb)});
  frames(180, /*with_physics=*/true);
  EXPECT_GE(var<int32_t>(*ground, "hits"), 1);
  EXPECT_EQ(var<std::string>(*ground, "with_"), "Box");
  EXPECT_EQ(var<std::string>(*ground, "contact_with"), "Box");
  EXPECT_GT(var<float>(*box, "speed"), 1.0f);
  EXPECT_NEAR(var<float>(*box, "normal_y"), -1.0f, 1e-3f); // up, out of the ground
  EXPECT_GT(var<float>(*box, "point_y"), 0.0f);
  EXPECT_GE(var<int32_t>(*box, "hits"), 1);
}

TEST_F(ScriptManagerTest, RayAndCircleCastsTellWhatTheyHit) {
  write("scripts/caster.py", R"(
import genie
from genie import Behaviour
class Caster(Behaviour):
    def on_create(self):
        self.ray = self.circle = self.missed = False
        self.name = ''
    def on_tick(self, dt):
        wall = genie.scene.find('Wall')
        hit = genie.physics.ray_cast(self.scene, 0, 0, 100, 0)
        self.ray = hit.hit and hit.object_id == wall.id
        hit = genie.physics.circle_cast(self.scene, 0, 0, 100, 0, 2)
        self.circle = hit.hit and hit.object_id == wall.id
        self.name = hit.object.name if hit.object else ''
        miss = genie.physics.ray_cast(self.scene, 0, 0, -100, 0)
        self.missed = not miss.hit and miss.object_id is None and miss.object is None
)");
  auto wall = add_object("Wall", 50, 0);
  auto body = dynamic::instantiate<genie::rigidbody_component>("genie"_key, "RigidbodyComponent"_key);
  (*body)["body_type"_key] = "Static"_key;
  (*body)["height"_key] = 10.0f;
  wall->set_component("RigidbodyComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(body)});
  auto caster = add_object("Caster", 0, 0, {"scripts/caster.py"});
  frames(3, /*with_physics=*/true);
  EXPECT_TRUE(var<bool>(*caster, "ray"));
  EXPECT_TRUE(var<bool>(*caster, "circle"));
  EXPECT_EQ(var<std::string>(*caster, "name"), "Wall");
  EXPECT_TRUE(var<bool>(*caster, "missed"));
}

TEST_F(ScriptManagerTest, RigidbodyMethodsTakePositionalArguments) {
  write("scripts/mover.py", R"(
from genie import Behaviour
class Mover(Behaviour):
    def on_create(self):
        self.ticks = 0
    def on_tick(self, dt):
        self.ticks += 1
        if self.ticks != 3:     # the body exists by then
            return
        self.object.rigidbody.teleport(30, 5)
        self.object.rigidbody.set_linear_velocity(x=0, y=0)
        self.object.rigidbody.apply_linear_impulse(0, 0)
)");
  auto box = add_object("Box", 0, 0, {"scripts/mover.py"});
  auto body = dynamic::instantiate<genie::rigidbody_component>("genie"_key, "RigidbodyComponent"_key);
  (*body)["body_type"_key] = "Dynamic"_key;
  (*body)["gravity_scale"_key] = 0.0f;
  box->set_component("RigidbodyComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(body)});
  frames(6, /*with_physics=*/true);
  const auto at = dynamic_cast<genie::pose_component*>(box->find_component("PoseComponent"_key))->position();
  EXPECT_NEAR(at.x, 30.0f, 1e-3f);
  EXPECT_NEAR(at.y, 5.0f, 1e-3f);
}

TEST_F(ScriptManagerTest, InputActionEventsHaveReadableNames) {
  write("scripts/button.py", R"(
from genie import Behaviour
class Button(Behaviour):
    def on_create(self):
        self.seen = ''
        self.subscribe('test_shoot_button', self.on_shoot)
    def on_shoot(self, event):
        p = event['params']
        self.seen += event['channel'] + ' ' + p['action'] + ' ' + p['phase'] + ' ' + str(p['pressed']) + ';'
)");
  write("input/test.inputmap", genie::test::baked_input_map(R"({"action_maps": [{"name": "Test", "actions": [{"name": "Shoot", "kind": "button",
      "channels": ["test_shoot_button"], "bindings": [{"device": "keyboard", "control": "space"}]}]}]})"));
  auto input = genie::input_manager::instantiate(events_, res_);
  ASSERT_EQ(input->load_action_maps("input/test.inputmap").size(), 1u);
  input->enable_action_map("Test");
  auto listener = add_object("Listener", 0, 0, {"scripts/button.py"});
  frames(1);
  for (const bool down : {true, false}) {
    input->debug_set_key_down("space"_key, down);
    input->debug_tick();
    events_->dispatch();
    frames(1);
  }
  EXPECT_EQ(var<std::string>(*listener, "seen"),
      "test_shoot_button Shoot started True;test_shoot_button Shoot canceled False;");
}

TEST_F(ScriptManagerTest, SendAndOnMessage) {
  write("scripts/sender.py", R"(
import genie
from genie import Behaviour
class Sender(Behaviour):
    def on_start(self):
        target = genie.scene.find('Target')
        genie.send(target, 'hit', 3)
        genie.send(target, 'heal', amount=2)
        genie.send(target, 'unknown_thing', 7, x=1)
)");
  write("scripts/target.py", R"(
from genie import Behaviour
class Target(Behaviour):
    def on_create(self):
        self.hp = 10
        self.other = ''
    def hit(self, amount):
        self.hp -= amount
    def heal(self, amount=0):
        self.hp += amount
    def on_message(self, name, args, kwargs):
        self.other = name + ':' + str(args[0]) + ':' + str(kwargs['x'])
)");
  add_object("Sender", 0, 0, {"scripts/sender.py"});
  auto target = add_object("Target", 0, 0, {"scripts/target.py"});
  frames(2);
  EXPECT_EQ(var<int32_t>(*target, "hp"), 9);
  EXPECT_EQ(var<std::string>(*target, "other"), "unknown_thing:7:1");
}

TEST_F(ScriptManagerTest, SubscribeAndPublishCustomChannels) {
  write("scripts/hud.py", R"(
from genie import Behaviour
class Hud(Behaviour):
    def on_create(self):
        self.score = 0
        self.subscribe('score_changed', self.on_score)
    def on_score(self, event):
        self.score = event['params']['value']
)");
  write("scripts/scorer.py", R"(
import genie
from genie import Behaviour
class Scorer(Behaviour):
    def on_start(self):
        genie.publish('score_changed', self.object, value=42)
)");
  auto hud = add_object("Hud", 0, 0, {"scripts/hud.py"});
  add_object("Scorer", 0, 0, {"scripts/scorer.py"});
  int cpp_seen = 0;
  events_->subscribe(
      "score_changed"_key, [&](const genie::event&) { ++cpp_seen; });
  frames(2);
  EXPECT_EQ(var<int32_t>(*hud, "score"), 42);
  EXPECT_EQ(cpp_seen, 1);
}

TEST_F(ScriptManagerTest, OneHandlerTellsItsChannelsApart) {
  write("scripts/sounds.py", R"(
import genie
from genie import Behaviour
class Sounds(Behaviour):
    def on_start(self):
        self.heard = ''
        for name in ('test_coin_taken', 'test_enemy_hit'):
            self.subscribe(name, self.on_event)
        genie.publish('test_enemy_hit', self.object)
        genie.publish('test_coin_taken', self.object)
    def on_event(self, event):
        self.heard += event['channel'] + ';'
)");
  auto obj = add_object("Sounds", 0, 0, {"scripts/sounds.py"});
  frames(2);
  EXPECT_EQ(var<std::string>(*obj, "heard"), "test_enemy_hit;test_coin_taken;");
}

TEST_F(ScriptManagerTest, ScriptsReachChildrenAndParents) {
  write("scripts/family.py", R"(
from genie import Behaviour
class Family(Behaviour):
    def on_start(self):
        self.names = ','.join([c.name for c in self.object.children])
        label = self.object.find_child('Label')
        self.label_parent = label.parent.name
        self.same = label.parent == self.object.children[0]
        self.root = self.object.parent is None
        self.missing = self.object.find_child('Nothing') is None
        self.leaves = len(label.children)
        label.visible = False
)");
  auto obj = add_object("Root", 0, 0, {"scripts/family.py"});
  auto add = [](genie::object& parent, const char* name, int32_t order) {
    auto child = genie::object::create(name);
    (*child)["sibling_order"_key] = order;
    parent.add_child(bdg::bison::key_t{name}, dynamic_ptr{std::static_pointer_cast<dynamic>(child)});
    return child;
  };
  add(*obj, "Last", 2);
  auto first = add(*obj, "First", 0);
  add(*obj, "Middle", 1);
  auto label = add(*first, "Label", 0);
  frames(2);
  EXPECT_EQ(var<std::string>(*obj, "names"), "First,Middle,Last");
  EXPECT_EQ(var<std::string>(*obj, "label_parent"), "First");
  EXPECT_TRUE(var<bool>(*obj, "same"));
  EXPECT_TRUE(var<bool>(*obj, "root"));
  EXPECT_TRUE(var<bool>(*obj, "missing"));
  EXPECT_EQ(var<int32_t>(*obj, "leaves"), 0);
  EXPECT_FALSE(label->visible());
}

TEST_F(ScriptManagerTest, PointerEventsReachOnlyListeningScripts) {
  write("scripts/button.py", R"(
from genie import Behaviour
class Button(Behaviour):
    def on_create(self):
        self.clicks = 0
        self.hovered = False
    def on_click(self, event):
        self.clicks += 1
        self.button = event['button']
    def on_pointer_enter(self, event):
        self.hovered = True
)");
  write(
      "scripts/plain.py",
      "from genie import Behaviour\nclass Plain(Behaviour):\n    pass\n");
  auto button = add_object("Button", 0, 0, {"scripts/button.py"});
  auto plain = add_object("Plain", 0, 0, {"scripts/plain.py"});
  frames(1);
  auto* rt = scripts_->runtime();
  EXPECT_TRUE(rt->any_pointer_listeners());
  EXPECT_TRUE(rt->wants_pointer_events(button->id().id));
  EXPECT_FALSE(rt->wants_pointer_events(plain->id().id));
  // What the Viewport publishes (genie_ui_renderer.cpp
  // publish_pointer_events()).
  auto params = std::make_shared<dynamic>();
  (*params)["button"_rkey] = int32_t{1};
  events_->send("pointer_enter"_key, button->id(), dynamic_ptr{params});
  events_->send("pointer_click"_key, button->id(), dynamic_ptr{params});
  frames(1);
  EXPECT_EQ(var<int32_t>(*button, "clicks"), 1);
  EXPECT_EQ(var<int32_t>(*button, "button"), 1);
  EXPECT_TRUE(var<bool>(*button, "hovered"));
}

// Game UI events reach on_ui_click / on_ui_state_changed, and
// genie.ui.is_pointer_over_ui() answers (spec/44_game_ui section 6).
TEST_F(ScriptManagerTest, UiEventsReachTheWidgetsScript) {
  write("scripts/play.py", R"(
import genie
from genie import Behaviour
class Play(Behaviour):
    def on_create(self):
        self.clicks = 0
        self.state = ''
    def on_ui_click(self, event):
        self.clicks += 1
        self.over = genie.ui.is_pointer_over_ui()
    def on_ui_state_changed(self, event):
        self.state = event['state']
    def on_ui_focus_changed(self, event):
        self.previous = event['previous']
    def on_ui_panel_opened(self, event):
        self.opened = True
    def on_ui_panel_closed(self, event):
        self.closed = True
    def on_value_changed(self, value):
        self.changed = value
    def on_value_committed(self, value):
        self.committed = value
    def on_ui_submit(self, text):
        self.submitted = text
    def on_start(self):
        genie.ui.focus(self.object)
        genie.ui.open(self.object)
        genie.ui.back()
        self.pending = genie.ui.focused() is None and genie.ui.top_panel() is None
)");
  auto play = add_object("Play", 0, 0, {"scripts/play.py"});
  frames(1);
  auto click = std::make_shared<dynamic>();
  (*click)["x"_rkey] = 0.0f;
  (*click)["y"_rkey] = 0.0f;
  events_->send("ui_click"_key, play->id(), dynamic_ptr{click});
  auto state = std::make_shared<dynamic>();
  (*state)["state"_rkey] = std::string{"Pressed"};
  events_->send("ui_state_changed"_key, play->id(), dynamic_ptr{state});
  auto focus = std::make_shared<dynamic>();
  (*focus)["previous"_rkey] = 7;
  events_->send("ui_focus_changed"_key, play->id(), dynamic_ptr{focus});
  events_->send("ui_panel_opened"_key, play->id(), dynamic_ptr{std::make_shared<dynamic>()});
  events_->send("ui_panel_closed"_key, play->id(), dynamic_ptr{std::make_shared<dynamic>()});
  auto changed = std::make_shared<dynamic>();
  (*changed)["value"_rkey] = 0.5f;
  events_->send("ui_value_changed"_key, play->id(), dynamic_ptr{changed});
  auto committed = std::make_shared<dynamic>();
  (*committed)["value"_rkey] = std::string{"hard"};
  events_->send("ui_value_committed"_key, play->id(), dynamic_ptr{committed});
  auto submitted = std::make_shared<dynamic>();
  (*submitted)["text"_rkey] = std::string{"Ada"};
  events_->send("ui_submit"_key, play->id(), dynamic_ptr{submitted});
  frames(1);
  EXPECT_FLOAT_EQ(var<float>(*play, "changed"), 0.5f);
  EXPECT_EQ(var<std::string>(*play, "submitted"), "Ada");
  EXPECT_EQ(var<std::string>(*play, "committed"), "hard");
  EXPECT_EQ(var<int32_t>(*play, "previous"), 7);
  EXPECT_TRUE(var<bool>(*play, "opened"));
  EXPECT_TRUE(var<bool>(*play, "closed"));
  EXPECT_TRUE(var<bool>(*play, "pending")) << "requests apply on the next UI pass";
  EXPECT_EQ(ui_->focused_id(), 0U);
  EXPECT_EQ(var<int32_t>(*play, "clicks"), 1);
  EXPECT_FALSE(var<bool>(*play, "over"));
  EXPECT_EQ(var<std::string>(*play, "state"), "Pressed");
}

// genie.camera.view_size: what the player's screen shows, in world units.
TEST_F(ScriptManagerTest, TheCameraTellsHowMuchTheViewShows) {
  write("scripts/look.py", R"(
import genie
from genie import Behaviour
class Look(Behaviour):
    def on_tick(self, dt):
        size = genie.camera.view_size
        self.known = size is not None
        if size:
            self.wide, self.high = size
)");
  auto look = add_object("Look", 0, 0, {"scripts/look.py"});
  frames(1);
  EXPECT_FALSE(var<bool>(*look, "known"));
  ui_->process_input(*scene_, {{0.0f, 0.0f}, 2.0f, {800.0f, 600.0f}, {10.0f, 20.0f}}, {}, 0.016f);
  frames(1);
  ASSERT_TRUE(var<bool>(*look, "known"));
  EXPECT_FLOAT_EQ(var<float>(*look, "wide"), 400.0f);
  EXPECT_FLOAT_EQ(var<float>(*look, "high"), 300.0f);
}

// sprite_points events reach on_sprite_points with the points as vec2s
// (spec/27_sprite_sorting/DESIGN.md section 3.6).
TEST_F(ScriptManagerTest, SpritePointsReachOnSpritePoints) {
  write("scripts/fighter.py", R"(
from genie import Behaviour
class Fighter(Behaviour):
    def on_sprite_points(self, event):
        fist = event['points']['fist']
        self.fist_x = fist.x
        self.fist_y = fist.y
        self.image = event['image']
        self.cell_y = event['cell'][1]
)");
  auto fighter = add_object("Fighter", 0, 0, {"scripts/fighter.py"});
  frames(1);
  auto points = std::make_shared<dynamic>();
  (*points)["fist"_rkey] = std::vector<float>{12.5f, -3.0f};
  auto params = std::make_shared<dynamic>();
  (*params)["image"_rkey] = std::string{"hero_punch_03"};
  (*params)["animation"_rkey] = std::string{"punch"};
  (*params)["cell"_rkey] = std::vector<int32_t>{2, 5};
  (*params)["points"_rkey] = dynamic_ptr{points};
  events_->send("sprite_points"_key, fighter->id(), dynamic_ptr{params});
  events_->dispatch(); // the animation manager's dispatch, in the engine
  frames(1);

  EXPECT_FLOAT_EQ(var<float>(*fighter, "fist_x"), 12.5f);
  EXPECT_FLOAT_EQ(var<float>(*fighter, "fist_y"), -3.0f);
  EXPECT_EQ(var<std::string>(*fighter, "image"), "hero_punch_03");
  EXPECT_EQ(var<int32_t>(*fighter, "cell_y"), 5);
}

// A follower's end reaches on_path_end, and `path` its fields and methods
// (spec/74_shapes/DESIGN.md section 3.4).
TEST_F(ScriptManagerTest, PathEndReachesScripts) {
  write("scripts/guard.py", R"(
from genie import Behaviour
class Guard(Behaviour):
    def on_create(self):
        self.ends = 0
    def on_path_end(self):
        self.ends += 1
        self.length = self.object.path.shape_length()
        self.object.path.speed = 20
)");
  auto guard = add_object("Guard", 0, 0, {"scripts/guard.py"});
  auto path = dynamic::create_instance("genie"_key, "PathFollowerComponent"_key);
  guard->set_component("PathFollowerComponent"_key, path);
  frames(1);
  genie::path_mover mover{events_};
  mover.debug_step(*scene_, 2.0f); // 64 units at 50
  frames(1);
  EXPECT_EQ(var<int32_t>(*guard, "ends"), 1);
  EXPECT_FLOAT_EQ(var<float>(*guard, "length"), 64.0f);
  EXPECT_FLOAT_EQ(path->as<float>("speed"_key), 20.0f);
}

// genie.time.scale writes the session's game time; unscaled_dt defaults to
// dt when the host gives none (spec/44_game_ui section 9.5).
TEST_F(ScriptManagerTest, TimeScaleIsReadableAndWritable) {
  write("scripts/pause.py", R"(
import genie
from genie import Behaviour
class Pause(Behaviour):
    def on_start(self):
        self.before = genie.time.scale
        genie.time.scale = 0.25
        self.after = genie.time.scale
        genie.time.scale = -3
        self.clamped = genie.time.scale
        genie.time.scale = 0.25
    def on_tick(self, dt):
        self.same = genie.time.unscaled_dt == genie.time.dt
)");
  auto obj = add_object("Pause", 0, 0, {"scripts/pause.py"});
  frames(2);
  EXPECT_FLOAT_EQ(var<float>(*obj, "before"), 1.0f);
  EXPECT_FLOAT_EQ(var<float>(*obj, "after"), 0.25f);
  EXPECT_FLOAT_EQ(var<float>(*obj, "clamped"), 0.0f);
  EXPECT_TRUE(var<bool>(*obj, "same"));
  EXPECT_FLOAT_EQ(time_->scale(), 0.25f);
}

// genie.settings reads and writes the engine's settings store.
TEST_F(ScriptManagerTest, SettingsAreSharedWithTheEngine) {
  settings_->set("audio.music_volume", bdg::bison::field{0.5f});
  write("scripts/opts.py", R"(
import genie
from genie import Behaviour
class Opts(Behaviour):
    def on_start(self):
        self.music = genie.settings.get('audio.music_volume')
        self.missing = genie.settings.get('nope', 7)
        self.changed = genie.settings.set('game.hard', True)
        self.again = genie.settings.set('game.hard', True)
        try:
            genie.settings.set('bad', [1])
        except TypeError:
            self.rejected = True
        self.count = len(genie.settings.keys())
)");
  auto obj = add_object("Opts", 0, 0, {"scripts/opts.py"});
  frames(1);
  EXPECT_FLOAT_EQ(var<float>(*obj, "music"), 0.5f);
  EXPECT_EQ(var<int32_t>(*obj, "missing"), 7);
  EXPECT_TRUE(var<bool>(*obj, "changed"));
  EXPECT_FALSE(var<bool>(*obj, "again"));
  EXPECT_TRUE(var<bool>(*obj, "rejected"));
  EXPECT_EQ(var<int32_t>(*obj, "count"), 2);
  EXPECT_TRUE(settings_->get("game.hard")->get_as<bool>());
}

// genie.cursor chooses the mouse cursor (spec/12_input "Mouse cursors").
TEST_F(ScriptManagerTest, CursorIsChosenByAScript) {
  genie::baked::cursor_data hand;
  hand.width = hand.height = 1;
  hand.frames = {std::string(4, '\1')};
  const auto bytes = genie::baked::encode_cursor(hand);
  write("cursors/hand.cursor", std::string(bytes.begin(), bytes.end()));
  write("scripts/pointer.py", R"(
import genie
from genie import Behaviour
class Pointer(Behaviour):
    def on_start(self):
        genie.cursor.set('cursors/hand.cursor')
        self.path = genie.cursor.path
        genie.cursor.mode = 'Sprite'
        self.mode = genie.cursor.mode
        try:
            genie.cursor.mode = 'Bent'
        except Exception:
            self.refused = True
    def on_tick(self, dt):
        genie.cursor.mode = 'None'
)");
  auto obj = add_object("Pointer", 0, 0, {"scripts/pointer.py"});
  frames(1);
  EXPECT_EQ(var<std::string>(*obj, "path"), "cursors/hand.cursor");
  EXPECT_EQ(var<std::string>(*obj, "mode"), "Sprite");
  EXPECT_TRUE(var<bool>(*obj, "refused"));
  EXPECT_EQ(cursor_->cursor(), "cursors/hand.cursor");
  EXPECT_EQ(cursor_->mode(), genie::cursor_mode::none);
}

// find_path()'s point array is readable from scripts and survives send().
TEST_F(ScriptManagerTest, NavPathPointsAreIndexableAndSendable) {
  write("scripts/path.py", R"(
import genie
from genie import Behaviour
class Path(Behaviour):
    def on_start(self):
        res = genie.nav.find_path(self.scene, 0.0, 0.0, 64.0, 0.0)
        self.unbaked = res.found or len(res.points) != 0
        genie.nav.bake(self.scene)
        res = genie.nav.find_path(self.scene, 0.0, 0.0, 64.0, 0.0)
        genie.send(self.object, 'follow', res.points)
    def follow(self, pts):
        self.count = len(pts)
        self.last_x = pts[len(pts) - 1].x
        try:
            pts[len(pts)]
        except IndexError:
            self.bounded = True
)");
  // Two static walls give bake() its bounds, with open floor between them.
  for (float y : {-64.0f, 64.0f}) {
    auto wall = add_object(y < 0 ? "Top" : "Bottom", 32.0f, y);
    auto rb = dynamic::instantiate<genie::rigidbody_component>(
        "genie"_key, "RigidbodyComponent"_key);
    (*rb)["body_type"_key] = "Static"_key;
    (*rb)["width"_key] = 160.0f;
    (*rb)["height"_key] = 16.0f;
    wall->set_component(
        "RigidbodyComponent"_key,
        dynamic_ptr{std::static_pointer_cast<dynamic>(rb)});
  }
  auto obj = add_object("A", 0, 0, {"scripts/path.py"});
  frames(3);
  ASSERT_EQ(slot_state(*obj), "ok") << slot_error(*obj);
  EXPECT_FALSE(var<bool>(*obj, "unbaked", true));
  EXPECT_GT(var<int32_t>(*obj, "count"), 0);
  EXPECT_FLOAT_EQ(var<float>(*obj, "last_x"), 64.0f);
  EXPECT_TRUE(var<bool>(*obj, "bounded"));
}

// request_path()/take_path(): the answer arrives from the navigation worker
// thread on a later frame (spec/59_main_loop_performance DESIGN 5.7).
TEST_F(ScriptManagerTest, AsyncNavPathsArriveOnALaterFrame) {
  write("scripts/async_path.py", R"(
import genie
from genie import Behaviour
class Path(Behaviour):
    def on_start(self):
        self.unbaked = genie.nav.request_path(self.scene, 0.0, 0.0, 64.0, 0.0)
        genie.nav.bake(self.scene)
        self.ticket = genie.nav.request_path(self.scene, 0.0, 0.0, 64.0, 0.0)
        self.cancelled = genie.nav.request_path(self.scene, 0.0, 0.0, 60.0, 0.0)
        genie.nav.cancel_path(self.cancelled)
        self.cancelled_status = genie.nav.take_path(self.cancelled).status
        self.status = 'none'
    def on_tick(self, dt):
        if self.status in ('none', 'pending'):
            res = genie.nav.take_path(self.ticket)
            self.status = res.status
            if res.status == 'ready':
                self.found = res.found
                self.count = len(res.points)
                self.last_x = res.points[len(res.points) - 1].x
                self.again = genie.nav.take_path(self.ticket).status
)");
  for (float y : {-64.0f, 64.0f}) {
    auto wall = add_object(y < 0 ? "Top" : "Bottom", 32.0f, y);
    auto rb = dynamic::instantiate<genie::rigidbody_component>(
        "genie"_key, "RigidbodyComponent"_key);
    (*rb)["body_type"_key] = "Static"_key;
    (*rb)["width"_key] = 160.0f;
    (*rb)["height"_key] = 16.0f;
    wall->set_component(
        "RigidbodyComponent"_key,
        dynamic_ptr{std::static_pointer_cast<dynamic>(rb)});
  }
  auto obj = add_object("A", 0, 0, {"scripts/async_path.py"});
  frames(2);
  ASSERT_EQ(slot_state(*obj), "ok") << slot_error(*obj);
  for (int i = 0; i < 200 && var<std::string>(*obj, "status") != "ready"; ++i) {
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
    frames(1);
  }
  EXPECT_EQ(var<int32_t>(*obj, "unbaked", -1), 0) << "no ticket before a bake";
  EXPECT_EQ(var<std::string>(*obj, "cancelled_status"), "unknown");
  ASSERT_EQ(var<std::string>(*obj, "status"), "ready");
  EXPECT_TRUE(var<bool>(*obj, "found"));
  EXPECT_GT(var<int32_t>(*obj, "count"), 0);
  EXPECT_FLOAT_EQ(var<float>(*obj, "last_x"), 64.0f);
  EXPECT_EQ(var<std::string>(*obj, "again"), "unknown");
}

// bake_async(): the grid arrives on a later frame; find_path() works once
// bake_pending() is false (spec/59_main_loop_performance DESIGN 8).
TEST_F(ScriptManagerTest, AsyncNavBakeIsUsableOnceItIsNoLongerPending) {
  write("scripts/async_bake.py", R"(
import genie
from genie import Behaviour
class Bake(Behaviour):
    def on_start(self):
        self.before = self.find()
        genie.nav.bake_async(self.scene)
        self.found = False
        self.early = False
        self.ready = False
    def find(self):
        return genie.nav.find_path(self.scene, 0.0, 0.0, 64.0, 0.0).found
    def on_tick(self, dt):
        if self.ready:
            return
        # In this order: the bake may arrive between the two calls.
        found = self.find()
        if genie.nav.bake_pending(self.scene):
            self.early = self.early or found
        else:
            self.ready = True
            self.found = self.find()
)");
  for (float y : {-64.0f, 64.0f}) {
    auto wall = add_object(y < 0 ? "Top" : "Bottom", 32.0f, y);
    auto rb = dynamic::instantiate<genie::rigidbody_component>(
        "genie"_key, "RigidbodyComponent"_key);
    (*rb)["body_type"_key] = "Static"_key;
    (*rb)["width"_key] = 160.0f;
    (*rb)["height"_key] = 16.0f;
    wall->set_component(
        "RigidbodyComponent"_key,
        dynamic_ptr{std::static_pointer_cast<dynamic>(rb)});
  }
  auto obj = add_object("A", 0, 0, {"scripts/async_bake.py"});
  frames(1);
  ASSERT_EQ(slot_state(*obj), "ok") << slot_error(*obj);
  EXPECT_FALSE(var<bool>(*obj, "before", true)) << "nothing is baked yet";
  for (int i = 0; i < 200 && !var<bool>(*obj, "ready"); ++i) {
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
    frames(1);
  }
  ASSERT_TRUE(var<bool>(*obj, "ready"));
  EXPECT_FALSE(var<bool>(*obj, "early", true)) << "a pending bake answers no search";
  EXPECT_TRUE(var<bool>(*obj, "found"));
}

// ── Coroutines (DESIGN 8.3) ──────────────────────────────────────────────────

TEST_F(ScriptManagerTest, GeneratorCoroutinesComposeAndWaitFrames) {
  write("scripts/co.py", R"(
import genie
from genie import Behaviour
class Co(Behaviour):
    def on_start(self):
        self.step = 0
        self.handle = self.start(self.run())
    def inner(self):
        yield genie.wait_frames(2)
        self.step = 2
    def run(self):
        self.step = 1
        yield self.inner()
        self.step = 3
)");
  auto obj = add_object("A", 0, 0, {"scripts/co.py"});
  frames(1);
  ASSERT_EQ(slot_state(*obj), "ok") << slot_error(*obj);
  EXPECT_EQ(var<int32_t>(*obj, "step"), 1);
  frames(4);
  EXPECT_EQ(var<int32_t>(*obj, "step"), 3);
  EXPECT_EQ(coroutines_->running_count(), 0u);
}

TEST_F(ScriptManagerTest, CoroutineWaitUntilAndSeconds) {
  write("scripts/co2.py", R"(
import genie
from genie import Behaviour
class Co2(Behaviour):
    def on_start(self):
        self.step = 0
        self.ready = False
        self.start(self.run())
    def go(self):
        self.ready = True
    def run(self):
        yield genie.wait_until(lambda: self.ready)
        self.step = 1
        yield genie.wait_seconds(0.5)
        self.step = 2
)");
  auto obj = add_object("A", 0, 0, {"scripts/co2.py"});
  frames(3);
  EXPECT_EQ(var<int32_t>(*obj, "step"), 0);
  scripts_->runtime()->queue_call(obj->id().id, 0, "go", nullptr);
  frames(2);
  EXPECT_EQ(var<int32_t>(*obj, "step"), 1);
  frames(20);
  EXPECT_EQ(var<int32_t>(*obj, "step"), 1);
  frames(20);
  EXPECT_EQ(var<int32_t>(*obj, "step"), 2);
}

TEST_F(ScriptManagerTest, CoroutinesStopWithTheInstance) {
  write("scripts/co3.py", R"(
import genie
from genie import Behaviour
class Co3(Behaviour):
    def on_start(self):
        self.start(self.forever())
    def forever(self):
        while True:
            yield genie.next_frame()
)");
  add_object("A", 0, 0, {"scripts/co3.py"});
  frames(2);
  EXPECT_EQ(coroutines_->running_count(), 1u);
  scripts_->clear();
  EXPECT_EQ(coroutines_->running_count(), 0u);
}

TEST_F(ScriptManagerTest, RaisingCoroutineFaultsTheSlot) {
  write("scripts/co4.py", R"(
import genie
from genie import Behaviour
class Co4(Behaviour):
    def on_start(self):
        self.start(self.bad())
    def bad(self):
        yield genie.next_frame()
        raise KeyError('nope')
)");
  auto obj = add_object("A", 0, 0, {"scripts/co4.py"});
  frames(4);
  EXPECT_EQ(slot_state(*obj), "faulted");
  EXPECT_NE(slot_error(*obj).find("KeyError"), std::string::npos);
}

// ── genie API (DESIGN 9) ─────────────────────────────────────────────────────

TEST_F(ScriptManagerTest, SpawnCloneAndDestroy) {
  write("scripts/spawner.py", R"(
import genie
from genie import Behaviour, vec2
class Spawner(Behaviour):
    def on_start(self):
        coin = genie.scene.spawn('Coin', at=vec2(10, 20),
                                 components={'TriggerComponent': {'width': 4.0}})
        self.coin_x = coin.pose.position.x
        self.coin_w = coin.trigger.width
        twin = genie.scene.clone(coin, name='Coin2', at=vec2(30, 0))
        self.twin_x = twin.pose.position.x
        self.distinct = coin.object_id != twin.object_id
        self.count = len(genie.scene.find_all('Coin'))
        genie.scene.destroy(coin)
        self.frames = 0
    def on_tick(self, dt):
        self.frames += 1
        if self.frames == 2:
            self.after = len(genie.scene.find_all('Coin')) + len(genie.scene.find_all('Coin2'))
)");
  auto obj = add_object("Spawner", 0, 0, {"scripts/spawner.py"});
  frames(3);
  ASSERT_EQ(slot_state(*obj), "ok") << slot_error(*obj);
  EXPECT_FLOAT_EQ(var<float>(*obj, "coin_x"), 10.0f);
  EXPECT_FLOAT_EQ(var<float>(*obj, "coin_w"), 4.0f);
  EXPECT_FLOAT_EQ(var<float>(*obj, "twin_x"), 30.0f);
  EXPECT_TRUE(var<bool>(*obj, "distinct"));
  EXPECT_EQ(var<int32_t>(*obj, "count"), 1);
  EXPECT_EQ(var<int32_t>(*obj, "after"), 1);
}

TEST_F(ScriptManagerTest, InstantiatePrefabCreatesALinkedInstance) {
  write("prefabs/coin.prefab", bdg::genie::test::baked_prefab(R"({"genie_prefab": 1, "root": {"class": "Object", "fields": {"name": "Coin"},
      "components": [{"class": "TriggerComponent", "fields": {"width": 3.0}}],
      "children": [{"key": "Shine", "class": "Object", "node": "#80000001", "fields": {"name": "Shine"}}]}})"));
  write("scripts/minter.py", R"(
import genie
from genie import Behaviour, vec2
class Minter(Behaviour):
    def on_start(self):
        coin = genie.scene.instantiate('prefabs/coin.prefab', at=vec2(5, 6), name='Gold')
        self.name = coin.name
        self.x = coin.pose.position.x
        self.w = coin.trigger.width
        self.link = coin.prefab.prefab
        self.shine = genie.scene.find('Shine') is not None
        try:
            genie.scene.instantiate('prefabs/missing.prefab')
            self.missing_error = False
        except RuntimeError:
            self.missing_error = True
)");
  auto obj = add_object("Minter", 0, 0, {"scripts/minter.py"});
  frames(1);
  ASSERT_EQ(slot_state(*obj), "ok") << slot_error(*obj);
  EXPECT_EQ(var<std::string>(*obj, "name"), "Gold");
  EXPECT_FLOAT_EQ(var<float>(*obj, "x"), 5.0f);
  EXPECT_FLOAT_EQ(var<float>(*obj, "w"), 3.0f);
  EXPECT_EQ(var<std::string>(*obj, "link"), "prefabs/coin.prefab");
  EXPECT_TRUE(var<bool>(*obj, "shine"));
  EXPECT_TRUE(var<bool>(*obj, "missing_error"));
}

TEST_F(ScriptManagerTest, ANewObjectStartsInTheFrameThatMadeIt) {
  // Each makes the next: in on_tick, in on_start, for a message, in a handler.
  const auto prefab = [&](const std::string& name) {
    write("prefabs/" + name + ".prefab", bdg::genie::test::baked_prefab(R"({"genie_prefab": 1, "root": {"class": "Object", "fields": {"name": "New"},
      "components": [{"class": "ScriptComponent", "fields": {"slots": {"$obj": {"fields": {
          "0": {"$obj": {"fields": {"script": "scripts/)" + name + R"(.py", "enabled": true}}}}}}}}]}})"));
  };
  for (const char* name : {"first", "second", "third", "fourth"})
    prefab(name);
  write("scripts/first.py", R"(
import genie
from genie import Behaviour
class First(Behaviour):
    def on_start(self):
        self.object.name = 'first'
        genie.send(genie.scene.instantiate('prefabs/second.prefab'), 'make')
    def on_tick(self, dt):
        self.object.name = 'first ticked'
)");
  write("scripts/second.py", R"(
import genie
from genie import Behaviour
class Second(Behaviour):
    def on_start(self):
        self.object.name = 'second'
        self.subscribe('more', lambda e: genie.scene.instantiate('prefabs/fourth.prefab'))
    def make(self):
        genie.scene.instantiate('prefabs/third.prefab')
        genie.publish('more')
)");
  for (const char* name : {"third", "fourth"})
    write("scripts/" + std::string{name} + ".py", "from genie import Behaviour\nclass Last(Behaviour):\n"
        "    def on_start(self):\n        self.object.name = '" + std::string{name} + "'\n");
  write("scripts/maker.py", R"(
import genie
from genie import Behaviour
class Maker(Behaviour):
    def on_create(self):
        self.ticks = 0
    def on_tick(self, dt):
        self.ticks += 1
        if self.ticks == 2:
            genie.scene.instantiate('prefabs/first.prefab')
)");
  for (const char* name : {"first", "second", "third", "fourth"}) // as the start of a scene loads them
    assets_->load("scripts/" + std::string{name} + ".py", "ScriptAsset"_key);
  const auto named = [&](const std::string& name) {
    bool found = false;
    (*layer_->findField<dynamic_ptr>("objects"_key))->forEach([&](bdg::bison::key_t, const bdg::bison::field& f) {
      if (f.is<dynamic_ptr>())
        found = found || f.as<dynamic_ptr>()->get_as<std::string>("name"_key, "") == name;
    });
    return found;
  };
  auto obj = add_object("Maker", 0, 0, {"scripts/maker.py"});
  frames(1);
  EXPECT_FALSE(named("first"));
  frames(1);
  ASSERT_EQ(slot_state(*obj), "ok") << slot_error(*obj);
  for (const char* name : {"first", "second", "third", "fourth"})
    EXPECT_TRUE(named(name)) << name;
  frames(1);
  EXPECT_TRUE(named("first ticked")) << "on_tick follows in the next frame";
}

// It has a body in the frame that made it, before its scripts start.
TEST_F(ScriptManagerTest, AnObjectThatAppearsUnderABodyIsToldAfterItsStart) {
  write("prefabs/pickup.prefab", bdg::genie::test::baked_prefab(R"({"genie_prefab": 1, "root": {"class": "Object", "fields": {"name": "Pickup"},
      "components": [{"class": "TriggerComponent", "fields": {"width": 10.0, "height": 10.0}},
          {"class": "ScriptComponent", "fields": {"slots": {"$obj": {"fields": {
          "0": {"$obj": {"fields": {"script": "scripts/pickup.py", "enabled": true}}}}}}}}]}})"));
  write("scripts/pickup.py", R"(
import genie
from genie import Behaviour
class Pickup(Behaviour):
    def on_create(self):
        self.did = ''
    def on_start(self):
        self.did += 'start '
    def become(self):
        self.did += 'become '
    def on_enter(self, other):
        self.did += 'enter ' + other.name + ' '
        self.object.name = self.did
    def on_tick(self, dt):
        self.did += 'tick '
)");
  write("scripts/maker.py", R"(
import genie
from genie import Behaviour
class Maker(Behaviour):
    def on_create(self):
        self.ticks = 0
        self.entered = 0
    def on_tick(self, dt):
        self.ticks += 1
        if self.ticks == 2:
            genie.send(genie.scene.instantiate('prefabs/pickup.prefab'), 'become')
    def on_enter(self, other):
        self.entered += 1
)");
  assets_->load("scripts/pickup.py", "ScriptAsset"_key); // as the start of a scene loads it
  auto hero = add_object("Hero", 0, 0, {"scripts/maker.py"});
  auto rb = dynamic::instantiate<genie::rigidbody_component>("genie"_key, "RigidbodyComponent"_key);
  (*rb)["body_type"_key] = "Kinematic"_key;
  hero->set_component("RigidbodyComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(rb)});
  frames(5, /*with_physics=*/true);
  ASSERT_EQ(slot_state(*hero), "ok") << slot_error(*hero);
  EXPECT_EQ(var<int32_t>(*hero, "entered"), 1);
  std::string told;
  (*layer_->findField<dynamic_ptr>("objects"_key))->forEach([&](bdg::bison::key_t, const bdg::bison::field& f) {
    if (f.is<dynamic_ptr>() && f.as<dynamic_ptr>()->get_as<std::string>("name"_key, "") != "Hero")
      told = f.as<dynamic_ptr>()->get_as<std::string>("name"_key, "");
  });
  EXPECT_EQ(told, "start become enter Hero ") << "once, in this order, before the first on_tick";
}

// An event of the input comes before the scripts' tick, e.g. player_joined.
TEST_F(ScriptManagerTest, AnObjectMadeByAnEventGetsItsMessagesBeforeItsFirstTick) {
  write("prefabs/hero.prefab", bdg::genie::test::baked_prefab(R"({"genie_prefab": 1, "root": {"class": "Object", "fields": {"name": "Hero"},
      "components": [{"class": "ScriptComponent", "fields": {"slots": {"$obj": {"fields": {
          "0": {"$obj": {"fields": {"script": "scripts/hero.py", "enabled": true}}}}}}}}]}})"));
  write("scripts/hero.py", R"(
import genie
from genie import Behaviour
class Hero(Behaviour):
    def on_create(self):
        self.did = ''
    def on_start(self):
        self.did += 'start '
    def become(self):
        self.did += 'become '
    def on_tick(self, dt):
        genie.publish('hero_ticked', did=self.did)
)");
  write("scripts/choose.py", R"(
import genie
from genie import Behaviour
class Choose(Behaviour):
    seen: str = ''
    def on_start(self):
        self.subscribe('player_joined', self.on_joined)
        self.subscribe('hero_ticked', self.on_ticked)
    def on_joined(self, event):
        genie.send(genie.scene.instantiate('prefabs/hero.prefab'), 'become')
    def on_ticked(self, event):
        self.seen = event['params']['did']
)");
  assets_->load("scripts/hero.py", "ScriptAsset"_key);
  auto obj = add_object("Choose", 0, 0, {"scripts/choose.py"});
  frames(1);
  events_->send("player_joined"_key, bdg::bison::key_t{}, dynamic_ptr{std::make_shared<dynamic>()});
  events_->dispatch();
  frames(1);
  ASSERT_EQ(slot_state(*obj), "ok") << slot_error(*obj);
  EXPECT_EQ(var<std::string>(*obj, "seen"), "start become ");
}

TEST_F(ScriptManagerTest, MessagesToANewObjectWaitUntilItsScriptsStarted) {
  write("prefabs/shell.prefab", bdg::genie::test::baked_prefab(R"({"genie_prefab": 1, "root": {"class": "Object", "fields": {"name": "Shell"},
      "components": [{"class": "ScriptComponent", "fields": {"slots": {"$obj": {"fields": {
          "0": {"$obj": {"fields": {"script": "scripts/shell.py", "enabled": true}}}}}}}}]}})"));
  write("scripts/shell.py", R"(
from genie import Behaviour
class Shell(Behaviour):
    def on_start(self):
        self.object.name = 'started'
    def aim(self, speed):
        self.object.name += ' aim' + str(speed)
    def fire(self):
        self.object.name += ' fire'
)");
  write("scripts/cannon.py", R"(
import genie
from genie import Behaviour
class Cannon(Behaviour):
    def on_start(self):
        self.shell = genie.scene.instantiate('prefabs/shell.prefab')
        genie.send(self.shell, 'aim', 7)
        genie.send(self.shell, 'fire')
        self.seen = ''
    def on_tick(self, dt):
        self.seen = self.shell.name
)");
  auto obj = add_object("Cannon", 0, 0, {"scripts/cannon.py"});
  frames(4);
  ASSERT_EQ(slot_state(*obj), "ok") << slot_error(*obj);
  EXPECT_EQ(var<std::string>(*obj, "seen"), "started aim7 fire") << "after on_start, in order, once";
}

TEST_F(ScriptManagerTest, LoadSceneIsDeferredToFrameEnd) {
  auto other = scenes_->create("Other"_key);
  auto lyr = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
  other->add_layer(
      "L"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(lyr)});
  auto marker = genie::object::create("Level2Marker");
  lyr->add_object(
      "m"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(marker)});
  fs::create_directories(res_ / "levels");
  scenes_->save("Other"_key, "levels/two.scene");
  write("scripts/door.py", R"(
import genie
from genie import Behaviour
class Door(Behaviour):
    def on_start(self):
        genie.scene.load('levels/two.scene')
        self.still_here = genie.scene.find('Level2Marker', 'Main') is None
)");
  auto obj = add_object("Door", 0, 0, {"scripts/door.py"});
  frames(1);
  EXPECT_TRUE(var<bool>(*obj, "still_here"));
  auto main = scenes_->find("Main"_key);
  ASSERT_TRUE(main);
  bool found = false;
  main->for_each_layer_ordered([&](bdg::bison::key_t, genie::layer& l) {
    l.for_each_descendant([&](genie::object& o) {
      found = found || o.get_as<std::string>("name"_key) == "Level2Marker";
    });
  });
  EXPECT_TRUE(found);
}

TEST_F(ScriptManagerTest, StorageRoundTripsAndIsCapped) {
  write("scripts/save.py", R"(
import genie
from genie import Behaviour
class Save(Behaviour):
    def on_start(self):
        self.before = genie.storage.get('coins', 0)
        genie.storage.set('coins', self.before + 5)
        genie.storage.save()
        try:
            genie.storage.set('huge', 'x' * 8192)
            genie.storage.save()
            self.capped = False
        except RuntimeError:
            self.capped = True
        genie.storage.delete('huge')
)");
  genie::script_limits limits = relaxed_limits();
  limits.storage_bytes = 4096; // small cap: scripting.storage_kb in genie.json
  make_manager(limits);
  auto obj = add_object("A", 0, 0, {"scripts/save.py"});
  frames(1);
  ASSERT_EQ(slot_state(*obj), "ok") << slot_error(*obj);
  EXPECT_EQ(var<int32_t>(*obj, "before"), 0);
  EXPECT_TRUE(var<bool>(*obj, "capped"));
  EXPECT_TRUE(fs::exists(res_ / "genie" / "saves" / "storage.json"));
  // A new session (new VM) reads the saved value back.
  scripts_.reset();
  make_manager();
  frames(1);
  EXPECT_EQ(var<int32_t>(*obj, "before"), 5);
}

TEST_F(ScriptManagerTest, NetworkIsDeniedByDefault) {
  write("scripts/net.py", R"(
import genie
from genie import Behaviour
class Net(Behaviour):
    def on_start(self):
        try:
            genie.net.get('https://example.com/', lambda ok, body: None)
            self.denied = False
        except PermissionError:
            self.denied = True
)");
  auto obj = add_object("A", 0, 0, {"scripts/net.py"});
  frames(1);
  ASSERT_EQ(slot_state(*obj), "ok") << slot_error(*obj);
  EXPECT_TRUE(var<bool>(*obj, "denied"));
}

TEST_F(ScriptManagerTest, ScriptsCannotEscapeTheSandboxThroughGenie) {
  write("scripts/escape.py", R"(
import genie
from genie import Behaviour
class Escape(Behaviour):
    def on_start(self):
        self.results = ''
        for probe in ['import os', 'open("x")', 'genie.assets.unload("a", "B")', 'import sys; sys.exit()']:
            try:
                exec_ok = False
                if probe == 'import os':
                    import os
                elif probe.startswith('open'):
                    open('x')
                elif probe.startswith('genie'):
                    genie.assets.unload('a', 'B')
                else:
                    import sys
                    sys.exit()
                self.results += 'X'
            except BaseException:
                self.results += '.'
)");
  auto obj = add_object("A", 0, 0, {"scripts/escape.py"});
  frames(1);
  ASSERT_EQ(slot_state(*obj), "ok") << slot_error(*obj);
  EXPECT_EQ(var<std::string>(*obj, "results"), "....");
}

TEST_F(ScriptManagerTest, ImportsOtherScriptAssets) {
  write("scripts/lib/__init__.py", "");
  write("scripts/lib/mathx.py", "def triple(x):\n    return 3 * x\n");
  write("scripts/user.py", R"(
from genie import Behaviour
import scripts.lib.mathx as mathx
class User(Behaviour):
    def on_start(self):
        self.value = mathx.triple(5)
)");
  auto obj = add_object("A", 0, 0, {"scripts/user.py"});
  frames(1);
  ASSERT_EQ(slot_state(*obj), "ok") << slot_error(*obj);
  EXPECT_EQ(var<int32_t>(*obj, "value"), 15);
}

// ── Hot reload (DESIGN 8.5) ──────────────────────────────────────────────────

TEST_F(ScriptManagerTest, HotReloadKeepsMatchingAttributes) {
  write("scripts/hot.py", R"(
from genie import Behaviour
class Hot(Behaviour):
    def on_create(self):
        self.count = 0
        self.version = 1
    def on_tick(self, dt):
        self.count += 1
)");
  auto obj = add_object("A", 0, 0, {"scripts/hot.py"});
  frames(3);
  EXPECT_EQ(var<int32_t>(*obj, "count"), 3);
  auto asset = std::dynamic_pointer_cast<genie::script_asset>(
      assets_->find("scripts/hot.py", "ScriptAsset"_key));
  ASSERT_TRUE(asset);
  ASSERT_TRUE(asset->set_source(R"(
from genie import Behaviour
class Hot(Behaviour):
    def on_create(self):
        self.count = 0
        self.version = 2
    def on_tick(self, dt):
        self.count += 10
)"));
  frames(1);
  // count was carried over (3), then ticked with the new code (+10).
  EXPECT_EQ(var<int32_t>(*obj, "count"), 13);
  // A compile error keeps the old code running.
  ASSERT_TRUE(asset->set_source("def broken(:\n"));
  frames(1);
  EXPECT_EQ(slot_state(*obj), "ok");
  EXPECT_EQ(var<int32_t>(*obj, "count"), 23);
}

TEST_F(ScriptManagerTest, HotReloadWithARunTimeErrorKeepsTheOldCodeAndValues) {
  write("scripts/hot.py", R"(
from genie import Behaviour
step = 1
class Hot(Behaviour):
    def on_create(self):
        self.count = 0
    def on_tick(self, dt):
        self.count += step
)");
  auto obj = add_object("A", 0, 0, {"scripts/hot.py"});
  frames(1);
  auto asset = std::dynamic_pointer_cast<genie::script_asset>(assets_->find("scripts/hot.py", "ScriptAsset"_key));
  ASSERT_TRUE(asset);
  ASSERT_TRUE(asset->set_source("step = 100\nextra = 1\nraise ValueError('boom')\n"));
  frames(1);
  EXPECT_EQ(slot_state(*obj), "ok");
  EXPECT_EQ(var<int32_t>(*obj, "count"), 2);
}

// ── One module per script file (DESIGN 8.2) ──────────────────────────────────

TEST_F(ScriptManagerTest, AnObjectsScriptAndAnImportedOneAreTheSameModule) {
  write("scripts/lib/shared.py", R"(
from genie import Behaviour
seen = []
def add(name):
    seen.append(name)
class Shared(Behaviour):
    def on_tick(self, dt):
        self.count = len(seen)
        self.module = __name__
)");
  const std::string user = R"(
from genie import Behaviour
import scripts.lib.shared as shared
from .lib.shared import add
class User(Behaviour):
    def on_create(self):
        shared.add('a')
        add('b')
)";
  write("scripts/user.py", user);
  write("scripts/late_user.py", user);
  // One user is loaded before the object that has the script, one after it.
  add_object("User", 0, 0, {"scripts/user.py"});
  auto obj = add_object("Shared", 0, 0, {"scripts/lib/shared.py"});
  auto late = add_object("Late", 0, 0, {"scripts/late_user.py"});
  frames(2);
  ASSERT_EQ(slot_state(*obj), "ok") << slot_error(*obj);
  ASSERT_EQ(slot_state(*late), "ok") << slot_error(*late);
  EXPECT_EQ(var<int32_t>(*obj, "count"), 4);
  EXPECT_EQ(var<std::string>(*obj, "module"), "scripts.lib.shared");
}

TEST_F(ScriptManagerTest, ScriptsThatImportedAReloadedScriptSeeItsNewCode) {
  write("scripts/lib.py", R"(
from genie import Behaviour
value = 1
removed = 1
class Lib(Behaviour):
    pass
)");
  write("scripts/user.py", R"(
from genie import Behaviour
import scripts.lib as lib
class User(Behaviour):
    def on_tick(self, dt):
        self.value = lib.value
        self.removed = hasattr(lib, 'removed')
)");
  auto obj = add_object("User", 0, 0, {"scripts/user.py"});
  auto lib = add_object("Lib", 0, 0, {"scripts/lib.py"});
  frames(1);
  EXPECT_EQ(var<int32_t>(*obj, "value"), 1);
  auto asset = std::dynamic_pointer_cast<genie::script_asset>(assets_->find("scripts/lib.py", "ScriptAsset"_key));
  ASSERT_TRUE(asset);
  // The class has another name: the old one must not count as a second one.
  ASSERT_TRUE(asset->set_source("from genie import Behaviour\nvalue = 2\nclass Renamed(Behaviour):\n    pass\n"));
  frames(2);
  EXPECT_EQ(slot_state(*lib), "ok") << slot_error(*lib);
  EXPECT_EQ(var<int32_t>(*obj, "value"), 2);
  EXPECT_FALSE(var<bool>(*obj, "removed"));
}

TEST_F(ScriptManagerTest, AScriptWhoseImportFailedReportsItsOwnErrorAndCanBeFixed) {
  write("scripts/lib.py", "from genie import Behaviour\nclass Lib(Behaviour):\n    pass\n[x for x in range(3)]\nraise ValueError('boom')\n");
  write("scripts/user.py", "from genie import Behaviour\nimport scripts.lib\nclass User(Behaviour):\n    pass\n");
  auto user = add_object("User", 0, 0, {"scripts/user.py"});
  auto lib = add_object("Lib", 0, 0, {"scripts/lib.py"});
  frames(1);
  EXPECT_EQ(slot_state(*user), "compile_error");
  EXPECT_EQ(slot_state(*lib), "compile_error");
  EXPECT_NE(slot_error(*lib).find("boom"), std::string::npos) << slot_error(*lib);
  EXPECT_NE(slot_error(*user).find("boom"), std::string::npos) << slot_error(*user);
  auto asset = std::dynamic_pointer_cast<genie::script_asset>(assets_->find("scripts/lib.py", "ScriptAsset"_key));
  ASSERT_TRUE(asset);
  ASSERT_TRUE(asset->set_source("from genie import Behaviour\nclass Lib(Behaviour):\n    pass\n"));
  frames(1);
  EXPECT_EQ(slot_state(*lib), "ok") << slot_error(*lib);
}

TEST_F(ScriptManagerTest, ScriptsThatImportCannotNameStillRun) {
  const std::string source = R"(
import math
from genie import Behaviour
class Named(Behaviour):
    def on_create(self):
        self.root = int(math.sqrt(16))
)";
  const std::vector<std::string> paths{
      "scripts/my-script.py", "scripts/v1.2.py", "scripts/" + std::string(70, 'a') + ".py", "math.py",
      "scripts/pack/__init__.py"};
  for (const std::string& path : paths) {
    write(path, source);
    auto obj = add_object(path, 0, 0, {path});
    frames(1);
    ASSERT_EQ(slot_state(*obj), "ok") << path << ": " << slot_error(*obj);
    EXPECT_EQ(var<int32_t>(*obj, "root"), 4) << path;
  }
}

// ── Threading (DESIGN 10) ────────────────────────────────────────────────────

TEST_F(ScriptManagerTest, CallsFromOtherThreadsAreQueuedToTheTick) {
  write("scripts/q.py", R"(
from genie import Behaviour
class Q(Behaviour):
    def on_create(self):
        self.pokes = 0
    def poke(self, n):
        self.pokes += n
)");
  auto obj = add_object("A", 0, 0, {"scripts/q.py"});
  frames(1);
  dynamic params;
  params["object_id"_key] = obj->id();
  params["method"_key] = std::string{"poke"};
  auto args = std::make_shared<dynamic>();
  (*args)["0"_rkey] = int32_t{4}; // positional argument 0
  params["params"_key] = dynamic_ptr{args};
  std::thread t([&] { scripts_->call("call_script"_key, params); });
  t.join();
  EXPECT_EQ(var<int32_t>(*obj, "pokes"), 0)
      << "must not run on the calling thread";
  frames(1);
  EXPECT_EQ(var<int32_t>(*obj, "pokes"), 4);
}

TEST_F(ScriptManagerTest, StatusIsBisonReachable) {
  write(
      "scripts/ok.py",
      "from genie import Behaviour\nclass Ok(Behaviour):\n    pass\n");
  add_object("A", 0, 0, {"scripts/ok.py"});
  frames(1);
  dynamic result = scripts_->call("status"_key, dynamic{});
  EXPECT_EQ(result.get_as<int32_t>("count"_key, 0), 1);
  auto slots = result.get_as<dynamic_ptr>("slots"_key, dynamic_ptr{nullptr});
  ASSERT_TRUE(slots);
  auto first = slots->get_as<dynamic_ptr>("0"_key, dynamic_ptr{nullptr});
  ASSERT_TRUE(first);
  EXPECT_EQ(first->get_as<std::string>("state"_key), "ok");
  EXPECT_EQ(first->get_as<std::string>("script"_key), "scripts/ok.py");
}

// ── Tilemaps (spec/30_tilemaps step 16) ─────────────────────────────────────

TEST_F(ScriptManagerTest, ScriptPaintsTilemap) {
  write("scripts/tiles.py", R"(
from genie import Behaviour
class Tiles(Behaviour):
    def on_start(self):
        m = self.object.tilemap
        r = m.paint_group([0, 0, 1, 0], 2)
        self.changed = len(r.ids)
        m.place_stamp(5, 5, 3, 0)
        self.stamp = m.get_tile(5, 5)
        self.collision = m.tile_property(0, 0, 'collision')
        cell = m.world_to_cell(40.0, 8.0)
        self.cx = cell[0]
        self.cy = cell[1]
        self.empty = m.get_tile(9, 9)
)");
  auto obj = add_object("Map", 0, 0, {"scripts/tiles.py"});
  genie::tileset_definition def;
  def.atlas = "a.atlas";
  for (int32_t id : {1, 2}) {
    genie::tile_group g;
    g.id = id;
    g.name = id == 1 ? "grass" : "water";
    if (id == 2)
      g.properties["collision"] = std::string{"Full"};
    def.groups.push_back(g);
    genie::tile_def t;
    t.id = id;
    t.image = g.name;
    t.group = id;
    t.corners.assign(4, id);
    def.tiles.push_back(t);
  }
  genie::tile_group well;
  well.id = 3;
  well.name = "well";
  well.kind = genie::tile_group_kind::Stamp;
  well.variants = {{9}};
  def.groups.push_back(well);
  genie::tile_def w;
  w.id = 9;
  w.image = "well";
  w.group = 3;
  def.tiles.push_back(w);
  def.next_group_id = 4;
  def.next_tile_id = 10;
  auto ts = dynamic::instantiate<genie::tileset_asset>("genie"_key, "TilesetAsset"_key);
  ts->set_definition(def);
  (*ts)["state"_key] = "loaded"_key;
  auto map = dynamic::instantiate<genie::tilemap_component>("genie"_key, "TilemapComponent"_key);
  (*map)["cell_size"_key] = std::vector<float>{16.0f, 16.0f};
  obj->set_component("TilemapComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(map)});
  map->use_assets(ts, nullptr);
  frames(1);
  ASSERT_EQ(slot_state(*obj), "ok") << slot_error(*obj);
  EXPECT_EQ(var<int32_t>(*obj, "changed"), 2);
  EXPECT_EQ(map->get_tile({0, 0}), 2);
  EXPECT_EQ(var<int32_t>(*obj, "stamp"), 9);
  EXPECT_EQ(var<std::string>(*obj, "collision"), "Full");
  EXPECT_EQ(var<int32_t>(*obj, "empty"), 0);
  EXPECT_EQ(var<int32_t>(*obj, "cx", -1), 2);
  EXPECT_EQ(var<int32_t>(*obj, "cy", -1), 0);
}

TEST_F(ScriptManagerTest, ScriptPlaysTileSpritePages) {
  write("scripts/hero.py", R"(
from genie import Behaviour
class Hero(Behaviour):
    def on_start(self):
        body = self.object.tilemap
        body.time_offset = 0.5
        body.speed = 1.5
        body.iterations = 2
        self.found = self.object.get_component('TilemapComponent') is not None
        body.play('walk')
        self.walking = body.is_playing()
        body.pause()
        self.paused = not body.is_playing()
        body.resume()
        body.stop()
        self.stopped = not body.is_playing()
        body.play('attack', loop=False)
)");
  auto obj = add_object("Hero", 0, 0, {"scripts/hero.py"});
  auto sprite = dynamic::instantiate<genie::tile_sprite_component>("genie"_key, "TileSpriteComponent"_key);
  sprite->add_page("walk");
  sprite->add_page("attack");
  obj->set_component("TileSpriteComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(sprite)});
  frames(1);
  ASSERT_EQ(slot_state(*obj), "ok") << slot_error(*obj);
  EXPECT_TRUE(var<bool>(*obj, "walking"));
  EXPECT_TRUE(var<bool>(*obj, "paused"));
  EXPECT_TRUE(var<bool>(*obj, "stopped"));
  EXPECT_EQ(sprite->page(), "attack");
  EXPECT_FALSE(sprite->loop());
  EXPECT_TRUE(sprite->is_playing());
  EXPECT_FLOAT_EQ(sprite->time_offset(), 0.5f);
  EXPECT_FLOAT_EQ(sprite->speed(), 1.5f);
  EXPECT_EQ(sprite->iterations(), 2);
  EXPECT_TRUE(var<bool>(*obj, "found"));
}

// ── Post-processing from scripts (spec/34_post_processing PLAN step 10) ──────

TEST_F(ScriptManagerTest, ScriptsDriveCameraEffectSlots) {
  write("scripts/flash.py", R"(
from genie import Behaviour
class Flash(Behaviour):
    def on_start(self):
        cam = self.object.camera
        cam.add_effect('postfx/hit_flash.postfx')
        cam.add_effect(path='postfx/vignette.postfx')
        cam.set_effect_param(0, 'amount', 0.8)
        cam.set_effect_param(1, 'color', [1.0, 0.0, 0.0])
        cam.set_effect_weight(1, 0.5)
        cam.move_effect(1, 0)
)");
  auto obj = add_object("Cam", 0, 0, {"scripts/flash.py"});
  auto cam = dynamic::instantiate<genie::camera_component>("genie"_key, "CameraComponent"_key);
  obj->set_component("CameraComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(cam)});
  frames(1);
  ASSERT_EQ(slot_state(*obj), "ok") << slot_error(*obj);
  ASSERT_EQ(cam->effect_count(), 2);
  auto flash = std::make_shared<genie::post::effect_definition>();
  flash->params = {genie::post::param_def{"amount", 1}};
  auto vignette = std::make_shared<genie::post::effect_definition>();
  vignette->params = {genie::post::param_def{"color", 3}};
  const genie::post::slot_state first = cam->effect_state(0, vignette.get());
  EXPECT_EQ(first.effect, "postfx/vignette.postfx");
  EXPECT_FLOAT_EQ(first.weight, 0.5f);
  EXPECT_EQ(first.param_overrides.at("color"), (std::vector<float>{1.0f, 0.0f, 0.0f}));
  EXPECT_EQ(cam->effect_state(1, flash.get()).param_overrides.at("amount"), std::vector<float>{0.8f});
}

// ── Background loading (spec/35_async_loading step 6) ────────────────────────

TEST_F(ScriptManagerTest, LoadAsyncReportsToScriptsAndPreviousNamesTheOldScene) {
  scenes_->create("level"_key);
  scenes_->save("level"_key, "level.scene");
  scenes_->unload("level"_key);
  auto loader = genie::scene_loader::instantiate(scenes_, assets_, events_, res_);
  genie::script_services svc;
  svc.scenes = scenes_;
  svc.loader = loader;
  svc.events = events_;
  svc.assets = assets_;
  svc.coroutines = coroutines_;
  svc.resource_dir = res_;
  scripts_ = genie::script_manager::instantiate(svc, relaxed_limits());

  write("scripts/gate.py", R"(
import genie
from genie import Behaviour
class Gate(Behaviour):
    def on_start(self):
        self.done = ''
        self.progress = 0.0
        genie.scene.load_async('level.scene', 'next')
    def on_load_progress(self, info):
        self.progress = info['progress']
    def on_load_finished(self, info):
        self.done = info['name'] + ':' + info['previous'] + ':' + info['error']
)");
  register_key_name(bdg::bison::hash("Main"), "Main");
  auto obj = add_object("Gate", 0, 0, {"scripts/gate.py"});
  for (int i = 0; i < 2000 && var<std::string>(*obj, "done").empty(); ++i) {
    frames(1);
    loader->pump(nullptr, 4.0f);
    std::this_thread::sleep_for(std::chrono::milliseconds{1});
  }
  EXPECT_EQ(slot_state(*obj), "ok") << slot_error(*obj);
  EXPECT_EQ(var<std::string>(*obj, "done"), "next:Main:");
  EXPECT_FLOAT_EQ(var<float>(*obj, "progress"), 1.0f);
  EXPECT_EQ(scenes_->active(), "Main"_key); // until the script calls set_active
}

// With a loading screen in the project (config "loading.scene"), load() shows
// it while the level loads behind it.
/// A scene "Main" whose script loads "level.scene", in a project whose loading
/// screen is @p screen.
class LoadingScreenTest : public ScriptManagerTest {
 protected:
  void load_level_with(const std::string& screen) {
    for (const char* name : {"level", "wait"}) {
      scenes_->create(bdg::bison::key_t{name});
      scenes_->save(bdg::bison::key_t{name}, std::string{name} + ".scene");
      scenes_->unload(bdg::bison::key_t{name});
    }
    genie::config::load_layers({extensions::from_json(R"({"loading": {"scene": ")" + screen + R"("}})")});
    loader_ = genie::scene_loader::instantiate(scenes_, assets_, events_, res_);
    genie::script_services svc;
    svc.scenes = scenes_;
    svc.loader = loader_;
    svc.events = events_;
    svc.assets = assets_;
    svc.coroutines = coroutines_;
    svc.resource_dir = res_;
    scripts_ = genie::script_manager::instantiate(svc, relaxed_limits());
    write("scripts/gate.py", R"(
import genie
from genie import Behaviour
class Gate(Behaviour):
    def on_start(self):
        genie.scene.load('level.scene')
)");
    register_key_name(bdg::bison::hash("Main"), "Main");
    add_object("Gate", 0, 0, {"scripts/gate.py"});
  }

  void TearDown() override {
    genie::config::load_layers({});
    ScriptManagerTest::TearDown();
  }

  std::shared_ptr<genie::scene_loader> loader_;
};

TEST_F(LoadingScreenTest, LoadShowsTheProjectsLoadingScreen) {
  load_level_with("wait.scene");
  const auto before = scenes_->find("Main"_key);
  frames(1);
  EXPECT_EQ(scenes_->find("Main"_key), before); // not replaced yet
  loader_->pump(nullptr, 4.0f);
  scenes_->apply_switch();
  EXPECT_EQ(scenes_->active(), bdg::bison::key_t{genie::kLoadingScreenName});
  for (int i = 0; i < 2000 && loader_->pump(nullptr, 4.0f); ++i)
    std::this_thread::sleep_for(std::chrono::milliseconds{1});
  scenes_->apply_switch();
  EXPECT_EQ(scenes_->active(), "Main"_key);
  EXPECT_NE(scenes_->find("Main"_key), before);
}

TEST_F(LoadingScreenTest, AMissingScreenDoesNotKeepTheLevelFromLoading) {
  load_level_with("missing.scene");
  const auto before = scenes_->find("Main"_key);
  frames(1);
  EXPECT_NE(scenes_->find("Main"_key), before);
}

// ── The script walk (spec/66 CPU-3) ─────────────────────────────────────────

TEST_F(ScriptManagerTest, TheSceneIsWalkedOnlyWhenItsStructureChanges) {
  write("scripts/walk.py", R"(
from genie import Behaviour
class Walk(Behaviour):
    def on_create(self):
        self.ticks = 0
    def on_tick(self, dt):
        self.ticks += 1
)");
  auto obj = add_object("A", 0, 0, {"scripts/walk.py"});
  frames(3);
  const auto walks = scripts_->runtime()->scene_walks();
  frames(5);
  EXPECT_EQ(scripts_->runtime()->scene_walks(), walks);
  EXPECT_EQ(var<int32_t>(*obj, "ticks"), 8);
  auto late = add_object("B", 0, 0, {"scripts/walk.py"});
  frames(2);
  EXPECT_GT(scripts_->runtime()->scene_walks(), walks);
  EXPECT_EQ(var<int32_t>(*late, "ticks"), 2);
}

TEST_F(ScriptManagerTest, SlotsAddedAndReplacedAtRunTimeRun) {
  write("scripts/one.py", R"(
from genie import Behaviour
class One(Behaviour):
    def on_create(self):
        self.tag = 1
)");
  write("scripts/two.py", R"(
from genie import Behaviour
class Two(Behaviour):
    def on_create(self):
        self.tag = 2
)");
  auto obj = add_object("A", 0, 0, {"scripts/one.py"});
  frames(2);
  auto* sc = dynamic_cast<genie::script_component*>(obj->find_component("ScriptComponent"_key));
  ASSERT_NE(sc, nullptr);
  sc->add_slot("scripts/two.py");
  frames(2);
  EXPECT_EQ(var<int32_t>(*obj, "tag", 0, 1), 2) << slot_error(*obj, 1);
  (*sc->slot(0))["script"_key] = std::string{"scripts/two.py"};
  frames(2);
  EXPECT_EQ(var<int32_t>(*obj, "tag"), 2) << slot_error(*obj);
}

// spec/66 REN-5: a plain field write reaches the text culling index.
TEST_F(ScriptManagerTest, ResizingATextFromAScriptRecullsIt) {
  write("scripts/grow.py", R"(
from genie import Behaviour
class Grow(Behaviour):
    def on_start(self):
        self.object.text.width = 400.0
)");
  auto obj = add_object("sign", 0.0f, 0.0f, {"scripts/grow.py"});
  auto text = dynamic::instantiate<genie::text_component>("genie"_key, "TextComponent"_key);
  (*text)["width"_key] = 20.0f;
  (*text)["height"_key] = 10.0f;
  obj->set_component("TextComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(text)});
  std::vector<genie::object*> found;
  layer_->query_texts({{150.0f, -1.0f}, {151.0f, 1.0f}}, found);
  ASSERT_TRUE(found.empty());

  frames(2);
  EXPECT_EQ(slot_error(*obj), "");
  layer_->query_texts({{150.0f, -1.0f}, {151.0f, 1.0f}}, found);
  EXPECT_EQ(found.size(), 1u);
}

// The camera of a demo scene: texts ride on an object a script moves.
TEST_F(ScriptManagerTest, MovingAParentFromAScriptRecullsItsChildTexts) {
  write("scripts/walk.py", R"(
from genie import Behaviour, vec2
class Walk(Behaviour):
    def on_start(self):
        self.object.pose.position = vec2(500.0, 0.0)
)");
  auto obj = add_object("camera", 0.0f, 0.0f, {"scripts/walk.py"});
  auto title = genie::object::create("title");
  title->set_component("PoseComponent"_key, dynamic::create_instance("genie"_key, "PoseComponent"_key));
  auto text = dynamic::instantiate<genie::text_component>("genie"_key, "TextComponent"_key);
  (*text)["width"_key] = 20.0f;
  (*text)["height"_key] = 10.0f;
  title->set_component("TextComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(text)});
  obj->add_child("title"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(title)});
  std::vector<genie::object*> found;
  layer_->query_texts({{-1.0f, -1.0f}, {1.0f, 1.0f}}, found);
  ASSERT_EQ(found.size(), 1u);

  frames(2);
  EXPECT_EQ(slot_error(*obj), "");
  found.clear();
  layer_->query_texts({{499.0f, -1.0f}, {501.0f, 1.0f}}, found);
  EXPECT_EQ(found.size(), 1u);
}
