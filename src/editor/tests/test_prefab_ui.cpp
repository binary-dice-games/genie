// MIT License © 2026 Binary Dice Games
// Editor UI for prefabs (spec/24_prefabs steps 8-9): Hierarchy rows and
// menus, dropping a .prefab, the Inspector's Prefab section, saving from the
// Assets panel, the Create menu's Prefabs category and prefab edit mode.
#include <gtest/gtest.h>

#include "src/editor/editor_icons.hpp"
#include "src/editor/editor_manager.hpp"
#include "src/editor/hierarchy_window.hpp"
#include "src/editor/object_templates.hpp"
#include "src/editor/prefab_mode.hpp"
#include "src/editor/scene_path.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/object.hpp"
#include "src/scene/prefab_instance_component.hpp"
#include "src/scene/prefab_links.hpp"
#include "src/scene/scene.hpp"
#include "src/server/genie_context.hpp"
#include "src/server/prefab_manager.hpp"
#include "src/server/scene_manager.hpp"
#include "src/server/tests/genie_server_test_fixture.hpp"

#include <ui/ui_element.hpp>

#include <memory>
#include <optional>
#include <string>

using namespace bdg::bison;

namespace genie = bdg::genie;
namespace wish = bdg::wish;
namespace bison = bdg::bison;
namespace test = bdg::genie::test;

namespace {

dynamic_ptr as_ptr(std::shared_ptr<genie::object> o) {
  return dynamic_ptr{std::static_pointer_cast<dynamic>(std::move(o))};
}

genie::object* child_named(genie::object& parent, const std::string& name) {
  genie::object* found = nullptr;
  auto* ch = parent.findField<dynamic_ptr>("children"_key);
  if (ch && *ch)
    (*ch)->forEachChild<genie::object>([&](bison::key_t, genie::object& c) {
      if (c.get_as<std::string>("name"_key) == name)
        found = &c;
    });
  return found;
}

/// A scene "Demo" (layer "L") with "Enemy" (child "Weapon") saved as
/// enemy.prefab, and the form under test instantiated over RMI.
class PrefabUiTest : public test::GenieSessionTest {
 protected:
  void SetUp() override {
    test::GenieSessionTest::SetUp();
    auto s = dynamic::instantiate<genie::scene>("genie"_key, "Scene"_key);
    auto lyr = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
    s->add_layer("L"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(lyr)});
    s->save("scene.bin", ctx_->resource_dir);
    ctx_->scene_manager->load("scene.bin", "Demo"_key);
    ctx_->editor_manager->set_active_scene("Demo"_key);

    auto root = genie::object::create("Enemy");
    root->set_component(
        "PoseComponent"_key,
        dynamic::create_instance("genie"_key, "PoseComponent"_key));
    auto weapon = genie::object::create("Weapon");
    weapon->set_component(
        "PoseComponent"_key,
        dynamic::create_instance("genie"_key, "PoseComponent"_key));
    root->add_child("Weapon"_key, as_ptr(weapon));
    enemy_ = root.get();
    layer_l().add_object("Enemy"_key, as_ptr(root));
    demo().reindex_objects();
    ctx_->prefab_manager->create_from_object(*enemy_, "enemy.prefab", false);
  }

  void TearDown() override {
    proxy_.reset();
    test::GenieSessionTest::TearDown();
  }

  void open_form(const char* klass, const std::string& scene = {}) {
    proxy_.emplace(
        client_->instantiate("genie"_key, bison::key_t{klass}).get());
    ASSERT_TRUE(proxy_->valid());
    root_ = test::find_form_root(ctx_->ui_objects);
    ASSERT_FALSE(root_.empty());
    if (!scene.empty()) {
      dynamic params;
      params["scene"_key] = scene;
      proxy_->set(std::move(params)).get();
    }
  }

