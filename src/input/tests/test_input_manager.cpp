// MIT License © 2026 Binary Dice Games
// Tests for genie::input_manager (spec/12_input/DESIGN.md). Every behavioral
// assertion below is driven entirely through debug_set_key_down()/
// debug_set_axis_value() + debug_tick() -- never real SDL -- mirroring
// physics_manager::debug_step()'s "bypass the real driver" precedent
// (test_physics_manager.cpp), so these tests are deterministic and
// headless-safe. Action maps are built procedurally (bypassing file I/O)
// except for the one end-to-end load_action_maps() test at the bottom;
// config parsing/validation itself is covered separately by
// test_input_config.cpp.
#include "tests/bake_fixture.hpp"

#include <gtest/gtest.h>

#include "src/events/event_manager.hpp"
#include "src/input/input_manager.hpp"
#include "src/server/genie_registry.hpp"

#include <context/context.hpp>

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

using namespace bdg::bison;

namespace genie = bdg::genie;
namespace wish = bdg::wish;
namespace bison = bdg::bison;

namespace {

// One session's worth of state, providing a real sandboxed resource_dir --
// mirrors src/scene/tests/test_scene_serialization.cpp's
// SceneSerializationTest fixture.
struct InputManagerTest : public ::testing::Test {
  wish::sync_context_ptr sync_sess;
  std::filesystem::path resource_dir;
  genie::event_manager_ptr events;
  genie::input_manager_ptr input;

  void SetUp() override {
    genie::register_engine_classes();

    static std::atomic<uint32_t> next_id{1};
    sync_sess = std::make_shared<wish::sync_context>(
        std::in_place, std::make_unique<wish::context>(bison::key_t{next_id.fetch_add(1)}));
    resource_dir = wish::context_wlock{*sync_sess}->resource_dir;

    events = genie::event_manager::instantiate();
    input = genie::input_manager::instantiate(events, resource_dir);
  }

  static genie::input_action_map_ptr make_map(const std::string& name) {
    auto map = dynamic::instantiate<genie::input_action_map>("genie"_key, "InputActionMap"_key);
    (*map)["name"_key] = name;
    return map;
  }

  static dynamic_ptr make_binding(bison::key_t control, bison::key_t axis_role = "none"_key, float scale = 1.0f) {
    return make_device_binding("keyboard"_key, control, axis_role, scale);
  }

  static dynamic_ptr make_device_binding(
      bison::key_t device, bison::key_t control, bison::key_t axis_role = "none"_key, float scale = 1.0f) {
    auto binding = dynamic::instantiate<genie::input_binding>("genie"_key, "InputBinding"_key);
    (*binding)["device"_key] = device;
    (*binding)["control"_key] = control;
    (*binding)["axis_role"_key] = axis_role;
    (*binding)["scale"_key] = scale;
    return binding;
  }

  // A "gesture"-kind action: one binding, device="gesture",
  // control=<gesture_type> -- see input_gesture_recognizer.hpp/DESIGN.md.
  static dynamic_ptr make_gesture_action(
      const std::string& name, bison::key_t gesture_type, const std::vector<bison::key_t>& channels) {
    auto action = dynamic::instantiate<genie::input_action>("genie"_key, "InputAction"_key);
    (*action)["name"_key] = name;
    (*action)["kind"_key] = "gesture"_key;
    action->add_binding(bison::key_t{0U}, make_device_binding("gesture"_key, gesture_type));
    for (bison::key_t ch : channels)
      action->add_channel(ch);
    return action;
  }

  static dynamic_ptr make_button_action(const std::string& name, bison::key_t control, const std::vector<bison::key_t>& channels) {
    auto action = dynamic::instantiate<genie::input_action>("genie"_key, "InputAction"_key);
    (*action)["name"_key] = name;
    (*action)["kind"_key] = "button"_key;
    action->add_binding(bison::key_t{0U}, make_binding(control));
    for (bison::key_t ch : channels)
      action->add_channel(ch);
    return action;
  }

