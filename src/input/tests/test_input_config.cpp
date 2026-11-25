// MIT License © 2026 Binary Dice Games
// Tests for input_config.hpp's pure parsing/validation
// (spec/12_input/DESIGN.md's "Config format and loading" section) -- no SDL, no
// input_manager, no file I/O: every case here feeds an in-memory JSON/YAML
// string directly to parse_action_maps_json()/parse_action_maps_yaml() and
// inspects the resulting input_action_map tree, or asserts a malformed document
// throws.
#include <gtest/gtest.h>

#include "src/input/input_config.hpp"
#include "src/server/genie_registry.hpp"

#include <string>
#include <vector>

using namespace bdg::bison;

namespace genie = bdg::genie;
namespace bison = bdg::bison;

namespace {

// register_engine_classes() is idempotent (see EventManagerTest's identical
// note) -- parsing constructs input_binding/input_action/input_action_map
// instances via their registered factories, so it must run first.
class InputConfigTest : public ::testing::Test {
 protected:
  void SetUp() override {
    genie::register_engine_classes();
  }
};

const char* kValidJson = R"({
  "action_maps": [
    {
      "name": "Player",
      "actions": [
        {
          "name": "Move",
          "kind": "axis2d",
          "bindings": [
            {"device": "keyboard", "control": "w", "axis_role": "negative_y"},
            {"device": "keyboard", "control": "s", "axis_role": "positive_y"},
            {"device": "keyboard", "control": "a", "axis_role": "negative_x"},
            {"device": "keyboard", "control": "d", "axis_role": "positive_x"}
          ],
          "channels": ["on_player_movement"]
        },
        {
          "name": "Jump",
          "kind": "button",
          "bindings": [{"device": "keyboard", "control": "space"}],
          "channels": ["on_player_jump", "on_ui_sound"]
        }
      ]
    }
  ]
})";

} // namespace

// ── valid documents ──────────────────────────────────────────────────────

TEST_F(InputConfigTest, ParsesValidJsonWithButtonAndComposite2DAxisActions) {
  auto maps = genie::parse_action_maps_json(kValidJson);
  ASSERT_EQ(maps.size(), 1u);
  EXPECT_EQ(maps[0]->get_as<std::string>("name"_key), "Player");

  genie::input_action* move = maps[0]->find_action("Move"_key);
  ASSERT_NE(move, nullptr);
  EXPECT_EQ(move->get_as<bison::key_t>("kind"_key).id, "axis2d"_key.id);
  int binding_count = 0;
  move->for_each_binding([&](bison::key_t, genie::input_binding&) { ++binding_count; });
  EXPECT_EQ(binding_count, 4);
  ASSERT_EQ(move->channels().size(), 1u);
  EXPECT_EQ(move->channels()[0].id, "on_player_movement"_key.id);

  genie::input_action* jump = maps[0]->find_action("Jump"_key);
  ASSERT_NE(jump, nullptr);
  EXPECT_EQ(jump->get_as<bison::key_t>("kind"_key).id, "button"_key.id);
  ASSERT_EQ(jump->channels().size(), 2u);
}

TEST_F(InputConfigTest, ParsesEquivalentYaml) {
  const char* yaml = R"(
action_maps:
  - name: Menu
    actions:
      - name: Confirm
        kind: button
        bindings:
          - device: keyboard
            control: enter
        channels:
          - on_ui_confirm
)";
  auto maps = genie::parse_action_maps_yaml(yaml);
  ASSERT_EQ(maps.size(), 1u);
  EXPECT_EQ(maps[0]->get_as<std::string>("name"_key), "Menu");
  genie::input_action* confirm = maps[0]->find_action("Confirm"_key);
  ASSERT_NE(confirm, nullptr);
  ASSERT_EQ(confirm->channels().size(), 1u);
  EXPECT_EQ(confirm->channels()[0].id, "on_ui_confirm"_key.id);
}

TEST_F(InputConfigTest, MultipleActionMapsInOneFileAllParsed) {
  const char* json = R"({
    "action_maps": [
      {"name": "Player", "actions": []},
      {"name": "Vehicle", "actions": []},
      {"name": "Menu", "actions": []}
    ]
  })";
  auto maps = genie::parse_action_maps_json(json);
  ASSERT_EQ(maps.size(), 3u);
  EXPECT_EQ(maps[0]->get_as<std::string>("name"_key), "Player");
  EXPECT_EQ(maps[1]->get_as<std::string>("name"_key), "Vehicle");
  EXPECT_EQ(maps[2]->get_as<std::string>("name"_key), "Menu");
}

// ── malformed documents ──────────────────────────────────────────────────

TEST_F(InputConfigTest, MissingActionMapsArrayThrows) {
  EXPECT_THROW(genie::parse_action_maps_json(R"({"not_action_maps": []})"), std::runtime_error);
}

TEST_F(InputConfigTest, ActionMapMissingNameThrows) {
  EXPECT_THROW(genie::parse_action_maps_json(R"({"action_maps": [{"actions": []}]})"), std::runtime_error);
}

TEST_F(InputConfigTest, ActionMissingNameThrows) {
  const char* json = R"({"action_maps": [{"name": "Player", "actions": [{"kind": "button"}]}]})";
  EXPECT_THROW(genie::parse_action_maps_json(json), std::runtime_error);
}

TEST_F(InputConfigTest, UnknownActionKindThrows) {
  const char* json =
      R"({"action_maps": [{"name": "Player", "actions": [{"name": "X", "kind": "bogus"}]}]})";
  EXPECT_THROW(genie::parse_action_maps_json(json), std::runtime_error);
}

TEST_F(InputConfigTest, UnknownDeviceThrows) {
  const char* json = R"({"action_maps": [{"name": "Player", "actions": [
      {"name": "X", "kind": "button", "bindings": [{"device": "toaster", "control": "w"}]}
  ]}]})";
  EXPECT_THROW(genie::parse_action_maps_json(json), std::runtime_error);
}

TEST_F(InputConfigTest, UnknownControlForDeviceThrows) {
  const char* json = R"({"action_maps": [{"name": "Player", "actions": [
      {"name": "X", "kind": "button", "bindings": [{"device": "keyboard", "control": "not_a_key"}]}
  ]}]})";
  EXPECT_THROW(genie::parse_action_maps_json(json), std::runtime_error);
}

TEST_F(InputConfigTest, MissingControlFieldThrows) {
  const char* json = R"({"action_maps": [{"name": "Player", "actions": [
      {"name": "X", "kind": "button", "bindings": [{"device": "keyboard"}]}
  ]}]})";
  EXPECT_THROW(genie::parse_action_maps_json(json), std::runtime_error);
}

TEST_F(InputConfigTest, UnknownAxisRoleThrows) {
  const char* json = R"({"action_maps": [{"name": "Player", "actions": [
      {"name": "X", "kind": "axis1d", "bindings": [
          {"device": "keyboard", "control": "w", "axis_role": "sideways"}]}
  ]}]})";
  EXPECT_THROW(genie::parse_action_maps_json(json), std::runtime_error);
}

TEST_F(InputConfigTest, InvalidJsonThrows) {
  EXPECT_THROW(genie::parse_action_maps_json("{ this is not json"), std::runtime_error);
}
