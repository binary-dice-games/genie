// MIT License © 2026 Binary Dice Games
// Sketch commands: one undo step per edit, byte-exact restore, locked layers
// and layer create/rename/remove (spec/32_sketch_layer).
#include <gtest/gtest.h>
#include <set>

#include "src/editor/editor_command.hpp"
#include "src/editor/editor_manager.hpp"
#include "src/editor/layer_commands.hpp"
#include "src/editor/sketch_commands.hpp"
#include "src/scene/scene.hpp"
#include "src/scene/sketch_layer.hpp"
#include "src/server/genie_context.hpp"
#include "src/server/scene_manager.hpp"
#include "src/server/tests/genie_server_test_fixture.hpp"

using namespace bdg::bison;

namespace genie = bdg::genie;
namespace test = bdg::genie::test;

namespace {

struct SketchCommandsTest : public test::GenieSessionTest {
  void SetUp() override {
    test::GenieSessionTest::SetUp();
    auto s = dynamic::instantiate<genie::scene>("genie"_key, "Scene"_key);
    genie::create_sketch_layer(*s, "Map design");
    s->save("scene.bin", ctx_->resource_dir);
    ctx_->scene_manager->load("scene.bin", "Demo"_key);
  }

  genie::editor_manager& em() { return *ctx_->editor_manager; }
  genie::scene_ptr scene() { return ctx_->scene_manager->find("Demo"_key); }
  genie::sketch_layer* sketch() { return genie::find_sketch_layer(*scene(), "Map design"); }
  bdg::bison::key_t key() { return *genie::sketch_layer_key(*scene(), sketch()); }

  /// Adds a rectangle through a command (the way a tool would).
  int32_t draw_rectangle(float w) {
    auto e = dynamic::instantiate<genie::sketch_element>("genie"_key, "SketchElement"_key);
    e->set_kind(genie::sketch_kind::Rectangle);
    e->set_size({w, 10});
    (*e)["id"_key] = int32_t{sketch()->get_as<int32_t>("next_id"_key, 1)};
    (*sketch())["next_id"_key] = (*e)["id"_key].as<int32_t>() + 1;
    int32_t id = e->id();
    std::vector<genie::sketch_edit_command::change> ch(1);
    ch[0].id = id;
    ch[0].after = e;
    em().execute(*ctx_, std::make_unique<genie::sketch_edit_command>("Demo"_key, key(), std::move(ch),
                                                                      "Sketch: draw rectangle"));
    return id;
  }
};

} // namespace

TEST_F(SketchCommandsTest, OneGestureIsOneUndoStepWithALabel) {
  int32_t id = draw_rectangle(40);
  ASSERT_NE(sketch()->find_element(id), nullptr);
  EXPECT_EQ(em().undo_description(), "Sketch: draw rectangle");
  EXPECT_EQ(em().undo_depth(), 1u);
  ASSERT_TRUE(em().undo(*ctx_));
  EXPECT_EQ(sketch()->find_element(id), nullptr);
  ASSERT_TRUE(em().redo(*ctx_));
  ASSERT_NE(sketch()->find_element(id), nullptr);
  EXPECT_FLOAT_EQ(sketch()->find_element(id)->size().x, 40.0f);
}

TEST_F(SketchCommandsTest, ModifyRestoresTheExactPreviousElement) {
  int32_t id = draw_rectangle(40);
  auto before = genie::snapshot_sketch_element(sketch()->find_element(id));
  auto after = genie::snapshot_sketch_element(sketch()->find_element(id));
  auto* a = after.get();
  a->set_size({99, 10});
  a->set_stroke_color({1, 0, 0, 1});
  (*a)["name"_key] = std::string{"Wall"};
  std::vector<genie::sketch_edit_command::change> ch(1);
  ch[0] = {id, before, after};
  em().execute(*ctx_, std::make_unique<genie::sketch_edit_command>("Demo"_key, key(), std::move(ch),
                                                                    "Sketch: edit"));
  EXPECT_EQ(sketch()->find_element(id)->name(), "Wall");
  EXPECT_FLOAT_EQ(sketch()->find_element(id)->stroke_color().r, 1.0f);
  ASSERT_TRUE(em().undo(*ctx_));
  EXPECT_EQ(sketch()->find_element(id)->name(), "");
  EXPECT_FLOAT_EQ(sketch()->find_element(id)->size().x, 40.0f);
  EXPECT_NE(sketch()->find_element(id)->stroke_color().r, 1.0f);
}

TEST_F(SketchCommandsTest, RemoveAndUndoBringsTheElementBack) {
  int32_t id = draw_rectangle(40);
  std::vector<genie::sketch_edit_command::change> ch(1);
  ch[0].id = id;
  ch[0].before = genie::snapshot_sketch_element(sketch()->find_element(id));
  em().execute(*ctx_, std::make_unique<genie::sketch_edit_command>("Demo"_key, key(), std::move(ch),
                                                                    "Sketch: erase 1 element"));
  EXPECT_EQ(sketch()->find_element(id), nullptr);
  ASSERT_TRUE(em().undo(*ctx_));
  ASSERT_NE(sketch()->find_element(id), nullptr);
  EXPECT_FLOAT_EQ(sketch()->find_element(id)->size().x, 40.0f);
}

TEST_F(SketchCommandsTest, SketchCommandsAreMarkedAndGroupsInheritTheMark) {
  genie::sketch_edit_command cmd("Demo"_key, key(), {}, "x");
  EXPECT_TRUE(cmd.is_sketch());
  EXPECT_EQ(cmd.kind(), genie::history_kind::sketch);
  genie::group_command grp("AI: batch");
  EXPECT_FALSE(grp.is_sketch());
  grp.add(std::make_unique<genie::sketch_edit_command>("Demo"_key, key(),
                                                        std::vector<genie::sketch_edit_command::change>{}, "y"));
  EXPECT_TRUE(grp.is_sketch());
  EXPECT_STREQ(genie::history_kind_name(genie::history_kind::sketch), "sketch");
}

