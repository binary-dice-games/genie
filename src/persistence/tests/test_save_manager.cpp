// MIT License © 2026 Binary Dice Games
/// @file test_save_manager.cpp
/// @brief Saving and loading game progress, the global tree and the stash
///        (spec/43_persistence/DESIGN.md section 12).
#include <gtest/gtest.h>

#include "src/audio/audio_manager.hpp"
#include "src/config/config.hpp"
#include "src/events/event_manager.hpp"
#include "src/loading/scene_loader.hpp"
#include "src/persistence/save_directory.hpp"
#include "src/persistence/save_file.hpp"
#include "src/persistence/save_manager.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/object.hpp"
#include "src/scene/path_follower_component.hpp"
#include "src/scene/path_mover.hpp"
#include "src/scene/pose_component.hpp"
#include "src/scene/script_component.hpp"
#include "src/scripting/script_manager.hpp"
#include "src/server/genie_context.hpp"
#include "src/server/project.hpp"
#include "src/server/scene_manager.hpp"
#include "src/server/tests/genie_server_test_fixture.hpp"

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>
#include <vector>

using namespace bdg::bison;
namespace genie = bdg::genie;
namespace test = bdg::genie::test;
namespace fs = std::filesystem;
using bkey = bdg::bison::key_t;

namespace {

/// @brief Set @p name to @p value, or unset it when @p value is null.
void set_env(const char* name, const char* value) {
#ifdef _WIN32
  _putenv_s(name, value ? value : ""); // an empty value removes it
#else
  if (value)
    setenv(name, value, 1);
  else
    unsetenv(name);
#endif
}

constexpr float kDt = 1.0f / 60.0f;

// ── save files ───────────────────────────────────────────────────────────────

class SaveFileTest : public ::testing::Test {
 protected:
  void SetUp() override {
    dir_ = fs::temp_directory_path() /
        ("genie_save_file_" +
         std::to_string(::testing::UnitTest::GetInstance()->random_seed()) +
         "_" + ::testing::UnitTest::GetInstance()->current_test_info()->name());
    fs::remove_all(dir_);
    fs::create_directories(dir_);
    info_ = dynamic_ptr{bkey{0U}, {}};
    (*info_)["created"_key] = std::string{"2026-01-01T00:00:00Z"};
    body_ = dynamic_ptr{bkey{0U}, {}};
    (*body_)["value"_key] = int32_t{42};
  }
  void TearDown() override {
    fs::remove_all(dir_);
  }

  std::string read_bytes(const fs::path& file) {
    std::ifstream in(file, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), {}};
  }
  void write_bytes(const fs::path& file, const std::string& bytes) {
    std::ofstream out(file, std::ios::binary | std::ios::trunc);
    out << bytes;
  }

  fs::path dir_;
  dynamic_ptr info_;
  dynamic_ptr body_;
};

TEST_F(SaveFileTest, SlotNames) {
  EXPECT_TRUE(genie::valid_slot_name("slot_1-A"));
  EXPECT_FALSE(genie::valid_slot_name(""));
  EXPECT_FALSE(genie::valid_slot_name("../x"));
  EXPECT_FALSE(genie::valid_slot_name("a b"));
  EXPECT_FALSE(genie::valid_slot_name(std::string(65, 'a')));
  EXPECT_THROW(genie::slot_file(dir_, "a/b"), std::runtime_error);
  EXPECT_EQ(genie::slot_file(dir_, "one"), dir_ / "one.save");
}

TEST_F(SaveFileTest, RoundTripAndInfoOnly) {
  const auto file = dir_ / "a.save";
  const auto bytes = genie::write_save_file(file, *info_, *body_, true);
  EXPECT_EQ(bytes, fs::file_size(file));
  auto all = genie::read_save_file(file, false, 1u << 20);
  ASSERT_TRUE(all.body);
  EXPECT_EQ(all.body->get_as<int32_t>("value"_key, 0), 42);
  EXPECT_EQ(
      all.info->get_as<std::string>("created"_key), "2026-01-01T00:00:00Z");
  auto info = genie::read_save_file(file, true, 1u << 20);
  EXPECT_FALSE(info.body);
  EXPECT_EQ(
      info.info->get_as<std::string>("created"_key), "2026-01-01T00:00:00Z");
}

TEST_F(SaveFileTest, RewriteKeepsABackupOfThePreviousSave) {
  const auto file = dir_ / "a.save";
  genie::write_save_file(file, *info_, *body_, true);
  (*body_)["value"_key] = int32_t{7};
  genie::write_save_file(file, *info_, *body_, true);
  auto bak = file;
  bak += ".bak";
  ASSERT_TRUE(fs::exists(bak));
  EXPECT_EQ(
      genie::read_save_file(bak, false, 1u << 20)
          .body->get_as<int32_t>("value"_key, 0),
      42);
  EXPECT_EQ(
      genie::read_save_file(file, false, 1u << 20)
          .body->get_as<int32_t>("value"_key, 0),
      7);
  EXPECT_FALSE(fs::exists(dir_ / "a.save.tmp"));
}

// A crash after the temporary file was written but before the rename
// leaves the slot itself untouched; the next write replaces the leftover.
TEST_F(SaveFileTest, AnInterruptedWriteKeepsTheOldSlot) {
  const auto file = dir_ / "a.save";
  genie::write_save_file(file, *info_, *body_, false);
  write_bytes(dir_ / "a.save.tmp", "half a save");
  EXPECT_EQ(
      genie::read_save_file(file, false, 1u << 20)
          .body->get_as<int32_t>("value"_key, 0),
      42);
  (*body_)["value"_key] = int32_t{9};
  genie::write_save_file(file, *info_, *body_, false);
  EXPECT_EQ(
      genie::read_save_file(file, false, 1u << 20)
          .body->get_as<int32_t>("value"_key, 0),
      9);
  EXPECT_FALSE(fs::exists(dir_ / "a.save.tmp"));
}