  genie::scene& demo() {
    return *ctx_->scene_manager->find("Demo"_key);
  }
  genie::layer& layer_l() {
    auto* layers = demo().findField<dynamic_ptr>("layers"_key);
    return static_cast<genie::layer&>(
        *(*layers)->findField<dynamic_ptr>("L"_key)->get());
  }
  wish::ui_element_ptr element(const std::string& path) const {
    auto it = ctx_->ui_objects.find(root_ + "." + path);
    return it != ctx_->ui_objects.end() ? it->second : wish::ui_element_ptr{};
  }
  // A right click on the row of `name`: its menu asks for its items.
  void open_menu(const std::string& name) {
    fire("vbox.tree.rows." + std::to_string(row_of(name)) + ".menu", "opening"_key);
  }
  void fire(
      const std::string& path,
      bison::key_t event_name,
      dynamic payload = dynamic{}) {
    auto e = element(path);
    ASSERT_TRUE(e) << path;
    auto h = ctx_->top_level_handlers.find(root_);
    ASSERT_NE(h, ctx_->top_level_handlers.end());
    h->second->on_event(
        (*e)["__wish_id"_key].as<bison::key_t>(),
        event_name,
        std::move(payload));
  }
  /// Row index of the Hierarchy row labeled @p label, or -1.
  int row_of(const std::string& label) const {
    for (int i = 0; i < 64; ++i)
      if (auto e = element("vbox.tree.rows." + std::to_string(i));
          e && e->get_as<std::string>("label"_key) == label)
        return i;
    return -1;
  }
  void refresh_hierarchy() {
    dynamic payload;
    payload["value"_key] = std::string{};
    fire("vbox.toolbar.search", "changed"_key, std::move(payload));
  }

  genie::object* enemy_ = nullptr;
  std::optional<bison::rmi::proxy::dynamic> proxy_;
  std::string root_;
};

} // namespace

// ── Hierarchy ────────────────────────────────────────────────────────────────

TEST_F(PrefabUiTest, HierarchyMarksInstancesAndLocksPrefabNodes) {
  open_form("HierarchyWindow", "Demo");
  const int enemy_row = row_of("Enemy");
  const int weapon_row = row_of("Weapon");
  ASSERT_GE(enemy_row, 0);
  ASSERT_GE(weapon_row, 0);
  auto enemy = element("vbox.tree.rows." + std::to_string(enemy_row));
  EXPECT_EQ(
      enemy->get_as<std::string>("icon"_key), genie::genie_icon("prefab"));
  EXPECT_EQ(
      enemy->get_as<std::string>("tooltip"_key),
      "Prefab instance: enemy.prefab");
  auto weapon = element("vbox.tree.rows." + std::to_string(weapon_row));
  EXPECT_EQ(weapon->get_as<std::string>("drag_type"_key, std::string{}), "")
      << "a prefab node cannot be dragged";
  const std::string wmenu =
      "vbox.tree.rows." + std::to_string(weapon_row) + ".menu.";
  open_menu("Weapon");
  EXPECT_FALSE(element(wmenu + "delete")) << "no Delete on a prefab node";
  EXPECT_TRUE(element(wmenu + "prefab.apply"));
  EXPECT_FALSE(element(wmenu + "prefab.unpack"))
      << "unpack only on the instance root";
  open_menu("Enemy");
  EXPECT_TRUE(element(
      "vbox.tree.rows." + std::to_string(enemy_row) + ".menu.prefab.unpack"));
}

TEST_F(PrefabUiTest, HierarchyCreatePrefabSavesAndLinks) {
  auto crate = genie::object::create("Crate");
  auto* raw = crate.get();
  layer_l().add_object("Crate"_key, as_ptr(crate));
  demo().reindex_objects();
  open_form("HierarchyWindow", "Demo");
  const int row = row_of("Crate");
  ASSERT_GE(row, 0);
  open_menu("Crate");
  fire(
      "vbox.tree.rows." + std::to_string(row) + ".menu.create_prefab",
      "clicked"_key);
  auto* pic = genie::find_prefab_instance(*raw);
  ASSERT_NE(pic, nullptr);
  EXPECT_EQ(pic->prefab_path(), "prefabs/Crate.prefab");
  EXPECT_TRUE(
      ctx_->prefab_manager->read_file("prefabs/Crate.prefab").has_value());
}

TEST_F(PrefabUiTest, DroppingAPrefabOnTheSceneRowInstantiatesIt) {
  open_form("LayersWindow", "Demo");
  dynamic payload;
  payload["type"_key] = std::string{"GenieAsset"};
  payload["payload"_key] = std::string{"PrefabAsset|enemy.prefab"};
  fire("vbox.scene", "dropped"_key, std::move(payload));
  auto sel = ctx_->editor_manager->current_selection();
  ASSERT_TRUE(sel);
  auto* inst = genie::resolve_object(*ctx_, *sel);
  ASSERT_NE(inst, nullptr);
  EXPECT_NE(inst, enemy_);
  EXPECT_NE(genie::find_prefab_instance(*inst), nullptr);
  ctx_->editor_manager->undo(*ctx_);
  EXPECT_EQ(genie::resolve_object(*ctx_, *sel), nullptr) << "one undo step";
}