  static dynamic_ptr make_axis2d_action(
      const std::string& name, const std::vector<bison::key_t>& channels, float deadzone = 0.15f) {
    auto action = dynamic::instantiate<genie::input_action>("genie"_key, "InputAction"_key);
    (*action)["name"_key] = name;
    (*action)["kind"_key] = "axis2d"_key;
    (*action)["deadzone"_key] = deadzone;
    hash_t idx = 0;
    // WASD composite, using genie's Y-down convention
    // (spec/11_physics/DESIGN.md's "`physics_manager`" section): "up" (W) is
    // negative_y.
    action->add_binding(idx++, make_binding(bison::key_t{"w"}, "negative_y"_key));
    action->add_binding(idx++, make_binding(bison::key_t{"s"}, "positive_y"_key));
    action->add_binding(idx++, make_binding(bison::key_t{"a"}, "negative_x"_key));
    action->add_binding(idx++, make_binding(bison::key_t{"d"}, "positive_x"_key));
    for (bison::key_t ch : channels)
      action->add_channel(ch);
    return action;
  }
};

} // namespace

// ── button edge detection ────────────────────────────────────────────────

TEST_F(InputManagerTest, ButtonPressEmitsStartedThenNoChangeThenReleaseEmitsCanceled) {
  auto map = make_map("Player");
  map->add_action(make_button_action("Jump", bison::key_t{"space"}, {"on_player_jump"_key}));
  input->add_action_map(map);
  input->enable_action_map("Player");

  std::vector<genie::event> received;
  events->subscribe("on_player_jump"_key, [&](const genie::event& e) { received.push_back(e); });

  input->debug_set_key_down(bison::key_t{"space"}, true);
  input->debug_tick();
  ASSERT_EQ(received.size(), 1u);
  EXPECT_EQ((*received[0].params)["action"_key].as<std::string>(), "Jump");
  EXPECT_EQ((*received[0].params)["phase"_key].as<bison::key_t>().id, "started"_key.id);
  EXPECT_TRUE((*received[0].params)["pressed"_key].as<bool>());

  // No state change -- a second debug_tick() with space still held emits
  // nothing (proves resolution diffs against the last resolved state, not
  // just "is currently pressed").
  input->debug_tick();
  EXPECT_EQ(received.size(), 1u);

  input->debug_set_key_down(bison::key_t{"space"}, false);
  input->debug_tick();
  ASSERT_EQ(received.size(), 2u);
  EXPECT_EQ((*received[1].params)["phase"_key].as<bison::key_t>().id, "canceled"_key.id);
  EXPECT_FALSE((*received[1].params)["pressed"_key].as<bool>());
}

// ── injected input (MCP send_input / send_action) ────────────────────────

TEST_F(InputManagerTest, InjectedKeyDrivesTheActionsBoundToIt) {
  auto map = make_map("Player");
  map->add_action(make_button_action("Jump", bison::key_t{"space"}, {"on_player_jump"_key}));
  input->add_action_map(map);
  input->enable_action_map("Player");
  auto injector = std::make_shared<genie::input_injector>();
  input->set_injector(injector);

  genie::injected_step key;
  key.what = genie::injected_step::kind::key;
  key.name = "space";
  key.down = true;
  injector->submit({key});
  injector->next_frame();
  input->debug_tick();
  EXPECT_TRUE(input->action_pressed("Player/Jump"));

  key.down = false;
  injector->submit({key});
  injector->next_frame(); // ends the first call and releases
  input->debug_tick();
  EXPECT_FALSE(input->action_pressed("Player/Jump"));
}

TEST_F(InputManagerTest, InjectedActionEmitsEventsAndReturnsToItsBindings) {
  auto map = make_map("Player");
  map->add_action(make_button_action("Jump", bison::key_t{"space"}, {"on_player_jump"_key}));
  input->add_action_map(map);
  input->enable_action_map("Player");
  auto injector = std::make_shared<genie::input_injector>();
  input->set_injector(injector);
  std::vector<genie::event> received;
  events->subscribe("on_player_jump"_key, [&](const genie::event& e) { received.push_back(e); });

  genie::injected_step hold;
  hold.what = genie::injected_step::kind::action;
  hold.name = "Player/Jump";
  hold.action.pressed = true;
  genie::injected_step clear;
  clear.what = genie::injected_step::kind::action_clear;
  clear.name = "Player/Jump";
  injector->submit({hold, clear});

  injector->next_frame();
  input->debug_tick();
  ASSERT_EQ(received.size(), 1u);
  EXPECT_EQ((*received[0].params)["phase"_key].as<bison::key_t>().id, "started"_key.id);
  const auto actions = input->list_actions();
  ASSERT_EQ(actions.size(), 1u);
  EXPECT_EQ(actions[0].map + "/" + actions[0].name, "Player/Jump");
  EXPECT_EQ(actions[0].kind, "button");
  EXPECT_TRUE(actions[0].enabled);
  EXPECT_TRUE(actions[0].value.pressed);
  EXPECT_EQ(actions[0].controls, std::vector<std::string>{"space"});

  injector->next_frame();
  input->debug_tick();
  ASSERT_EQ(received.size(), 2u);
  EXPECT_EQ((*received[1].params)["phase"_key].as<bison::key_t>().id, "canceled"_key.id);
}

