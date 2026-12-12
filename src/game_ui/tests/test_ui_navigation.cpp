// MIT License © 2026 Binary Dice Games
//
// Game UI navigation helpers: neighbour picking, direction repeat and the
// built-in UI action map (spec/44_game_ui/DESIGN.md section 5.6).
#include <gtest/gtest.h>

#include "src/baked/baked_input_map.hpp"
#include "src/events/event_manager.hpp"
#include "src/game_ui/ui_navigation.hpp"
#include "src/input/input_config.hpp"
#include "src/input/input_manager.hpp"
#include "src/server/genie_registry.hpp"

#include <filesystem>
#include <vector>

using namespace bdg::genie;
using namespace bdg::bison;

namespace {

/// A 3 x 3 grid, ids 1..9 row by row, 100 units apart (y down).
std::vector<ui_nav_candidate> grid() {
  std::vector<ui_nav_candidate> out;
  for (int row = 0; row < 3; ++row)
    for (int col = 0; col < 3; ++col)
      out.push_back({static_cast<std::uint32_t>(1 + row * 3 + col), vec2{col * 100.0f, row * 100.0f}});
  return out;
}

} // namespace

// ── Neighbour picking ───────────────────────────────────────────────────────

TEST(UiNavigation, GridPicksTheAdjacentCell) {
  const auto cells = grid();
  const vec2 centre{100.0f, 100.0f}; // id 5
  EXPECT_EQ(ui_pick_neighbour(centre, ui_nav_dir::up, cells, 5), 2U);
  EXPECT_EQ(ui_pick_neighbour(centre, ui_nav_dir::down, cells, 5), 8U);
  EXPECT_EQ(ui_pick_neighbour(centre, ui_nav_dir::left, cells, 5), 4U);
  EXPECT_EQ(ui_pick_neighbour(centre, ui_nav_dir::right, cells, 5), 6U);
  EXPECT_EQ(ui_pick_neighbour({0.0f, 0.0f}, ui_nav_dir::left, cells, 1), std::nullopt) << "edge: nothing";
  EXPECT_EQ(ui_pick_neighbour({0.0f, 0.0f}, ui_nav_dir::up, cells, 1), std::nullopt);
}

TEST(UiNavigation, StaggeredLayoutPrefersTheStraighterNeighbour) {
  // From (0, 0) going right: B is closer but 45+ degrees off (outside the
  // cone); C is far but straight; D is near-straight and closer than C.
  const std::vector<ui_nav_candidate> items{
      {2, {40.0f, 50.0f}},  // B: outside the cone
      {3, {300.0f, 0.0f}},  // C
      {4, {150.0f, 40.0f}}, // D: 150 + ~5 + 2 * 40 = ~235 < 300
  };
  EXPECT_EQ(ui_pick_neighbour({0.0f, 0.0f}, ui_nav_dir::right, items), 4U);
  // Down from (0, 0): only B is within the cone of "down" (50 > 40).
  EXPECT_EQ(ui_pick_neighbour({0.0f, 0.0f}, ui_nav_dir::down, items), 2U);
}

TEST(UiNavigation, DirectionNeedsHalfDeflectionAndPicksTheDominantAxis) {
  EXPECT_EQ(ui_nav_direction({0.3f, 0.2f}), std::nullopt);
  EXPECT_EQ(ui_nav_direction({0.8f, 0.6f}), ui_nav_dir::right);
  EXPECT_EQ(ui_nav_direction({0.2f, -0.9f}), ui_nav_dir::up);
  EXPECT_EQ(ui_nav_direction({-1.0f, 0.0f}), ui_nav_dir::left);
}

TEST(UiNavigation, HeldDirectionRepeatsAfterTheDelayThenAtTheRate) {
  ui_nav_repeater r;
  EXPECT_EQ(r.update(ui_nav_dir::right, 0.0f), ui_nav_dir::right) << "the press steps at once";
  EXPECT_EQ(r.update(ui_nav_dir::right, 0.3f), std::nullopt);
  EXPECT_EQ(r.update(ui_nav_dir::right, 0.11f), ui_nav_dir::right) << "0.41 s: first repeat";
  EXPECT_EQ(r.update(ui_nav_dir::right, 0.05f), std::nullopt);
  EXPECT_EQ(r.update(ui_nav_dir::right, 0.06f), ui_nav_dir::right) << "then every 0.1 s";
  EXPECT_EQ(r.update(ui_nav_dir::down, 0.0f), ui_nav_dir::down) << "a new direction steps at once";
  EXPECT_EQ(r.update(std::nullopt, 0.0f), std::nullopt);
  EXPECT_EQ(r.update(ui_nav_dir::down, 0.0f), ui_nav_dir::down) << "released and pressed again";
}

// ── The built-in UI action map ──────────────────────────────────────────────

class UiActionMapTest : public ::testing::Test {
 protected:
  void SetUp() override {
    register_engine_classes();
    events = event_manager::instantiate();
    input = input_manager::instantiate(events, std::filesystem::temp_directory_path());
  }

  std::shared_ptr<event_manager> events;
  input_manager_ptr input;
};

TEST_F(UiActionMapTest, BuiltInMapNavigatesSubmitsAndCancels) {
  install_builtin_ui_action_map(*input);
  EXPECT_TRUE(input->is_action_map_enabled("UI"));
  input->debug_set_key_down(bdg::bison::key_t{"down"}, true);
  input->debug_set_key_down(bdg::bison::key_t{"enter"}, true);
  input->debug_tick();
  ui_nav_input nav = read_ui_nav_input(*input);
  EXPECT_GT(nav.navigate.y, 0.5f) << "down arrow navigates down (y down)";
  EXPECT_TRUE(nav.submit);
  EXPECT_FALSE(nav.cancel);
  input->debug_set_key_down(bdg::bison::key_t{"down"}, false);
  input->debug_set_key_down(bdg::bison::key_t{"enter"}, false);
  input->debug_set_key_down(bdg::bison::key_t{"escape"}, true);
  input->debug_set_key_down(bdg::bison::key_t{"tab"}, true);
  input->debug_tick();
  nav = read_ui_nav_input(*input);
  EXPECT_EQ(nav.navigate.y, 0.0f);
  EXPECT_TRUE(nav.cancel);
  EXPECT_TRUE(nav.focus_next);
}

TEST_F(UiActionMapTest, ProjectUiMapReplacesTheBuiltInOne) {
  install_builtin_ui_action_map(*input);
  // A project map named "UI" (loaded after the session started): only K
  // navigates down.
  baked::input_map_record project;
  project.name = "UI";
  baked::input_action_record navigate;
  navigate.name = "ui_navigate";
  navigate.kind = "axis2d";
  navigate.bindings = {baked::input_binding_record{"keyboard", "k", "positive_y", 1.0f}};
  project.actions.push_back(navigate);
  input->add_action_map(build_action_map(project));
  EXPECT_TRUE(input->is_action_map_enabled("UI")) << "the replacement keeps the map enabled";

  input->debug_set_key_down(bdg::bison::key_t{"down"}, true);
  input->debug_tick();
  EXPECT_EQ(read_ui_nav_input(*input).navigate.y, 0.0f) << "the built-in binding is gone";
  input->debug_set_key_down(bdg::bison::key_t{"down"}, false);
  input->debug_set_key_down(bdg::bison::key_t{"k"}, true);
  input->debug_tick();
  EXPECT_GT(read_ui_nav_input(*input).navigate.y, 0.5f);
}