TEST_F(PrefabUiTest, HierarchyUnpackRemovesTheLink) {
  open_form("HierarchyWindow", "Demo");
  open_menu("Enemy");
  fire(
      "vbox.tree.rows." + std::to_string(row_of("Enemy")) +
          ".menu.prefab.unpack",
      "clicked"_key);
  EXPECT_EQ(genie::find_prefab_instance(*enemy_), nullptr);
}

// ── Inspector ────────────────────────────────────────────────────────────────

TEST_F(PrefabUiTest, InspectorShowsPrefabSectionAndApplies) {
  open_form("InspectorWindow");
  auto b = ctx_->prefab_manager->instantiate_prefab(
      "enemy.prefab", "Demo"_key, std::nullopt, nullptr, "B", std::nullopt);
  auto* wb = child_named(*b, "Weapon");
  (*wb->find_component("PoseComponent"_key))["rotation"_key] = 3.0f;
  genie::record_field_override(*wb, "PoseComponent"_key, "rotation"_key);
  ctx_->editor_manager->select(genie::object_ref{"Demo"_key, b->id()});
  fire("vbox.header", "noop"_key); // pump the selection event
  auto summary = element("vbox.sections.prefab.summary");
  ASSERT_TRUE(summary);
  EXPECT_EQ(
      summary->get_as<std::string>("text"_key),
      "1 overridden field(s), 0 component change(s)");
  EXPECT_TRUE(element("vbox.sections.prefab.buttons.unpack"));
  fire("vbox.sections.prefab.buttons.apply", "clicked"_key);
  EXPECT_FLOAT_EQ(
      child_named(*enemy_, "Weapon")
          ->find_component("PoseComponent"_key)
          ->get_as<float>("rotation"_key),
      3.0f);
}

// ── Assets panel ─────────────────────────────────────────────────────────────

TEST_F(PrefabUiTest, DroppingAHierarchyRowOnAnAssetFolderCreatesAPrefab) {
  auto crate = genie::object::create("Crate");
  auto* raw = crate.get();
  layer_l().add_object("Crate"_key, as_ptr(crate));
  demo().reindex_objects();
  open_form("AssetWindow");
  dynamic payload;
  payload["type"_key] = std::string{"HierarchyObject"};
  payload["payload"_key] = std::to_string(raw->id().id);
  fire("vbox.body.folders.n0", "dropped"_key, std::move(payload));
  ASSERT_NE(genie::find_prefab_instance(*raw), nullptr);
  EXPECT_EQ(genie::find_prefab_instance(*raw)->prefab_path(), "Crate.prefab");
}

// ── Create menu ──────────────────────────────────────────────────────────────

TEST_F(PrefabUiTest, CreateMenuListsPrefabsAndInstantiatesThem) {
  std::optional<genie::create_choice> found;
  for (auto& [category, list] :
       genie::object_create_choices({}, ctx_->resource_dir))
    for (auto& c : list)
      if (category == "Prefabs" && c.tmpl.prefab == "enemy.prefab")
        found = c;
  ASSERT_TRUE(found);
  auto ref = genie::instantiate_object_template(
      *ctx_, found->tmpl, "Demo"_key, "L"_key, std::nullopt);
  ASSERT_TRUE(ref);
  auto* inst = genie::resolve_object(*ctx_, *ref);
  ASSERT_NE(inst, nullptr);
  EXPECT_NE(genie::find_prefab_instance(*inst), nullptr);

  auto parsed = genie::parse_object_templates(
      R"({"templates": [{"name": "E", "prefab": "enemy.prefab"}]})");
  ASSERT_EQ(parsed.size(), 1U);
  EXPECT_EQ(parsed[0].prefab, "enemy.prefab");
}

// ── Prefab edit mode ─────────────────────────────────────────────────────────