TEST_F(InputManagerTest, CaptureAlsoHoldsBackInjectedActions) {
  auto map = make_map("Player");
  map->add_action(make_button_action("Jump", bison::key_t{"space"}, {"on_player_jump"_key}));
  input->add_action_map(map);
  input->enable_action_map("Player");
  auto injector = std::make_shared<genie::input_injector>();
  input->set_injector(injector);
  genie::injected_step hold;
  hold.what = genie::injected_step::kind::action;
  hold.name = "Player/Jump";
  hold.action.pressed = true;
  injector->submit({hold});
  injector->next_frame();
  input->set_captured(true);
  input->debug_tick();
  EXPECT_FALSE(input->action_pressed("Player/Jump"));
}

// ── capture (the player's overlay) ───────────────────────────────────────

TEST_F(InputManagerTest, CapturedReadsEveryDeviceAsReleasedAndEndsHeldActions) {
  auto map = make_map("Player");
  map->add_action(make_button_action("Jump", bison::key_t{"space"}, {"on_player_jump"_key}));
  input->add_action_map(map);
  input->enable_action_map("Player");
  std::vector<genie::event> received;
  events->subscribe("on_player_jump"_key, [&](const genie::event& e) { received.push_back(e); });

  input->debug_set_key_down(bison::key_t{"space"}, true);
  input->debug_tick();
  EXPECT_TRUE(input->action_pressed("Jump"));

  // The key is still held, but the game must see it released.
  input->set_captured(true);
  EXPECT_TRUE(input->captured());
  input->debug_tick();
  EXPECT_FALSE(input->action_pressed("Jump"));
  ASSERT_EQ(received.size(), 2u);
  EXPECT_EQ((*received[1].params)["phase"_key].as<bison::key_t>().id, "canceled"_key.id);

  // Presses made while captured never reach the game...
  input->debug_set_key_down(bison::key_t{"space"}, false);
  input->debug_tick();
  input->debug_set_key_down(bison::key_t{"space"}, true);
  input->debug_tick();
  EXPECT_FALSE(input->action_pressed("Jump"));
  EXPECT_EQ(received.size(), 2u);

  // ...and releasing the capture resumes a still-held key as a fresh press.
  // (Real ticks re-sample SDL; debug state is injected, so inject it again.)
  input->set_captured(false);
  input->debug_set_key_down(bison::key_t{"space"}, true);
  input->debug_tick();
  EXPECT_TRUE(input->action_pressed("Jump"));
  EXPECT_EQ(received.size(), 3u);
}

TEST_F(InputManagerTest, DisabledMapDoesNotEmit) {
  auto map = make_map("Player");
  map->add_action(make_button_action("Jump", bison::key_t{"space"}, {"on_player_jump"_key}));
  input->add_action_map(map);
  // Deliberately not enabled.

  std::vector<genie::event> received;
  events->subscribe("on_player_jump"_key, [&](const genie::event& e) { received.push_back(e); });

  input->debug_set_key_down(bison::key_t{"space"}, true);
  input->debug_tick();
  EXPECT_TRUE(received.empty());
}

// ── axis2d composite resolution ──────────────────────────────────────────