TEST_F(SaveFileTest, DamagedFilesAreRejected) {
  const auto file = dir_ / "a.save";
  genie::write_save_file(file, *info_, *body_, false);
  const std::string good = read_bytes(file);

  write_bytes(file, good.substr(0, good.size() - 3)); // truncated
  EXPECT_THROW(
      genie::read_save_file(file, false, 1u << 20), std::runtime_error);

  std::string bad_magic = good;
  bad_magic[0] = 'X';
  write_bytes(file, bad_magic);
  EXPECT_THROW(
      genie::read_save_file(file, false, 1u << 20), std::runtime_error);

  std::string newer = good;
  newer[4] = static_cast<char>(genie::kSaveFormat + 1);
  write_bytes(file, newer);
  EXPECT_THROW(
      genie::read_save_file(file, false, 1u << 20), std::runtime_error);

  std::string flipped = good;
  flipped[flipped.size() - 1] = static_cast<char>(flipped.back() ^ 0x5A);
  write_bytes(file, flipped);
  EXPECT_THROW(
      genie::read_save_file(file, false, 1u << 20), std::runtime_error);

  write_bytes(file, good);
  EXPECT_THROW(
      genie::read_save_file(file, false, 8), std::runtime_error); // oversize
  EXPECT_NO_THROW(genie::read_save_file(file, false, 1u << 20));
  EXPECT_THROW(
      genie::read_save_file(dir_ / "missing.save", false, 1u << 20),
      std::runtime_error);
}

TEST(SaveFileCrc, MatchesTheStandardCheckValue) {
  const char text[] = "123456789";
  EXPECT_EQ(genie::crc32(text, 9), 0xCBF43926u);
}

// ── save directories ─────────────────────────────────────────────────────────

TEST_F(SaveFileTest, SaveDirectoryDependsOnHowTheGameRuns) {
  genie::project proj;
  proj.root = dir_ / "proj";
  proj.name = "Cave Game";
  proj.organization = "Studio";
  EXPECT_EQ(
      genie::save_directory_for(nullptr, false, dir_),
      dir_ / "genie" / "saves");
  EXPECT_EQ(
      genie::save_directory_for(&proj, true, dir_),
      proj.root / ".genie" / "saves");
  // A game run: the per-user data directory (XDG_DATA_HOME on Linux).
  const char* old = std::getenv("XDG_DATA_HOME");
  const std::string saved = old ? old : "";
  set_env("XDG_DATA_HOME", (dir_ / "xdg").string().c_str());
  const auto game = genie::save_directory_for(&proj, false, dir_);
  set_env("XDG_DATA_HOME", old ? saved.c_str() : nullptr);
  EXPECT_EQ(game.filename(), "saves");
  EXPECT_NE(game.string().find("Cave Game"), std::string::npos) << game;
  EXPECT_NE(game.string().find((dir_ / "xdg").string()), std::string::npos)
      << game;

  // persistence.dir wins over all of them.
  dynamic_ptr layer{bkey{0U}, {}};
  dynamic_ptr persistence{bkey{0U}, {}};
  (*persistence)["dir"_key] = (dir_ / "custom").string();
  (*layer)["persistence"_key] = persistence;
  genie::config::load_layers({layer});
  EXPECT_EQ(genie::save_directory_for(&proj, true, dir_), dir_ / "custom");
  genie::config::load_layers({});
}

TEST_F(SaveFileTest, ProjectGitignoreGetsOneGenieEntry) {
  {
    std::ofstream out(dir_ / ".gitignore", std::ios::binary);
    out << "build/";
  }
  genie::ignore_project_local_dir(dir_);
  genie::ignore_project_local_dir(dir_);
  EXPECT_EQ(read_bytes(dir_ / ".gitignore"), "build/\n.genie/\n");
}

// ── save_manager ─────────────────────────────────────────────────────────────

class SaveManagerTest : public test::GenieSessionTest {
 protected:
  void SetUp() override {
    test::GenieSessionTest::SetUp();
    ASSERT_NE(ctx_, nullptr);
    res_ = ctx_->resource_dir;
    for (bkey channel : genie::save_channels())
      ctx_->event_manager->subscribe(channel, [this](const genie::event& e) {
        seen_.push_back(e.channel);
        if (e.params)
          errors_.push_back(
              e.params->get_as<std::string>("error"_key, std::string{}));
      });
    level_ = ctx_->scene_manager->create(bkey{"level"});
    register_key_name(hash("level"), "level");
    layer_ = add_layer(*level_, "Main");
    group_ = add(layer_, nullptr, "Dynamic", 0, 0);
    add(layer_, group_.get(), "Chest", 10, 0);
    add(layer_, group_.get(), "Door", 20, 0);
    static_ = add(layer_, nullptr, "Static", 5, 5);
    frame();
  }

  genie::layer* add_layer(genie::scene& sc, const std::string& name) {
    auto lyr = dynamic::create_instance("genie"_key, "Layer"_key);
    register_key_name(hash(name.c_str()), name);
    sc.add_layer(bkey{name}, lyr);
    return dynamic_cast<genie::layer*>(lyr.get());
  }