TEST_F(PrefabUiTest, EditModeSaveUpdatesInstancesAndCloseReturns) {
  const auto name = genie::open_prefab_scene(*ctx_, "enemy.prefab");
  EXPECT_EQ(ctx_->editor_manager->active_scene(), name);
  auto sc = ctx_->scene_manager->find(name);
  ASSERT_TRUE(sc);
  EXPECT_EQ(genie::prefab_scene_path(*sc).value_or(""), "enemy.prefab");

  genie::object* root = nullptr;
  sc->for_each_layer_ordered([&](bison::key_t, genie::layer& l) {
    l.for_each_descendant([&](genie::object& o) {
      if (!root)
        root = &o;
    });
  });
  ASSERT_NE(root, nullptr);
  EXPECT_EQ(genie::find_prefab_instance(*root), nullptr)
      << "the prefab's own content, not an instance";
  (*child_named(*root, "Weapon")
        ->find_component("PoseComponent"_key))["rotation"_key] = 1.25f;
  root->add_child("Gem"_key, as_ptr(genie::object::create("Gem")));
  sc->reindex_objects();
  genie::save_prefab_scene(*ctx_, name);

  EXPECT_FLOAT_EQ(
      child_named(*enemy_, "Weapon")
          ->find_component("PoseComponent"_key)
          ->get_as<float>("rotation"_key),
      1.25f);
  ASSERT_NE(child_named(*enemy_, "Gem"), nullptr)
      << "a new object reaches instances";
  EXPECT_TRUE(genie::is_locked_prefab_node(*child_named(*enemy_, "Gem")));

  genie::close_prefab_scene(*ctx_, name);
  EXPECT_EQ(ctx_->scene_manager->find(name), nullptr);
  EXPECT_EQ(ctx_->editor_manager->active_scene(), "Demo"_key);
}

TEST_F(PrefabUiTest, EditModeShowsThePrefabAsTheSceneItWasOpenedFromDoes) {
  demo()["physics_plane"_key] = "Vertical"_key;
  demo()["cell_size"_key] = 16.0f;
  const auto name = genie::open_prefab_scene(*ctx_, "enemy.prefab");
  auto sc = ctx_->scene_manager->find(name);
  ASSERT_TRUE(sc);
  EXPECT_TRUE(sc->vertical_physics());
  EXPECT_FLOAT_EQ(sc->cell_size(), 16.0f);
}

TEST_F(PrefabUiTest, EditModeCloseWithoutSaveLeavesTheFile) {
  const std::string before =
      ctx_->prefab_manager->read_file("enemy.prefab").value();
  const auto name = genie::open_prefab_scene(*ctx_, "enemy.prefab");
  genie::close_prefab_scene(*ctx_, name);
  EXPECT_EQ(ctx_->prefab_manager->read_file("enemy.prefab").value(), before);
}

TEST_F(PrefabUiTest, EditModeIsRefusedDuringPlay) {
  ctx_->editor_manager->enter_edit_mode(*ctx_);
  ctx_->editor_manager->play(*ctx_);
  EXPECT_THROW(
      genie::open_prefab_scene(*ctx_, "enemy.prefab"), std::runtime_error);
}

// ── Inspector per-field override markers (wish ObjectInspector decorator) ───

namespace {

/// The ObjectInspector name Label reading @p text (any section), or null.
wish::ui_element_ptr inspector_name_label(
    genie::context& gs,
    const std::string& text) {
  for (auto& [path, elem] : gs.ui_objects)
    if (path.rfind("__object_inspector_", 0) == 0 && path.size() > 5 &&
        path.substr(path.size() - 5) == ".name" &&
        elem->get_as<std::string>("text"_key, std::string{}) == text)
      return elem;
  return {};
}

/// The row-menu item labeled @p label in the row of name Label @p text.
wish::ui_element_ptr row_menu_item(
    genie::context& gs,
    const std::string& text,
    const std::string& label) {
  for (auto& [path, elem] : gs.ui_objects) {
    if (path.rfind("__object_inspector_", 0) != 0 || path.size() <= 5 ||
        path.substr(path.size() - 5) != ".name" ||
        elem->get_as<std::string>("text"_key, std::string{}) != text)
      continue;
    const std::string row = path.substr(0, path.size() - 5);
    for (int i = 0; i < 4; ++i)
      if (auto it = gs.ui_objects.find(row + ".menu.i" + std::to_string(i));
          it != gs.ui_objects.end() &&
          it->second->get_as<std::string>("label"_key, std::string{}) == label)
        return it->second;
  }
  return {};
}

} // namespace