TEST_F(InputManagerTest, WasdComposite2DAxisResolvesWithYDownConvention) {
  auto map = make_map("Player");
  map->add_action(make_axis2d_action("Move", {"on_player_movement"_key}));
  input->add_action_map(map);
  input->enable_action_map("Player");

  // W = "up" = negative_y under genie's Y-down convention.
  input->debug_set_key_down(bison::key_t{"w"}, true);
  input->debug_tick();
  auto v = input->action_value2d("Move");
  EXPECT_FLOAT_EQ(v.x, 0.0f);
  EXPECT_FLOAT_EQ(v.y, -1.0f);

  input->debug_set_key_down(bison::key_t{"w"}, false);
  input->debug_set_key_down(bison::key_t{"d"}, true);
  input->debug_tick();
  v = input->action_value2d("Move");
  EXPECT_FLOAT_EQ(v.x, 1.0f);
  EXPECT_FLOAT_EQ(v.y, 0.0f);
}

TEST_F(InputManagerTest, DiagonalDoesNotNormalizeInV1) {
  auto map = make_map("Player");
  map->add_action(make_axis2d_action("Move", {"on_player_movement"_key}));
  input->add_action_map(map);
  input->enable_action_map("Player");

  input->debug_set_key_down(bison::key_t{"w"}, true); // negative_y
  input->debug_set_key_down(bison::key_t{"d"}, true); // positive_x
  input->debug_tick();

  auto v = input->action_value2d("Move");
  // Documented v1 behavior (spec/12_input/DESIGN.md's "Known limitations"
  // section): a diagonal press resolves to (1, -1), length ~1.41, not a
  // normalized unit vector.
  EXPECT_FLOAT_EQ(v.x, 1.0f);
  EXPECT_FLOAT_EQ(v.y, -1.0f);
  EXPECT_NEAR(v.length(), std::sqrt(2.0f), 1e-4f);
}

// ── the user's core scenarios ────────────────────────────────────────────

TEST_F(InputManagerTest, SameControlDrivesDifferentActionsInDifferentEnabledMaps) {
  auto player = make_map("Player");
  player->add_action(make_button_action("Jump", bison::key_t{"space"}, {"on_player_jump"_key}));
  auto menu = make_map("Menu");
  menu->add_action(make_button_action("Pause", bison::key_t{"space"}, {"on_ui_pause"_key}));

  input->add_action_map(player);
  input->add_action_map(menu);
  input->enable_action_map("Player");
  input->enable_action_map("Menu");

  std::vector<genie::event> jump_events, pause_events;
  events->subscribe("on_player_jump"_key, [&](const genie::event& e) { jump_events.push_back(e); });
  events->subscribe("on_ui_pause"_key, [&](const genie::event& e) { pause_events.push_back(e); });

  input->debug_set_key_down(bison::key_t{"space"}, true);
  input->debug_tick();

  EXPECT_EQ(jump_events.size(), 1u);
  EXPECT_EQ(pause_events.size(), 1u);
}

TEST_F(InputManagerTest, OneActionFansOutToMultipleChannels) {
  auto map = make_map("Player");
  map->add_action(make_button_action("Jump", bison::key_t{"space"}, {"on_player_jump"_key, "on_ui_sound"_key}));
  input->add_action_map(map);
  input->enable_action_map("Player");

  std::vector<genie::event> jump_events, sound_events;
  events->subscribe("on_player_jump"_key, [&](const genie::event& e) { jump_events.push_back(e); });
  events->subscribe("on_ui_sound"_key, [&](const genie::event& e) { sound_events.push_back(e); });

  input->debug_set_key_down(bison::key_t{"space"}, true);
  input->debug_tick();

  EXPECT_EQ(jump_events.size(), 1u);
  EXPECT_EQ(sound_events.size(), 1u);
}

TEST_F(InputManagerTest, MultipleActionMapsEnabledConcurrentlyResolveIndependently) {
  auto player = make_map("Player");
  player->add_action(make_button_action("Jump", bison::key_t{"space"}, {"on_player_jump"_key}));
  auto vehicle = make_map("Vehicle");
  vehicle->add_action(make_button_action("Honk", bison::key_t{"h"}, {"on_vehicle_honk"_key}));

  input->add_action_map(player);
  input->add_action_map(vehicle);
  input->enable_action_map("Player");
  input->enable_action_map("Vehicle");

  input->debug_set_key_down(bison::key_t{"space"}, true);
  input->debug_set_key_down(bison::key_t{"h"}, true);
  input->debug_tick();

  EXPECT_TRUE(input->action_pressed("Jump"));
  EXPECT_TRUE(input->action_pressed("Honk"));
}