  std::shared_ptr<genie::object> add(
      genie::layer* lyr,
      genie::object* parent,
      const std::string& name,
      float x,
      float y,
      const std::string& script = {}) {
    auto obj = genie::object::create(name);
    auto pose = dynamic::instantiate<genie::pose_component>(
        "genie"_key, "PoseComponent"_key);
    pose->set_position(x, y);
    obj->set_component(
        "PoseComponent"_key,
        dynamic_ptr{std::static_pointer_cast<dynamic>(pose)});
    if (!script.empty()) {
      auto sc = dynamic::instantiate<genie::script_component>(
          "genie"_key, "ScriptComponent"_key);
      sc->add_slot(script);
      obj->set_component(
          "ScriptComponent"_key,
          dynamic_ptr{std::static_pointer_cast<dynamic>(sc)});
    }
    register_key_name(hash(name.c_str()), name);
    dynamic_ptr as_dyn{std::static_pointer_cast<dynamic>(obj)};
    if (parent) {
      parent->add_child(bkey{name}, as_dyn);
      lyr->link_objects();
    } else {
      lyr->add_object(bkey{name}, as_dyn);
    }
    if (auto sc = scene_of(lyr))
      sc->reindex_objects();
    return obj;
  }

  genie::scene* scene_of(genie::layer* lyr) {
    genie::scene* found = nullptr;
    auto check = [&](genie::scene& sc) {
      sc.for_each_layer_ordered([&](bkey, genie::layer& l) {
        if (&l == lyr)
          found = &sc;
      });
    };
    ctx_->scene_manager->for_each_scene(
        [&](bkey, genie::scene& sc) { check(sc); });
    if (auto g = ctx_->scene_manager->global_scene())
      check(*g);
    return found;
  }

  void write(const std::string& rel, const std::string& text) {
    auto full = res_ / rel;
    fs::create_directories(full.parent_path());
    std::ofstream out(full, std::ios::binary | std::ios::trunc);
    out << text;
  }

  /// One frame, in update_session()'s order.
  bool frame() {
    bool busy = ctx_->scene_loader->pump(nullptr, 4.0f);
    busy = ctx_->save_manager->pump(true) || busy;
    ctx_->begin_scene_frame();
    ctx_->script_manager->debug_step(kDt);
    return busy;
  }

  genie::save_status finish(uint32_t id) {
    for (int i = 0; i < 5000; ++i) {
      frame();
      auto st = ctx_->save_manager->status(id);
      if (st.state == genie::save_state::done ||
          st.state == genie::save_state::failed ||
          st.state == genie::save_state::cancelled)
        return st;
      std::this_thread::sleep_for(std::chrono::milliseconds{1});
    }
    return ctx_->save_manager->status(id);
  }

  genie::save_status save(
      const std::string& slot,
      std::vector<std::uint32_t> objects,
      bool globals = true,
      bool whole_scene = false) {
    genie::save_request r;
    r.slot = slot;
    r.objects = std::move(objects);
    r.globals = globals;
    r.scene = whole_scene;
    return finish(ctx_->save_manager->save(r));
  }

  genie::save_status load(const std::string& slot, bool reload = false) {
    genie::load_request r;
    r.slot = slot;
    r.reload_scene = reload;
    return finish(ctx_->save_manager->load(r));
  }

  genie::scene_ptr level() {
    return ctx_->scene_manager->find(bkey{"level"});
  }

  genie::object* find(const genie::scene_ptr& sc, const std::string& name) {
    genie::object* found = nullptr;
    sc->for_each_layer_ordered([&](bkey, genie::layer& l) {
      l.for_each_descendant([&](genie::object& o) {
        if (!found && o.get_as<std::string>("name"_key) == name)
          found = &o;
      });
    });
    return found;
  }

  static float x_of(genie::object& o) {
    auto* pose = dynamic_cast<genie::pose_component*>(
        o.find_component("PoseComponent"_key));
    return pose ? (*pose)["position"_key].as<std::vector<float>>()[0] : -1.0f;
  }
  static void set_x(genie::object& o, float x) {
    auto* pose = dynamic_cast<genie::pose_component*>(
        o.find_component("PoseComponent"_key));
    pose->set_position(x, 0.0f);
  }

  void destroy(genie::object& o) {
    auto ud = std::dynamic_pointer_cast<genie::object_parent>(o.getUserdata());
    genie::layer* lyr = ud->owning_layer;
    lyr->remove_subtree(o);
    dynamic& owner = ud->parent ? static_cast<dynamic&>(*ud->parent)
                                : static_cast<dynamic&>(*lyr);
    const bkey coll = ud->parent ? "children"_key : "objects"_key;
    bkey found{0U};
    owner.findField<dynamic_ptr>(coll)->get()->forEach(
        [&](bkey k, const field& f) {
          if (f.is<dynamic_ptr>() && f.as<dynamic_ptr>().get() == &o)
            found = k;
        });
    genie::remove_collection_entry(owner, coll, found);
  }

  std::uint32_t id_of(const std::shared_ptr<genie::object>& o) {
    return o->id().id;
  }

  fs::path res_;
  genie::scene_ptr level_;
  genie::layer* layer_ = nullptr;
  std::shared_ptr<genie::object> group_;
  std::shared_ptr<genie::object> static_;
  std::vector<bkey> seen_;
  std::vector<std::string> errors_;
};

TEST_F(
    SaveManagerTest,
    SubtreeRestoreBringsBackDestroyedAndRemovesSpawnedChildren) {
  auto st = save("slot1", {id_of(group_)}, false);
  ASSERT_EQ(st.state, genie::save_state::done) << st.error;
  EXPECT_TRUE(fs::exists(ctx_->save_manager->directory() / "slot1.save"));

  // Play on: the chest is looted (destroyed), a pickup spawns, the door moves,
  // and an object outside the saved subtree moves too.
  destroy(*find(level(), "Chest"));
  add(layer_, group_.get(), "Pickup", 30, 0);
  set_x(*find(level(), "Door"), 99.0f);
  set_x(*static_, 77.0f);
  level()->reindex_objects();
  ASSERT_EQ(find(level(), "Chest"), nullptr);

  st = load("slot1");
  ASSERT_EQ(st.state, genie::save_state::done) << st.error;
  ASSERT_NE(find(level(), "Chest"), nullptr);
  EXPECT_EQ(find(level(), "Pickup"), nullptr);
  EXPECT_FLOAT_EQ(x_of(*find(level(), "Door")), 20.0f);
  EXPECT_FLOAT_EQ(
      x_of(*find(level(), "Static")), 77.0f); // not saved: untouched
  // Ids are kept and the restored tree is linked and indexed.
  genie::object* restored = find(level(), "Dynamic");
  ASSERT_NE(restored, nullptr);
  EXPECT_EQ(restored->id().id, id_of(group_));
  EXPECT_EQ(level()->find_object(restored->id()), restored);
  auto ud = std::dynamic_pointer_cast<genie::object_parent>(
      find(level(), "Chest")->getUserdata());
  ASSERT_TRUE(ud);
  EXPECT_EQ(ud->parent, restored);
  EXPECT_EQ(ud->owning_layer, layer_);
}