TEST_F(PrefabUiTest, InspectorMarksOverriddenFieldsWithRevertAndApplyMenus) {
  open_form("InspectorWindow");
  auto b = ctx_->prefab_manager->instantiate_prefab(
      "enemy.prefab", "Demo"_key, std::nullopt, nullptr, "B", std::nullopt);
  auto* wb = child_named(*b, "Weapon");
  auto* pose = wb->find_component("PoseComponent"_key);
  (*pose)["rotation"_key] = 3.0f;
  (*pose)["scale"_key] = std::vector<float>{2.0f, 2.0f};
  genie::record_field_override(*wb, "PoseComponent"_key, "rotation"_key);
  genie::record_field_override(*wb, "PoseComponent"_key, "scale"_key);
  ctx_->editor_manager->select(genie::object_ref{"Demo"_key, wb->id()});
  fire("vbox.header", "noop"_key);

  auto rotation = inspector_name_label(*ctx_, "Rotation");
  ASSERT_TRUE(rotation);
  EXPECT_EQ(
      rotation->get_as<std::string>("text_color"_key, std::string{}),
      "#4FA3FF");
  EXPECT_NE(
      rotation->get_as<std::string>("tooltip"_key, std::string{})
          .find("Overridden"),
      std::string::npos);
  auto position = inspector_name_label(*ctx_, "Position");
  ASSERT_TRUE(position);
  EXPECT_EQ(position->get_as<std::string>("text_color"_key, std::string{}), "")
      << "not overridden";

  // Revert just the rotation: scale stays overridden.
  auto revert = row_menu_item(*ctx_, "Rotation", "Revert");
  ASSERT_TRUE(revert);
  auto h = ctx_->top_level_handlers.find(root_);
  ASSERT_NE(h, ctx_->top_level_handlers.end());
  h->second->on_event(
      revert->as<bison::key_t>("__wish_id"_key), "clicked"_key, dynamic{});
  EXPECT_FLOAT_EQ(
      child_named(*b, "Weapon")
          ->find_component("PoseComponent"_key)
          ->get_as<float>("rotation"_key),
      0.0f);
  auto* pic = genie::find_prefab_instance(*b);
  EXPECT_EQ(pic->records(genie::override_kind::field).size(), 1U);

  // Apply just the scale: the other instance follows, B's mark is gone.
  fire("vbox.header", "noop"_key);
  auto apply = row_menu_item(*ctx_, "Scale", "Apply to Prefab");
  ASSERT_TRUE(apply);
  h->second->on_event(
      apply->as<bison::key_t>("__wish_id"_key), "clicked"_key, dynamic{});
  EXPECT_EQ(
      child_named(*enemy_, "Weapon")
          ->find_component("PoseComponent"_key)
          ->get_as<std::vector<float>>("scale"_key),
      (std::vector<float>{2.0f, 2.0f}));
  EXPECT_TRUE(pic->records(genie::override_kind::field).empty());
  ctx_->editor_manager->undo(*ctx_); // one undo step restores the mark
  EXPECT_EQ(pic->records(genie::override_kind::field).size(), 1U);
}

TEST_F(PrefabUiTest, InspectorLabelsAnAddedComponentAndRevertsIt) {
  open_form("InspectorWindow");
  auto* weapon = child_named(*enemy_, "Weapon");
  weapon->set_component(
      "TriggerComponent"_key,
      dynamic::create_instance("genie"_key, "TriggerComponent"_key));
  genie::record_component_change(*weapon, "TriggerComponent"_key, true);
  ctx_->editor_manager->select(genie::object_ref{"Demo"_key, weapon->id()});
  fire("vbox.header", "noop"_key);

  const std::string base =
      "vbox.sections.c" + std::to_string("TriggerComponent"_key.id);
  auto header = element(base);
  ASSERT_TRUE(header);
  EXPECT_NE(
      header->get_as<std::string>("label"_key).find("(added to instance)"),
      std::string::npos);
  fire(base + ".menu.prefab_revert", "clicked"_key);
  EXPECT_EQ(weapon->find_component("TriggerComponent"_key), nullptr);
}