// ── polling API ──────────────────────────────────────────────────────────

TEST_F(InputManagerTest, PollingApiReflectsMostRecentDebugTick) {
  auto map = make_map("Player");
  map->add_action(make_button_action("Jump", bison::key_t{"space"}, {"on_player_jump"_key}));
  map->add_action(make_axis2d_action("Move", {"on_player_movement"_key}));
  input->add_action_map(map);
  input->enable_action_map("Player");

  EXPECT_FALSE(input->action_pressed("Jump"));

  input->debug_set_key_down(bison::key_t{"space"}, true);
  input->debug_set_key_down(bison::key_t{"a"}, true);
  input->debug_tick();

  EXPECT_TRUE(input->action_pressed("Jump"));
  auto v = input->action_value2d("Move");
  EXPECT_FLOAT_EQ(v.x, -1.0f);

  // Unknown action name / unenabled map: safe defaults, no throw.
  EXPECT_FALSE(input->action_pressed("NoSuchAction"));
  EXPECT_FLOAT_EQ(input->action_value("NoSuchAction"), 0.0f);
}

// ── enable/disable lifecycle ─────────────────────────────────────────────

TEST_F(InputManagerTest, DisableWhileHeldThenReenableEmitsFreshStarted) {
  auto map = make_map("Player");
  map->add_action(make_button_action("Jump", bison::key_t{"space"}, {"on_player_jump"_key}));
  input->add_action_map(map);
  input->enable_action_map("Player");

  std::vector<genie::event> received;
  events->subscribe("on_player_jump"_key, [&](const genie::event& e) { received.push_back(e); });

  input->debug_set_key_down(bison::key_t{"space"}, true);
  input->debug_tick();
  ASSERT_EQ(received.size(), 1u);

  input->disable_action_map("Player");
  EXPECT_FALSE(input->is_action_map_enabled("Player"));
  input->debug_tick(); // disabled -- no release synthesized, no new event
  EXPECT_EQ(received.size(), 1u);

  input->enable_action_map("Player");
  input->debug_tick(); // still held -- a fresh "started" fires
  ASSERT_EQ(received.size(), 2u);
  EXPECT_EQ((*received[1].params)["phase"_key].as<bison::key_t>().id, "started"_key.id);
}

TEST_F(InputManagerTest, EnablingUnknownMapNameIsANoOp) {
  input->enable_action_map("DoesNotExist");
  EXPECT_FALSE(input->is_action_map_enabled("DoesNotExist"));
}

// ── end-to-end file loading ──────────────────────────────────────────────

TEST_F(InputManagerTest, LoadActionMapsFromRealJsonFileEndToEnd) {
  const char* json = R"({
    "action_maps": [
      {
        "name": "Player",
        "actions": [
          {
            "name": "Jump",
            "kind": "button",
            "bindings": [{"device": "keyboard", "control": "space"}],
            "channels": ["on_player_jump"]
          }
        ]
      }
    ]
  })";
  std::filesystem::create_directories(resource_dir);
  std::ofstream out(resource_dir / "player_actions.inputmap", std::ios::binary);
  out << bdg::genie::test::baked_input_map(json);
  out.close();

  auto names = input->load_action_maps("player_actions.inputmap");
  ASSERT_EQ(names.size(), 1u);
  EXPECT_EQ(names[0], "Player");

  input->enable_action_map("Player");
  std::vector<genie::event> received;
  events->subscribe("on_player_jump"_key, [&](const genie::event& e) { received.push_back(e); });

  input->debug_set_key_down(bison::key_t{"space"}, true);
  input->debug_tick();
  EXPECT_EQ(received.size(), 1u);
}

TEST_F(InputManagerTest, LoadActionMapsWithEscapingPathThrows) {
  EXPECT_THROW(input->load_action_maps("../outside.inputmap"), std::runtime_error);
}