TEST_F(SketchCommandsTest, LockedSketchRefusesEdits) {
  (*sketch())["locked"_key] = true;
  size_t depth = em().undo_depth();
  draw_rectangle(40);
  EXPECT_EQ(em().undo_depth(), depth); // refused: never entered the stack
  EXPECT_EQ(sketch()->element_count(), 0u);
}

// A renamed layer keeps its key; a new one with the old name must not replace it.
TEST_F(SketchCommandsTest, ANewLayerWithTheOldNameOfARenamedOneLeavesItAlone) {
  auto names = [&] {
    std::set<std::string> out;
    scene()->for_each_layer_ordered([&](bdg::bison::key_t k, genie::layer& l) { out.insert(genie::layer_display_name(l, k)); });
    return out;
  };
  const std::set<std::string> before = names();
  auto game = std::make_unique<genie::create_layer_command>("Demo"_key, "One");
  auto* game_raw = game.get();
  em().execute(*ctx_, std::move(game));
  em().execute(*ctx_, std::make_unique<genie::rename_layer_command>("Demo"_key, game_raw->layer_key(), "Renamed"));
  em().execute(*ctx_, std::make_unique<genie::create_sketch_layer_command>("Demo"_key, "Two"));
  em().execute(*ctx_, std::make_unique<genie::rename_layer_command>("Demo"_key,
      *genie::sketch_layer_key(*scene(), genie::find_sketch_layer(*scene(), "Two")), "Redrawn"));

  // The names the other way round: every kind of layer against every other.
  em().execute(*ctx_, std::make_unique<genie::create_layer_command>("Demo"_key, "One"));
  em().execute(*ctx_, std::make_unique<genie::create_layer_command>("Demo"_key, "Two"));
  std::set<std::string> want = before;
  want.insert({"Renamed", "Redrawn", "One", "Two"});
  EXPECT_EQ(names(), want);
  ASSERT_TRUE(em().undo(*ctx_)); // "Two"
  em().execute(*ctx_, std::make_unique<genie::create_sketch_layer_command>("Demo"_key, "Two"));
  EXPECT_EQ(names(), want);
  EXPECT_NE(genie::find_sketch_layer(*scene(), "Two"), nullptr);

  while (em().undo(*ctx_)) {
  }
  EXPECT_EQ(names(), before);
}

TEST_F(SketchCommandsTest, CreateRenameRemoveLayerUndoRedo) {
  em().execute(*ctx_, std::make_unique<genie::create_sketch_layer_command>("Demo"_key, "Art notes"));
  ASSERT_NE(genie::find_sketch_layer(*scene(), "Art notes"), nullptr);
  EXPECT_EQ(genie::sketch_layers(*scene()).size(), 2u);

  auto key_of = [&](const char* name) { return *genie::sketch_layer_key(*scene(), genie::find_sketch_layer(*scene(), name)); };
  em().execute(*ctx_, std::make_unique<genie::rename_layer_command>("Demo"_key, key_of("Art notes"), "Concepts"));
  EXPECT_EQ(genie::find_sketch_layer(*scene(), "Art notes"), nullptr);
  ASSERT_NE(genie::find_sketch_layer(*scene(), "Concepts"), nullptr);

  // A taken name is refused, leaving the sketch where it was.
  em().execute(*ctx_, std::make_unique<genie::rename_layer_command>("Demo"_key, key_of("Concepts"), "map DESIGN"));
  EXPECT_NE(genie::find_sketch_layer(*scene(), "Concepts"), nullptr);

  ASSERT_TRUE(em().undo(*ctx_)); // (no-op rename)
  ASSERT_TRUE(em().undo(*ctx_)); // rename
  EXPECT_NE(genie::find_sketch_layer(*scene(), "Art notes"), nullptr);
  ASSERT_TRUE(em().undo(*ctx_)); // create
  EXPECT_EQ(genie::find_sketch_layer(*scene(), "Art notes"), nullptr);
  ASSERT_TRUE(em().redo(*ctx_));
  EXPECT_NE(genie::find_sketch_layer(*scene(), "Art notes"), nullptr);

  draw_rectangle(10);
  em().execute(*ctx_, std::make_unique<genie::remove_layer_command>("Demo"_key, *genie::sketch_layer_key(*scene(), sketch())));
  EXPECT_EQ(genie::find_sketch_layer(*scene(), "Map design"), nullptr);
  ASSERT_TRUE(em().undo(*ctx_));
  auto* back = genie::find_sketch_layer(*scene(), "Map design");
  ASSERT_NE(back, nullptr);
  EXPECT_EQ(back->element_count(), 1u);
}

TEST_F(SketchCommandsTest, RemovingTheActiveSketchPicksAnother) {
  em().execute(*ctx_, std::make_unique<genie::create_sketch_layer_command>("Demo"_key, "Art notes"));
  (*scene())["active_sketch"_key] = std::string{"Art notes"};
  em().execute(*ctx_, std::make_unique<genie::remove_layer_command>("Demo"_key, *genie::sketch_layer_key(*scene(), genie::find_sketch_layer(*scene(), "Art notes"))));
  EXPECT_EQ(scene()->get_as<std::string>("active_sketch"_key, std::string{}), "Map design");
  ASSERT_TRUE(em().undo(*ctx_));
  EXPECT_EQ(scene()->get_as<std::string>("active_sketch"_key, std::string{}), "Art notes");
}