TEST_F(SaveManagerTest, AFollowerGoesOnWhereItWas) {
  auto path = dynamic::instantiate<genie::path_follower_component>("genie"_key, "PathFollowerComponent"_key);
  (*path)["speed"_key] = 10.0f; // 64 units there, then back
  find(level(), "Chest")
      ->set_component("PathFollowerComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(path)});
  level()->reindex_objects();
  ctx_->path_mover->debug_step(*level(), 7.4f);
  EXPECT_NEAR(x_of(*find(level(), "Chest")), 64.0f, 1e-2f);
  ASSERT_EQ(save("way", {id_of(group_)}, false).state, genie::save_state::done);
  ctx_->path_mover->debug_step(*level(), 1.0f);
  ASSERT_EQ(load("way").state, genie::save_state::done);
  ctx_->path_mover->debug_step(*level(), 1.0f);
  EXPECT_NEAR(x_of(*find(level(), "Chest")), 54.0f, 1e-2f); // anchored at 10, on its way back
}

TEST_F(SaveManagerTest, CaptureHappensAtTheNextFrameBoundary) {
  genie::save_request r;
  r.slot = "edge";
  r.objects = {id_of(group_)};
  r.globals = false;
  const uint32_t id = ctx_->save_manager->save(r);
  // Edited after save() returned but before the frame boundary: included.
  set_x(*find(level(), "Door"), 50.0f);
  EXPECT_EQ(ctx_->save_manager->status(id).state, genie::save_state::queued);
  frame(); // captured here
  set_x(*find(level(), "Door"), 60.0f); // after the capture: not included
  ASSERT_EQ(finish(id).state, genie::save_state::done);
  ASSERT_EQ(load("edge").state, genie::save_state::done);
  EXPECT_FLOAT_EQ(x_of(*find(level(), "Door")), 50.0f);
}

TEST_F(SaveManagerTest, SaveEventsAndBadRequests) {
  ASSERT_EQ(save("ok", {id_of(group_)}).state, genie::save_state::done);
  ASSERT_FALSE(seen_.empty());
  EXPECT_EQ(seen_.back(), "game_save_finished"_key);
  EXPECT_THROW(
      ctx_->save_manager->save({"bad slot!", {}, false, true, nullptr}),
      std::runtime_error);
  EXPECT_THROW(
      ctx_->save_manager->save({"x", {}, false, false, nullptr}),
      std::runtime_error);
  EXPECT_THROW(
      ctx_->save_manager->save({"x", {12345u}, false, false, nullptr}),
      std::runtime_error);
  // A child inside another saved root.
  auto chest = find(level(), "Chest")->id().id;
  EXPECT_THROW(
      ctx_->save_manager->save(
          {"x", {id_of(group_), chest}, false, false, nullptr}),
      std::runtime_error);
  EXPECT_THROW(ctx_->save_manager->load({"no such"}), std::runtime_error);
}

TEST_F(SaveManagerTest, OnlyAHostMaySaveOrLoad) {
  genie::save_hooks hooks;
  hooks.may_save = [] { return false; };
  ctx_->save_manager->set_hooks(std::move(hooks));
  EXPECT_THROW(
      ctx_->save_manager->save({"x", {}, false, true, nullptr}),
      std::runtime_error);
  EXPECT_THROW(ctx_->save_manager->load({"x"}), std::runtime_error);
}

TEST_F(SaveManagerTest, MissingOrCorruptSavesFailWithoutChangingAnything) {
  set_x(*find(level(), "Door"), 33.0f);
  auto st = load("missing");
  EXPECT_EQ(st.state, genie::save_state::failed);
  EXPECT_EQ(seen_.back(), "game_load_failed"_key);

  ASSERT_EQ(save("broken", {id_of(group_)}).state, genie::save_state::done);
  const auto file = ctx_->save_manager->directory() / "broken.save";
  {
    std::fstream f(file, std::ios::in | std::ios::out | std::ios::binary);
    f.seekp(-2, std::ios::end);
    f.put('\x7f');
  }
  st = load("broken");
  EXPECT_EQ(st.state, genie::save_state::failed);
  EXPECT_FLOAT_EQ(x_of(*find(level(), "Door")), 33.0f);
}

TEST_F(SaveManagerTest, AMissingLayerFailsTheWholeLoadBeforeAnyChange) {
  auto other = add_layer(*level_, "Extra");
  auto extra = add(other, nullptr, "Lamp", 1, 1);
  ASSERT_EQ(
      save("two", {id_of(group_), id_of(extra)}).state,
      genie::save_state::done);
  set_x(*find(level(), "Door"), 44.0f);
  // Remove the layer the second entry needs.
  genie::remove_collection_entry(*level_, "layers"_key, bkey{"Extra"});
  level_->refresh_layers_order();
  level_->reindex_objects();
  auto st = load("two");
  EXPECT_EQ(st.state, genie::save_state::failed);
  EXPECT_NE(st.error.find("layer"), std::string::npos) << st.error;
  EXPECT_FLOAT_EQ(
      x_of(*find(level(), "Door")), 44.0f); // the first entry was not applied
}

TEST_F(SaveManagerTest, IdsUsedElsewhereGetFreshIds) {
  ASSERT_EQ(save("ids", {id_of(group_)}, false).state, genie::save_state::done);
  // Move the chest out of the saved group: after the restore, the saved
  // chest's id is used by this live one, outside the replaced subtree.
  genie::object* chest = find(level(), "Chest");
  const bkey chest_id = chest->id();
  destroy(*chest);
  auto outside = add(layer_, nullptr, "Outside", 0, 0);
  (*outside)["id"_key] = chest_id;
  level_->reindex_objects();
  ASSERT_EQ(load("ids").state, genie::save_state::done);
  genie::object* restored_chest = find(level(), "Chest");
  ASSERT_NE(restored_chest, nullptr);
  EXPECT_NE(restored_chest->id(), chest_id);
  EXPECT_EQ(level()->find_object(chest_id), outside.get());
}

TEST_F(SaveManagerTest, WholeSceneSaveReplacesTheScene) {
  ASSERT_EQ(save("all", {}, false, true).state, genie::save_state::done);
  destroy(*static_);
  level_->reindex_objects();
  ASSERT_EQ(load("all").state, genie::save_state::done);
  EXPECT_NE(level(), level_); // a new instance, registered under the same name
  EXPECT_NE(find(level(), "Static"), nullptr);
  EXPECT_EQ(ctx_->scene_manager->active(), bkey{"level"});
}

TEST_F(SaveManagerTest, LoadingASaveFromAnotherLevelLoadsThatLevelFirst) {
  // Level A on disk, active as "level".
  ctx_->scene_manager->save(bkey{"level"}, "a.scene");
  ctx_->scene_manager->load("a.scene", bkey{"level"});
  frame();
  genie::object* door = find(level(), "Door");
  set_x(*door, 12.0f);
  auto group_id = find(level(), "Dynamic")->id().id;
  ASSERT_EQ(save("in_a", {group_id}).state, genie::save_state::done);

  // Travel to level B under the same name.
  auto b = ctx_->scene_manager->create(bkey{"b_source"});
  add(add_layer(*b, "Main"), nullptr, "OnlyInB", 0, 0);
  ctx_->scene_manager->save(bkey{"b_source"}, "b.scene");
  ctx_->scene_manager->unload(bkey{"b_source"});
  ctx_->scene_manager->load("b.scene", bkey{"level"});
  frame();
  ASSERT_NE(find(level(), "OnlyInB"), nullptr);

  ASSERT_EQ(load("in_a").state, genie::save_state::done);
  EXPECT_EQ(find(level(), "OnlyInB"), nullptr);
  ASSERT_NE(find(level(), "Door"), nullptr);
  EXPECT_FLOAT_EQ(x_of(*find(level(), "Door")), 12.0f);
  EXPECT_EQ(level()->source_path(), "a.scene");
}

TEST_F(SaveManagerTest, ListInfoExistsDelete) {
  genie::save_request r;
  r.slot = "listed";
  r.meta = dynamic_ptr{bkey{0U}, {}};
  (*r.meta)["chapter"_key] = int32_t{3};
  ASSERT_EQ(finish(ctx_->save_manager->save(r)).state, genie::save_state::done);
  EXPECT_TRUE(ctx_->save_manager->exists("listed"));
  auto rows = ctx_->save_manager->list();
  ASSERT_EQ(rows.size(), 1u);
  EXPECT_EQ(rows[0]->get_as<std::string>("slot"_key), "listed");
  EXPECT_EQ(rows[0]->get_as<std::string>("active_scene"_key), "level");
  EXPECT_GT(rows[0]->get_as<int32_t>("size"_key, 0), 0);
  auto meta = rows[0]->get_as<dynamic_ptr>("meta"_key, dynamic_ptr{nullptr});
  ASSERT_TRUE(meta);
  EXPECT_EQ(meta->get_as<int32_t>("chapter"_key, 0), 3);
  EXPECT_EQ(
      ctx_->save_manager->info("listed")->get_as<std::string>("slot"_key),
      "listed");
  ctx_->save_manager->remove("listed");
  EXPECT_FALSE(ctx_->save_manager->exists("listed"));
  EXPECT_TRUE(ctx_->save_manager->list().empty());
}

TEST_F(SaveManagerTest, ClearAllRemovesEverySlotAndBackup) {
  ASSERT_EQ(save("one", {id_of(group_)}).state, genie::save_state::done);
  ASSERT_EQ(
      save("one", {id_of(group_)}).state,
      genie::save_state::done); // makes a .bak
  ASSERT_EQ(save("two", {id_of(group_)}).state, genie::save_state::done);
  const auto dir = ctx_->save_manager->directory();
  std::ofstream(dir / "notes.txt") << "kept";
  EXPECT_EQ(ctx_->save_manager->clear_all(), 2);
  EXPECT_TRUE(ctx_->save_manager->list().empty());
  EXPECT_FALSE(fs::exists(dir / "one.save.bak"));
  EXPECT_TRUE(fs::exists(dir / "notes.txt"));
}

TEST_F(SaveManagerTest, EditorPlaySavesAddGenieToTheProjectGitignore) {
  const auto project_root = res_ / "project_root";
  fs::create_directories(project_root);
  ctx_->save_manager->set_directory(project_root / ".genie" / "saves");
  ctx_->save_manager->set_ignore_root(project_root);
  ASSERT_EQ(save("p", {id_of(group_)}).state, genie::save_state::done);
  EXPECT_TRUE(fs::exists(project_root / ".genie" / "saves" / "p.save"));
  std::ifstream in(project_root / ".gitignore");
  std::string text((std::istreambuf_iterator<char>(in)), {});
  EXPECT_EQ(text, ".genie/\n");
}

TEST_F(SaveManagerTest, MusicTrackIsSavedAndRestored) {
  ASSERT_TRUE(ctx_->audio_manager);
  ctx_->audio_manager->play_music("music/cave.ogg", 0.5f, 0, /*loop=*/false);
  ASSERT_EQ(save("music", {}).state, genie::save_state::done);
  ctx_->audio_manager->play_music("music/town.ogg", 1.0f, 0);
  ASSERT_EQ(load("music").state, genie::save_state::done);
  EXPECT_EQ(ctx_->audio_manager->current_music().first, "music/cave.ogg");
  EXPECT_FLOAT_EQ(ctx_->audio_manager->current_music().second, 0.5f);
  EXPECT_FALSE(ctx_->audio_manager->current_music_loops());

  ctx_->audio_manager->stop_music(0);
  ASSERT_EQ(save("silent", {}).state, genie::save_state::done);
  ctx_->audio_manager->play_music("music/town.ogg", 1.0f, 0);
  ASSERT_EQ(load("silent").state, genie::save_state::done);
  EXPECT_TRUE(ctx_->audio_manager->current_music().first.empty());
}

TEST_F(SaveManagerTest, ANewerSaveOfTheSameSlotSupersedesAQueuedOne) {
  genie::save_request r;
  r.slot = "dup";
  r.objects = {id_of(group_)};
  const uint32_t first = ctx_->save_manager->save(r);
  const uint32_t second = ctx_->save_manager->save(r);
  EXPECT_EQ(
      ctx_->save_manager->status(first).state, genie::save_state::cancelled);
  EXPECT_EQ(finish(second).state, genie::save_state::done);
}

TEST_F(SaveManagerTest, CancelledRequestsChangeNothing) {
  ASSERT_EQ(save("c", {id_of(group_)}).state, genie::save_state::done);
  set_x(*find(level(), "Door"), 70.0f);
  genie::load_request lr;
  lr.slot = "c";
  const uint32_t id = ctx_->save_manager->load(lr);
  ctx_->save_manager->cancel(id);
  EXPECT_EQ(finish(id).state, genie::save_state::cancelled);
  EXPECT_FLOAT_EQ(x_of(*find(level(), "Door")), 70.0f);
  // A second load cancels the first.
  const uint32_t a = ctx_->save_manager->load(lr);
  const uint32_t b = ctx_->save_manager->load(lr);
  EXPECT_EQ(finish(b).state, genie::save_state::done);
  EXPECT_EQ(ctx_->save_manager->status(a).state, genie::save_state::cancelled);
}

TEST_F(SaveManagerTest, AMissingParentFallsBackToTheLayerRoot) {
  genie::object* chest = find(level(), "Chest");
  const auto chest_id = chest->id().id;
  ASSERT_EQ(save("orphan", {chest_id}).state, genie::save_state::done);
  destroy(*find(level(), "Dynamic")); // the chest's parent, chest included
  level_->reindex_objects();
  ASSERT_EQ(load("orphan").state, genie::save_state::done);
  genie::object* restored = find(level(), "Chest");
  ASSERT_NE(restored, nullptr);
  auto ud =
      std::dynamic_pointer_cast<genie::object_parent>(restored->getUserdata());
  ASSERT_TRUE(ud);
  EXPECT_EQ(ud->parent, nullptr);
  EXPECT_EQ(ud->owning_layer, layer_);
}

TEST_F(SaveManagerTest, CrossLevelLoadShowsTheLoadingScene) {
  ctx_->scene_manager->save(bkey{"level"}, "a.scene");
  ctx_->scene_manager->load("a.scene", bkey{"level"});
  frame();
  ASSERT_EQ(
      save("far", {find(level(), "Dynamic")->id().id}).state,
      genie::save_state::done);
  auto b = ctx_->scene_manager->create(bkey{"b_source"});
  add(add_layer(*b, "Main"), nullptr, "OnlyInB", 0, 0);
  ctx_->scene_manager->save(bkey{"b_source"}, "b.scene");
  ctx_->scene_manager->unload(bkey{"b_source"});
  ctx_->scene_manager->load("b.scene", bkey{"level"});
  ctx_->scene_manager->create(bkey{"loading"});
  register_key_name(hash("loading"), "loading");
  frame();

  genie::load_request lr;
  lr.slot = "far";
  lr.loading_scene = "loading";
  const uint32_t id = ctx_->save_manager->load(lr);
  bool showed_loading = false;
  genie::save_status st;
  for (int i = 0; i < 5000; ++i) {
    frame();
    showed_loading =
        showed_loading || ctx_->scene_manager->active() == bkey{"loading"};
    st = ctx_->save_manager->status(id);
    if (st.state == genie::save_state::done ||
        st.state == genie::save_state::failed)
      break;
    std::this_thread::sleep_for(std::chrono::milliseconds{1});
  }
  ASSERT_EQ(st.state, genie::save_state::done) << st.error;
  EXPECT_TRUE(showed_loading);
  EXPECT_EQ(ctx_->scene_manager->active(), bkey{"level"});
  EXPECT_EQ(find(level(), "OnlyInB"), nullptr);
  EXPECT_NE(find(level(), "Door"), nullptr);
}

TEST_F(SaveManagerTest, SynchronousSaveAndLoad) {
  genie::save_request r;
  r.slot = "sync";
  r.objects = {id_of(group_)};
  ctx_->save_manager->save_now(r);
  set_x(*find(level(), "Door"), 1.0f);
  genie::load_request lr;
  lr.slot = "sync";
  ctx_->save_manager->load_now(lr);
  EXPECT_FLOAT_EQ(x_of(*find(level(), "Door")), 20.0f);
  lr.slot = "nothing_here";
  EXPECT_THROW(ctx_->save_manager->load_now(lr), std::runtime_error);
}

// ── the global tree ──────────────────────────────────────────────────────────

TEST_F(SaveManagerTest, GlobalTreeSurvivesSceneOperationsAndIsGuarded) {
  auto global = ctx_->scene_manager->global_scene();
  ASSERT_TRUE(global);
  EXPECT_EQ(
      ctx_->scene_manager->find(genie::scene_manager::global_key()), global);
  const bkey g = genie::scene_manager::global_key();
  EXPECT_THROW(ctx_->scene_manager->set_active(g), std::runtime_error);
  EXPECT_THROW(ctx_->scene_manager->unload(g), std::runtime_error);
  EXPECT_THROW(ctx_->scene_manager->create(g), std::runtime_error);
  EXPECT_THROW(ctx_->scene_manager->load("x.scene", g), std::runtime_error);
  bool visited = false;
  ctx_->scene_manager->for_each_scene(
      [&](bkey name, genie::scene&) { visited = visited || name == g; });
  EXPECT_FALSE(visited);

  genie::layer* globals = nullptr;
  global->for_each_layer_ordered([&](bkey, genie::layer& l) { globals = &l; });
  ASSERT_NE(globals, nullptr);
  add(globals, nullptr, "Inventory", 0, 0);
  ctx_->scene_manager->unload(bkey{"level"});
  ctx_->scene_manager->create(bkey{"other"});
  frame();
  EXPECT_EQ(ctx_->scene_manager->global_scene(), global);
  EXPECT_NE(find(global, "Inventory"), nullptr);
  EXPECT_NE(ctx_->scene_manager->active(), g);
}

TEST_F(SaveManagerTest, GlobalsAreSavedAndRestoredInPlace) {
  auto global = ctx_->scene_manager->global_scene();
  genie::layer* globals = nullptr;
  global->for_each_layer_ordered([&](bkey, genie::layer& l) { globals = &l; });
  auto health = add(globals, nullptr, "Health", 100, 0);
  ASSERT_EQ(save("g", {}).state, genie::save_state::done);
  set_x(*health, 5.0f);
  add(globals, nullptr, "Later", 0, 0);
  ASSERT_EQ(load("g").state, genie::save_state::done);
  EXPECT_EQ(ctx_->scene_manager->global_scene(), global); // same instance
  ASSERT_NE(find(global, "Health"), nullptr);
  EXPECT_FLOAT_EQ(x_of(*find(global, "Health")), 100.0f);
  EXPECT_EQ(find(global, "Later"), nullptr);
}

TEST_F(SaveManagerTest, ResetGlobalsSeedsFromTheConfiguredScene) {
  auto seed = ctx_->scene_manager->create(bkey{"seed"});
  add(add_layer(*seed, "globals"), nullptr, "StartingGear", 0, 0);
  ctx_->scene_manager->save(bkey{"seed"}, "globals.scene");
  ctx_->scene_manager->unload(bkey{"seed"});
  ctx_->save_manager->set_global_seed("globals.scene");
  ctx_->save_manager->reset_globals();
  frame();
  EXPECT_NE(find(ctx_->scene_manager->global_scene(), "StartingGear"), nullptr);
}

// ── stash ────────────────────────────────────────────────────────────────────

TEST_F(SaveManagerTest, StashKeepsLevelStateAcrossAVisitAndThroughASave) {
  ctx_->scene_manager->save(bkey{"level"}, "a.scene");
  ctx_->scene_manager->load("a.scene", bkey{"level"});
  frame();
  destroy(*find(level(), "Chest"));
  level()->reindex_objects();
  const auto group_id = find(level(), "Dynamic")->id().id;
  ctx_->save_manager->stash("level_a", {group_id});
  frame();
  EXPECT_TRUE(ctx_->save_manager->has_stash("level_a"));
  // Stashed content is inert: not findable as a global object.
  EXPECT_EQ(find(ctx_->scene_manager->global_scene(), "Door"), nullptr);

  // Leave and come back: the level file has the chest again.
  ctx_->scene_manager->load("a.scene", bkey{"level"});
  frame();
  ASSERT_NE(find(level(), "Chest"), nullptr);
  ASSERT_EQ(
      finish(ctx_->save_manager->unstash("level_a")).state,
      genie::save_state::done);
  EXPECT_EQ(find(level(), "Chest"), nullptr);
  EXPECT_NE(find(level(), "Door"), nullptr);

  // The stash travels with the global tree in a save.
  ASSERT_EQ(save("with_stash", {}).state, genie::save_state::done);
  ctx_->save_manager->clear_stash("level_a");
  EXPECT_FALSE(ctx_->save_manager->has_stash("level_a"));
  ASSERT_EQ(load("with_stash").state, genie::save_state::done);
  EXPECT_TRUE(ctx_->save_manager->has_stash("level_a"));
}

// ── participants ─────────────────────────────────────────────────────────────

class counter_participant : public genie::save_participant {
 public:
  int value = 0;
  bool restored_null = false;
  dynamic_ptr capture() override {
    dynamic_ptr d{bkey{0U}, {}};
    (*d)["value"_key] = int32_t{value};
    return d;
  }
  void restore(const dynamic_ptr& data) override {
    restored_null = !data;
    value = data ? data->get_as<int32_t>("value"_key, 0) : 0;
  }
};

TEST_F(SaveManagerTest, ParticipantsRoundTrip) {
  auto p = std::make_shared<counter_participant>();
  p->value = 7;
  ctx_->save_manager->add_participant(bkey{"counter"}, p);
  ASSERT_EQ(save("parts", {}).state, genie::save_state::done);
  p->value = 1;
  ASSERT_EQ(load("parts").state, genie::save_state::done);
  EXPECT_EQ(p->value, 7);
  EXPECT_FALSE(p->restored_null);
}

// ── scripts ──────────────────────────────────────────────────────────────────

TEST_F(SaveManagerTest, SavedVariablesAndCallbacks) {
  write("scripts/coins.py", R"(
from genie import Behaviour, Saved
class Coins(Behaviour):
    coins: int = Saved(0)
    def on_start(self):
        self.trace = 'start,'
    def on_tick(self, dt):
        self.coins += 1
    def on_save(self):
        self.trace += 'save,'
        self.at_save = self.coins
    def on_restore(self):
        self.trace += 'restore,'
        self.restored_coins = self.coins
    def on_game_saved(self, slot, error):
        self.saved_slot = slot
)");
  auto holder = add(layer_, group_.get(), "Purse", 0, 0, "scripts/coins.py");
  for (int i = 0; i < 3; ++i)
    frame();
  ASSERT_EQ(save("coins", {id_of(group_)}).state, genie::save_state::done);
  frame();
  auto state =
      ctx_->script_manager->runtime()->script_state(holder->id().id, 0);
  ASSERT_TRUE(state);
  EXPECT_EQ(
      state->get_as<std::string>("saved_slot"_key, std::string{}), "coins");
  EXPECT_EQ(
      state->get_as<std::string>("trace"_key, std::string{}), "start,save,");
  const int32_t at_save = state->get_as<int32_t>("at_save"_key, -1);
  EXPECT_GT(at_save, 0);

  for (int i = 0; i < 3; ++i)
    frame();
  ASSERT_EQ(load("coins").state, genie::save_state::done);
  for (int i = 0; i < 2; ++i)
    frame();
  state = ctx_->script_manager->runtime()->script_state(holder->id().id, 0);
  ASSERT_TRUE(state);
  // A fresh instance: on_start, then on_restore with the saved value.
  EXPECT_EQ(
      state->get_as<std::string>("trace"_key, std::string{}), "start,restore,");
  EXPECT_EQ(state->get_as<int32_t>("restored_coins"_key, -1), at_save);
}

TEST_F(SaveManagerTest, GlobalTreeScriptsTickAcrossSceneSwitches) {
  write("scripts/keeper.py", R"(
from genie import Behaviour
class Keeper(Behaviour):
    def on_start(self):
        self.starts = getattr(self, 'starts', 0) + 1
        self.ticks = 0
    def on_tick(self, dt):
        self.ticks += 1
)");
  genie::layer* globals = nullptr;
  ctx_->scene_manager->global_scene()->for_each_layer_ordered(
      [&](bkey, genie::layer& l) { globals = &l; });
  auto keeper = add(globals, nullptr, "Keeper", 0, 0, "scripts/keeper.py");
  for (int i = 0; i < 3; ++i)
    frame();
  auto before =
      ctx_->script_manager->runtime()->script_state(keeper->id().id, 0);
  ASSERT_TRUE(before);
  const int ticks_before = before->get_as<int32_t>("ticks"_key, 0);
  EXPECT_GT(ticks_before, 0);
  ctx_->scene_manager->create(bkey{"next"});
  ctx_->scene_manager->set_active(bkey{"next"});
  for (int i = 0; i < 3; ++i)
    frame();
  auto after =
      ctx_->script_manager->runtime()->script_state(keeper->id().id, 0);
  ASSERT_TRUE(after);
  EXPECT_GT(
      after->get_as<int32_t>("ticks"_key, 0),
      ticks_before); // same instance kept ticking
}

TEST_F(SaveManagerTest, ScriptApiSavesAndLoads) {
  write("scripts/saver.py", R"(
import genie
from genie import Behaviour
class Saver(Behaviour):
    def on_start(self):
        self.step = 0
        self.inv = genie.globals.spawn('Inventory')
    def on_tick(self, dt):
        self.step += 1
        if self.step == 2:
            genie.save.save('quick', objects=[genie.scene.find('Dynamic')], meta={'title': 'Cave'})
    def on_game_saved(self, slot, error):
        self.saved = slot if error is None else error
        self.listed = genie.save.list()[0]['meta']['title']
        self.found = genie.globals.find('Inventory') is not None
        self.hidden = genie.scene.find('Inventory') is None
)");
  auto saver = add(layer_, nullptr, "Saver", 0, 0, "scripts/saver.py");
  // The write runs on a worker: give a busy machine time.
  const auto deadline =
      std::chrono::steady_clock::now() + std::chrono::seconds{10};
  while (std::chrono::steady_clock::now() < deadline) {
    frame();
    auto s = ctx_->script_manager->runtime()->script_state(saver->id().id, 0);
    if (s && !s->get_as<std::string>("saved"_key, std::string{}).empty())
      break;
    std::this_thread::sleep_for(std::chrono::milliseconds{1});
  }
  auto s = ctx_->script_manager->runtime()->script_state(saver->id().id, 0);
  ASSERT_TRUE(s);
  EXPECT_EQ(s->get_as<std::string>("saved"_key, std::string{}), "quick");
  EXPECT_EQ(s->get_as<std::string>("listed"_key, std::string{}), "Cave");
  EXPECT_TRUE(s->get_as<bool>("found"_key, false));
  EXPECT_TRUE(s->get_as<bool>("hidden"_key, false));
}

TEST_F(SaveManagerTest, ScriptStorageLivesInTheSaveDirectory) {
  write("scripts/prefs.py", R"(
import genie
from genie import Behaviour
class Prefs(Behaviour):
    def on_start(self):
        genie.storage.set('volume', 3)
        genie.storage.save()
)");
  add(layer_, nullptr, "Prefs", 0, 0, "scripts/prefs.py");
  for (int i = 0; i < 2; ++i)
    frame();
  EXPECT_TRUE(fs::exists(ctx_->save_manager->directory() / "storage.json"));
}

} // namespace