TEST_F(InputManagerTest, LoadActionMapsRejectsSourceJsonAndStaleFiles) {
  std::filesystem::create_directories(resource_dir);
  const std::string json = R"({"action_maps": [{"name": "M", "actions": []}]})";
  std::ofstream(resource_dir / "raw.json") << json;
  EXPECT_THROW(input->load_action_maps("raw.json"), std::runtime_error);
  auto stale = bdg::genie::test::baked_input_map(json);
  stale[4] = 42; // version
  std::ofstream(resource_dir / "stale.inputmap", std::ios::binary) << stale;
  try {
    input->load_action_maps("stale.inputmap");
    FAIL() << "accepted a stale input map";
  } catch (const std::runtime_error& e) {
    EXPECT_NE(std::string{e.what()}.find("rebuild the assets"), std::string::npos);
  }
}

// ── generic bison-dispatch smoke test ──────────────────────────────────────
// (spec/18_architecture_migration/PLAN.md step 7)
//
// Drives add_action_map/enable_action_map/is_action_map_enabled/
// action_pressed/action_value/action_value2d purely through dynamic::call(),
// the same generic path RMI and MCP use -- not
// input_manager's own typed C++ API -- proving the bison method surface is
// actually reachable generically.
TEST_F(InputManagerTest, CoreCapabilityReachableViaGenericBisonDispatch) {
  auto map = make_map("Player");
  map->add_action(make_button_action("Jump", bison::key_t{"space"}, {"on_player_jump"_key}));
  map->add_action(make_axis2d_action("Move", {"on_player_movement"_key}));

  dynamic& input_dyn = *input;

  dynamic add_params;
  add_params["map"_key] = std::static_pointer_cast<dynamic>(map);
  input_dyn.call("add_action_map"_key, add_params);

  dynamic enable_params;
  enable_params["name"_key] = std::string{"Player"};
  input_dyn.call("enable_action_map"_key, enable_params);

  EXPECT_TRUE(input_dyn.call("is_action_map_enabled"_key, enable_params).get_as<bool>("value"_key, false));

  input->debug_set_key_down(bison::key_t{"space"}, true);
  input->debug_set_key_down(bison::key_t{"w"}, true);
  input->debug_tick();

  dynamic action_params;
  action_params["action_name"_key] = std::string{"Jump"};
  EXPECT_TRUE(input_dyn.call("action_pressed"_key, action_params).get_as<bool>("value"_key, false));

  action_params["action_name"_key] = std::string{"Move"};
  dynamic v2d = input_dyn.call("action_value2d"_key, action_params);
  EXPECT_FLOAT_EQ(v2d.get_as<float>("x"_key, -999.0f), 0.0f);
  EXPECT_FLOAT_EQ(v2d.get_as<float>("y"_key, -999.0f), -1.0f);

  dynamic disable_params;
  disable_params["name"_key] = std::string{"Player"};
  input_dyn.call("disable_action_map"_key, disable_params);
  EXPECT_FALSE(input_dyn.call("is_action_map_enabled"_key, enable_params).get_as<bool>("value"_key, false));
}

// ── multitouch: raw touch0..touch3 controls ─────────────────────────────

TEST_F(InputManagerTest, RawTouchControlsDriveButtonAndAxis2DActions) {
  auto map = make_map("Player");
  map->add_action(make_button_action("Touch0Down", bison::key_t{"touch0_down"}, {"on_touch0_down"_key}));
  auto move = dynamic::instantiate<genie::input_action>("genie"_key, "InputAction"_key);
  (*move)["name"_key] = "TouchDrag";
  (*move)["kind"_key] = "axis2d"_key;
  move->add_binding(bison::key_t{0U}, make_device_binding("touch"_key, bison::key_t{"touch0_x"}, "x"_key));
  move->add_binding(bison::key_t{1U}, make_device_binding("touch"_key, bison::key_t{"touch0_y"}, "y"_key));
  move->add_channel("on_touch_drag"_key);
  map->add_action(move);
  input->add_action_map(map);
  input->enable_action_map("Player");

  std::vector<genie::event> down_events, drag_events;
  events->subscribe("on_touch0_down"_key, [&](const genie::event& e) { down_events.push_back(e); });
  events->subscribe("on_touch_drag"_key, [&](const genie::event& e) { drag_events.push_back(e); });

  input->debug_inject_touch_points({{42, 0.25f, 0.75f}});
  input->debug_tick();

  ASSERT_EQ(down_events.size(), 1u);
  EXPECT_TRUE((*down_events[0].params)["pressed"_key].as<bool>());
  ASSERT_EQ(drag_events.size(), 1u);
  EXPECT_FLOAT_EQ((*drag_events[0].params)["value_x"_key].as<float>(), 0.25f);
  EXPECT_FLOAT_EQ((*drag_events[0].params)["value_y"_key].as<float>(), 0.75f);

  input->debug_inject_touch_points({});
  input->debug_tick();
  ASSERT_EQ(down_events.size(), 2u);
  EXPECT_FALSE((*down_events[1].params)["pressed"_key].as<bool>());
}

TEST_F(InputManagerTest, SecondTouchGetsIndependentSlot) {
  auto map = make_map("Player");
  map->add_action(make_button_action("Touch1Down", bison::key_t{"touch1_down"}, {"on_touch1_down"_key}));
  input->add_action_map(map);
  input->enable_action_map("Player");

  input->debug_inject_touch_points({{1, 0.1f, 0.1f}, {2, 0.9f, 0.9f}});
  input->debug_tick();
  EXPECT_TRUE(input->action_pressed("Touch1Down"));
}

// ── accelerometer ────────────────────────────────────────────────────────

TEST_F(InputManagerTest, AccelerometerControlsDriveAnAxis1DAction) {
  auto map = make_map("Player");
  auto action = dynamic::instantiate<genie::input_action>("genie"_key, "InputAction"_key);
  (*action)["name"_key] = "TiltForward";
  (*action)["kind"_key] = "axis1d"_key;
  (*action)["deadzone"_key] = 0.0f;
  action->add_binding(bison::key_t{0U}, make_device_binding("accelerometer"_key, bison::key_t{"accel_y"}));
  action->add_channel("on_tilt"_key);
  map->add_action(action);
  input->add_action_map(map);
  input->enable_action_map("Player");

  input->debug_set_axis_value(bison::key_t{"accel_y"}, 0.6f);
  input->debug_tick();
  EXPECT_FLOAT_EQ(input->action_value("TiltForward"), 0.6f);
}

// ── gestures ─────────────────────────────────────────────────────────────

TEST_F(InputManagerTest, TapGestureActionEmitsOnQuickShortTouch) {
  auto map = make_map("Player");
  map->add_action(make_gesture_action("TapAction", bison::key_t{"tap"}, {"on_tap"_key}));
  input->add_action_map(map);
  input->enable_action_map("Player");

  std::vector<genie::event> received;
  events->subscribe("on_tap"_key, [&](const genie::event& e) { received.push_back(e); });

  input->debug_inject_touch_points({{1, 0.5f, 0.5f}});
  input->debug_tick();
  EXPECT_TRUE(received.empty());

  input->debug_advance_time(std::chrono::milliseconds(100));
  input->debug_inject_touch_points({});
  input->debug_tick();

  ASSERT_EQ(received.size(), 1u);
  EXPECT_EQ((*received[0].params)["phase"_key].as<bison::key_t>().id, "performed"_key.id);
  EXPECT_FLOAT_EQ((*received[0].params)["x"_key].as<float>(), 0.5f);
}

TEST_F(InputManagerTest, PinchGestureActionEmitsScaleAsFingersSeparate) {
  auto map = make_map("Player");
  map->add_action(make_gesture_action("PinchAction", bison::key_t{"pinch"}, {"on_pinch"_key}));
  input->add_action_map(map);
  input->enable_action_map("Player");

  std::vector<genie::event> received;
  events->subscribe("on_pinch"_key, [&](const genie::event& e) { received.push_back(e); });

  input->debug_inject_touch_points({{1, 0.4f, 0.5f}, {2, 0.6f, 0.5f}});
  input->debug_tick();
  ASSERT_EQ(received.size(), 1u);
  EXPECT_EQ((*received[0].params)["phase"_key].as<bison::key_t>().id, "started"_key.id);

  input->debug_advance_time(std::chrono::milliseconds(20));
  input->debug_inject_touch_points({{1, 0.3f, 0.5f}, {2, 0.7f, 0.5f}});
  input->debug_tick();
  ASSERT_EQ(received.size(), 2u);
  EXPECT_EQ((*received[1].params)["phase"_key].as<bison::key_t>().id, "performed"_key.id);
  EXPECT_NEAR((*received[1].params)["scale"_key].as<float>(), 2.0f, 1e-4f);
}
