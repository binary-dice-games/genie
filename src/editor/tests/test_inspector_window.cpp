// MIT License © 2026 Binary Dice Games
#include "tests/bake_fixture.hpp"

#include <gtest/gtest.h>

#include "src/assets/asset_manager.hpp"
#include "src/assets/material_asset.hpp"
#include "src/editor/editor_command.hpp"
#include "src/editor/editor_icons.hpp"
#include "src/editor/editor_manager.hpp"
#include "src/editor/inspector_window.hpp"
#include "src/editor/scene_path.hpp"
#include "src/packaging/tests/scratch_dir.hpp"
#include "src/server/package_manager.hpp"
#include "src/math/field_vector_view.hpp"
#include "src/particle/particle_emitter_component.hpp"
#include "src/render/post_chain.hpp"
#include "src/scene/mesh_component.hpp"
#include "src/scene/script_component.hpp"
#include "src/assets/post_effect_asset.hpp"
#include "src/scene/camera_component.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/material_component.hpp"
#include "src/scene/object.hpp"
#include "src/scene/pose_component.hpp"
#include "src/scene/scene.hpp"
#include "src/server/genie_context.hpp"
#include "src/server/tests/genie_server_test_fixture.hpp"

#include "src/rmi/rmi.hpp"

#include <ui/ui_element.hpp>

#include <algorithm>

#include <chrono>
#include <functional>
#include <fstream>
#include <thread>
#include <iterator>
#include <memory>
#include <optional>
#include <sstream>
#include <string>
#include <vector>

using namespace bdg::bison;
using namespace bdg::bison::rmi;

namespace genie = bdg::genie;
namespace wish = bdg::wish;
namespace bison = bdg::bison;
namespace test = bdg::genie::test;

namespace {

// The Nth numeric-indexed child of @p parent's own "children" dynamic_ptr
// field, or null if out of range / parent has no children.
dynamic_ptr nth_child(const dynamic_ptr& parent, size_t n) {
  if (!parent)
    return {};
  auto* cf = parent->findField<dynamic_ptr>("children"_key);
  if (!cf || !*cf)
    return {};
  auto& f = (**cf)[n];
  return f.is<dynamic_ptr>() ? f.as<dynamic_ptr>() : dynamic_ptr{};
}

std::vector<std::string> split_lines(const std::string& s) {
  std::vector<std::string> out;
  std::stringstream ss(s);
  std::string line;
  while (std::getline(ss, line))
    if (!line.empty())
      out.push_back(line);
  return out;
}

// A throwaway component class carrying one dynamic_ptr field, registered
// only so these tests can exercise wish::object_inspector's DropTarget
// dispatch branch (spec/09_editor/DESIGN.md's "Asset/material field editing"
// section) against a real registered component -- no shipped component has a
// direct dynamic_ptr field today (material_component references a MaterialAsset
// by name-lookup string, not by direct reference). Tagged
// DropTarget("GenieAsset") to match what a real genie asset-reference field
// declaration now needs (see material_asset.hpp's own texture-field tagging) --
// without it, object_inspector renders a read-only reference Button, not a drop
// target. Safe to call more than once (dynamic::addClass() returns false, not
// throwing, on a duplicate registration -- see register_asset()'s own doc
// comment).
void register_test_drop_component() {
  auto proto = dynamic_ptr{"TestDropComponent"_rkey, {}};
  proto->addField(
      "asset_ref"_rkey,
      field{
          dynamic_ptr{},
          attr<DisplayName>("Asset Ref"),
          attr<Description>("Test-only asset reference field."),
          attr<DropTarget>("GenieAsset")});
  (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("Test Drop Component"));
  dynamic::addClass("genie"_key, std::move(proto), "Component"_key,
                     dynamic::make_factory<genie::component>("genie"_key, "TestDropComponent"_key));
}

// A throwaway Object (not Component) subclass, registered only so tests can
// exercise build_object_section()'s "show the object's own concrete class
// and its full inherited field chain" behavior against a real registered
// class beyond the shipped base "Object" (see object.hpp's "Subclassing
// for scripting/extension" doc comment). Safe to call more than once.
class test_widget_object : public genie::object {
 public:
  explicit test_widget_object(dynamic&& base) : object(std::move(base)) {}
};

void register_test_widget_object() {
  auto proto = dynamic_ptr{"TestWidgetObject"_rkey, {}};
  proto->addField("charge"_rkey, field{int32_t{5}, attr<DisplayName>("Charge")});
  (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("Test Widget"));
  dynamic::addClass("genie"_key, std::move(proto), "Object"_key,
                     dynamic::make_factory<test_widget_object>("genie"_key, "TestWidgetObject"_key));
}

// A "Demo" scene (one empty layer "L") loaded and an InspectorWindow
// instantiated -- exercises the exact same instantiate()/init()/on_event()
// path production code goes through, entirely in-process through
// genie::standalone (spec/18_architecture_migration/PLAN.md step 9), mirroring
// test_hierarchy_window.cpp's HierarchyWindowTest fixture. Selection is
// driven directly through editor_manager (no HierarchyWindow instantiated
// here) since InspectorWindow only ever reads current_selection().
class InspectorWindowTest : public test::GenieSessionTest {
  using proxy_t = bison::rmi::proxy::dynamic;

 protected:
  void SetUp() override {
    test::GenieSessionTest::SetUp();

    auto s = dynamic::instantiate<genie::scene>("genie"_key, "Scene"_key);
    auto lyr = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
    s->add_layer("L"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(lyr)});
    s->save("scene.bin", ctx_->resource_dir);
    ctx_->scene_manager->load("scene.bin", "Demo"_key);

    proxy_.emplace(
        client_->instantiate("genie"_key, "InspectorWindow"_key).get());
    ASSERT_TRUE(proxy_->valid());
    root_ = test::find_form_root(ctx_->ui_objects);
    ASSERT_FALSE(root_.empty());
  }

  void TearDown() override {
    proxy_.reset();
    test::GenieSessionTest::TearDown();
  }

  // Creates an object in "Demo"/"L" via the same command a real UI action
  // would use, returning its object_ref.
  genie::object_ref create_object(const std::string& name) {
    auto cmd = std::make_unique<genie::create_object_command>(
        "Demo"_key, "L"_key, std::nullopt, bison::key_t{name}, name);
    auto* raw = cmd.get();
    ctx_->editor_manager->execute(*ctx_, std::move(cmd));
    return genie::object_ref{"Demo"_key, raw->created_id()};
  }

  wish::ui_element_ptr find_element(const std::string& path) const {
    auto it = ctx_->ui_objects.find(root_ + "." + path);
    return it != ctx_->ui_objects.end() ? it->second : wish::ui_element_ptr{};
  }

  bison::key_t widget_id(const std::string& path) const {
    auto e = find_element(path);
    return e ? (*e)["__wish_id"_key].as<bison::key_t>() : bison::key_t{};
  }

  std::string header_text() const {
    auto e = find_element("vbox.header");
    return e ? e->get_as<std::string>("text"_key, "") : std::string{};
  }

  size_t section_count() const {
    auto e = find_element("vbox.sections");
    if (!e)
      return 0;
    auto* cf = e->findField<dynamic_ptr>("children"_key);
    return (cf && *cf) ? (*cf)->size() : 0;
  }

  // section_count() minus the object's own class/fields section
  // (build_object_section(), always first/section index 0 whenever an
  // object is selected) -- what most of this file's existing assertions
  // actually mean by "how many sections": how many *components* are
  // attached, not the object's own always-present section.
  size_t component_section_count() const {
    size_t total = section_count();
    if (ctx_->ui_objects.count(root_ + ".vbox.sections.object"))
      return total - 1;
    return total;
  }

  // A component/object/material section's fields now live inside a
  // wish::object_inspector-built Table (see inspector_window.cpp's
  // build_object_section()/build_component_section()/
  // build_material_section()): the object_inspector's own "children" field
  // is [Table, description Label], and the Table's own "children" are its
  // TableRow entries, each [name Label, value widget]. object_inspector
  // builds its *own* children under a synthetic, globally-incrementing
  // path unrelated to wherever the instance itself is registered (see
  // object_inspector.hpp's set_target() doc comment), so this navigates
  // the live widget tree via "children" fields rather than guessing a
  // nested path string -- robust to that internal naming scheme, and finds
  // a field by the DisplayName shown in its name cell (row order follows
  // object_inspector's own Order-then-declaration sort, not any index a
  // test could assume).
  wish::ui_element_ptr find_table_value_widget(const wish::ui_element_ptr& object_inspector_elem,
      const std::string& display_name) const {
    if (!object_inspector_elem)
      return {};
    dynamic_ptr table = nth_child(dynamic_ptr{object_inspector_elem}, 0);
    if (!table || table->as<bison::key_t>(dynamic::CLASS) != "Table"_key)
      return {};
    auto* rows_f = table->findField<dynamic_ptr>("children"_key);
    if (!rows_f || !*rows_f)
      return {};
    dynamic_ptr result{nullptr};
    (*rows_f)->forEach([&](bison::key_t k, const field& f) {
      if (result || !f.is<dynamic_ptr>())
        return;
      auto row = f.as<dynamic_ptr>();
      if (!row || row->as<bison::key_t>(dynamic::CLASS) != "TableRow"_key)
        return;
      auto name = nth_child(row, 0);
      if (name && name->get_as<std::string>("text"_key, "") == display_name)
        result = nth_child(row, 1);
    });
    return result ? wish::ui_element_ptr{std::static_pointer_cast<wish::ui_element>(result)} : wish::ui_element_ptr{};
  }

  wish::ui_element_ptr find_object_field_widget(const std::string& display_name) const {
    return find_table_value_widget(find_element("vbox.sections.object.fields"), display_name);
  }

  wish::ui_element_ptr find_component_field_widget(bison::key_t component_class, const std::string& display_name) const {
    return find_table_value_widget(
        find_element("vbox.sections.c" + std::to_string(component_class.id) + ".fields"), display_name);
  }

  wish::ui_element_ptr find_material_field_widget(bison::key_t component_class, const std::string& display_name) const {
    return find_table_value_widget(
        find_element("vbox.sections.material.matfields"), display_name);
  }

  // Hand-built rows object_inspector can't produce generically (animation
  // combo, ParticleCurve fields, the material "image" drop row) keep the
  // pre-existing ".fieldN"/".matparamN"/".mattexN" convention -- located by
  // their own "label" field (not a Table Name cell), matching how they were
  // always found before object_inspector existed.
  std::string find_hand_built_field_path(bison::key_t component_class, const std::string& expected_label) const {
    std::string prefix = root_ + ".vbox.sections.c" + std::to_string(component_class.id) + ".field";
    for (const auto& [path, elem] : ctx_->ui_objects) {
      if (path.rfind(prefix, 0) != 0 || path.find(".value") != std::string::npos || !elem)
        continue;
      if (elem->get_as<std::string>("label"_key, "") == expected_label)
        return path.substr(root_.size() + 1);
      // An asset slot: its caption Label (".caption") names the sibling target.
      static const std::string kCaption = ".caption";
      if (path.size() > kCaption.size() && path.compare(path.size() - kCaption.size(), kCaption.size(), kCaption) == 0 &&
          elem->get_as<std::string>("text"_key, "") == expected_label)
        return path.substr(root_.size() + 1, path.size() - root_.size() - 1 - kCaption.size());
    }
    return {};
  }

  // Creates an object named @p name with a MaterialComponent pointing at a
  // freshly `asset_manager->load()`-ed material_asset named @p material_name
  // (never waited-on -- material_asset::load_contents() is the base no-op
  // "false" default, per asset::load_contents()'s doc comment, so its
  // "state" never leaves "loading"; MaterialComponent::resolved_material()/
  // this feature's own resolved_shader() don't care about "state", only
  // find()-ability, matching test_transform_gizmo.cpp's identical setup
  // pattern). Returns the loaded material_asset for direct field setup.
  struct material_object {
    genie::object_ref ref;
    genie::material_asset* material = nullptr;
  };

  material_object create_object_with_material(const std::string& name, const std::string& material_name) {
    auto ref = create_object(name);
    ctx_->editor_manager->execute(*ctx_, std::make_unique<genie::add_component_command>(ref, "MaterialComponent"_key));
    auto* obj = genie::resolve_object(*ctx_, ref);
    auto* comp = dynamic_cast<genie::material_component*>(obj->find_component("MaterialComponent"_key));
    comp->set_material_name(material_name);
    auto* mat =
        dynamic_cast<genie::material_asset*>(ctx_->asset_manager->load(material_name, "MaterialAsset"_key).get());
    return {ref, mat};
  }

  // Writes a loadable material file under the sandbox, picks it as an asset
  // (the Assets panel's click) and waits for the Inspector to show it.
  genie::material_asset* open_material(const std::string& path) {
    auto file = ctx_->resource_dir / path;
    std::filesystem::create_directories(file.parent_path());
    genie::test::write_baked_material(file, R"({"image": "", "color": [1.0, 1.0, 1.0, 1.0], "shader_name": ""})");
    ctx_->editor_manager->select_asset("MaterialAsset", path);
    for (int i = 0; i < 100; ++i) {
      pump();
      if (find_element("vbox.sections.material.matfields"))
        break;
      std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    return dynamic_cast<genie::material_asset*>(ctx_->asset_manager->find(path, "MaterialAsset"_key).get());
  }

  // Labels of the enabled "Add Component" menu items (attached classes
  // are listed disabled).
  std::vector<std::string> add_combo_items() const {
    std::vector<std::string> out;
    const std::string prefix = root_ + ".vbox.add.cat";
    for (auto& [path, elem] : ctx_->ui_objects)
      if (path.rfind(prefix, 0) == 0 && path.find(".item") != std::string::npos &&
          elem->get_as<bool>("enabled"_key, true))
        out.push_back(elem->get_as<std::string>("label"_key, ""));
    std::sort(out.begin(), out.end());
    return out;
  }

  // Path (relative to the window root) of the Add Component item @p label.
  std::string add_item_path(const std::string& label) const {
    const std::string prefix = root_ + ".vbox.add.cat";
    for (auto& [path, elem] : ctx_->ui_objects)
      if (path.rfind(prefix, 0) == 0 && path.find(".item") != std::string::npos &&
          elem->get_as<std::string>("label"_key, "") == label)
        return path.substr(root_.size() + 1);
    return {};
  }

  std::string name_value() const {
    auto e = find_element("vbox.title.name");
    return e ? e->get_as<std::string>("value"_key, "") : std::string{};
  }

  void fire(const std::string& widget_path, bison::key_t event_name, dynamic payload = dynamic{}) {
    fire_id(widget_id(widget_path), event_name, std::move(payload));
  }

  void fire_on(const wish::ui_element_ptr& elem, bison::key_t event_name, dynamic payload = dynamic{}) {
    ASSERT_TRUE(elem);
    fire_id(elem->as<bison::key_t>("__wish_id"_key), event_name, std::move(payload));
  }

  void fire_id(bison::key_t id, bison::key_t event_name, dynamic payload) {
    auto h = ctx_->top_level_handlers.find(root_);
    ASSERT_NE(h, ctx_->top_level_handlers.end());
    h->second->on_event(id, event_name, std::move(payload));
  }

  // Drains editor_manager's enqueued events through the window's own
  // on_event()-triggered dispatch(), since (like hierarchy_window)
  // InspectorWindow only dispatches as a side effect of one of its own
  // widget events firing -- see spec/09_editor/DESIGN.md's "Event delivery is
  // enqueue-only" section. The header Label's own widget_id with a bogus event
  // name matches no routing branch, so this is a pure pump with no side effect
  // of its own.
  void pump() {
    fire("vbox.header", "noop"_key);
  }

  std::optional<proxy_t> proxy_;
  std::string root_;
};

} // namespace

// ── Layout ────────────────────────────────────────────────────────────────────

TEST_F(InspectorWindowTest, InstantiationBuildsExpectedWindowTree) {
  EXPECT_TRUE(ctx_->ui_objects.count(root_ + ".vbox.header"));
  EXPECT_TRUE(ctx_->ui_objects.count(root_ + ".vbox.sections"));
  EXPECT_TRUE(ctx_->ui_objects.count(root_ + ".vbox.title.name"));
  EXPECT_TRUE(ctx_->ui_objects.count(root_ + ".vbox.title.menu"));
  EXPECT_TRUE(ctx_->ui_objects.count(root_ + ".vbox.add"));
}

TEST_F(InspectorWindowTest, SeveralSelectedObjectsShowOnlyAMessage) {
  ctx_->editor_manager->set_selection(
      {genie::object_ref{"Demo"_key, "one"_key}, genie::object_ref{"Demo"_key, "two"_key}});
  ctx_->event_manager->dispatch({"on_editor_select_object"_key});
  EXPECT_EQ(header_text(), "2 objects selected. Select a single object to edit it.");
  EXPECT_EQ(section_count(), 0u);
  EXPECT_FALSE(find_element("vbox.title")->get_as<bool>("visible"_key, true));
}

TEST_F(InspectorWindowTest, NoSelectionShowsPlaceholderHeaderAndEmptySections) {
  EXPECT_EQ(header_text(), "No object selected.");
  EXPECT_EQ(section_count(), 0u);
}

// ── Selection -> component sections ──────────────────────────────────────────

TEST_F(InspectorWindowTest, SelectingAnObjectWithNoComponentsShowsAnEmptySectionList) {
  auto ref = create_object("Empty");
  ctx_->editor_manager->select(ref);
  pump();

  EXPECT_EQ(name_value(), "Empty");
  EXPECT_EQ(header_text().rfind("Object  |  #", 0), 0u) << header_text();
  EXPECT_TRUE(find_element("vbox.title")->get_as<bool>("visible"_key, false));
  EXPECT_EQ(component_section_count(), 0u);
}

TEST_F(InspectorWindowTest, SelectingAnObjectWithAComponentShowsItsSection) {
  auto ref = create_object("A");
  ctx_->editor_manager->execute(*ctx_, std::make_unique<genie::add_component_command>(ref, "PoseComponent"_key));
  ctx_->editor_manager->select(ref);
  pump();

  ASSERT_EQ(component_section_count(), 1u);
  auto section = find_element("vbox.sections.c" + std::to_string(bison::key_t{"PoseComponent"_key}.id));
  ASSERT_TRUE(section);
  // A collapsible section of the real CollapsingHeader type (wish's render
  // function static_casts to it), titled and iconed by the class.
  EXPECT_NE(dynamic_cast<wish::ui_collapsing_header*>(section.get()), nullptr);
  EXPECT_EQ(section->get_as<std::string>("label"_key, ""), "Pose Component");
  EXPECT_EQ(section->get_as<std::string>("icon"_key, ""), genie::genie_icon("pose"));
  EXPECT_TRUE(section->get_as<bool>("menu_button"_key, false));

  auto remove_item = find_element(
      "vbox.sections.c" + std::to_string(bison::key_t{"PoseComponent"_key}.id) + ".menu.remove");
  ASSERT_TRUE(remove_item);
  EXPECT_EQ(remove_item->get_as<std::string>("label"_key, ""), "Remove Component");
  EXPECT_EQ(remove_item->class_key(), "MenuItem"_key);

  // "position" -- a vec2 field, rendered as X/Y drag fields (DragFloatN),
  // initialized to the registered default ({0, 0}). Its name is in the
  // Table's own Name cell, not the widget's own "label".
  auto field = find_component_field_widget("PoseComponent"_key, "Position");
  ASSERT_TRUE(field);
  EXPECT_EQ(field->as<bison::key_t>(dynamic::CLASS), "DragFloatN"_key);
  EXPECT_EQ(field->get_as<std::vector<float>>("value"_key, {}), (std::vector<float>{0.0f, 0.0f}));
}

// ── ParticleCurve-tagged fields (milestone (g), spec/19_particles/DESIGN.md)
//
// frame_curve/tint_curve are tagged Hidden (particle_emitter_component.cpp)
// so object_inspector skips them; the Inspector still hand-builds a
// CurveEditor row for each (build_particle_curve_row()), at the same
// ".fieldN" paths these tests always used.

TEST_F(InspectorWindowTest, ParticleCurveFieldsGetStampedAsCurveEditorNotInputText) {
  auto ref = create_object("A");
  ctx_->editor_manager->execute(
      *ctx_, std::make_unique<genie::add_component_command>(ref, "ParticleEmitterComponent"_key));
  ctx_->editor_manager->select(ref);
  pump();

  auto frame_curve_path = find_hand_built_field_path("ParticleEmitterComponent"_key, "Frame Curve");
  ASSERT_FALSE(frame_curve_path.empty());
  auto frame_curve_widget = find_element(frame_curve_path);
  ASSERT_TRUE(frame_curve_widget);
  EXPECT_EQ(frame_curve_widget->get_as<bison::key_t>(dynamic::CLASS, bison::key_t{}), "CurveEditor"_key);
  EXPECT_EQ(frame_curve_widget->get_as<int32_t>("value_components"_key, 0), 1);
  EXPECT_EQ(frame_curve_widget->get_as<int32_t>("stride"_key, 0), 2);
  EXPECT_EQ(frame_curve_widget->get_as<bison::key_t>("interpolation"_key, bison::key_t{}), "Step"_key);
  EXPECT_FLOAT_EQ(frame_curve_widget->get_as<float>("domain_max"_key, 0.0f), 5.0f);
  EXPECT_FLOAT_EQ(frame_curve_widget->get_as<float>("value_min"_key, -1.0f), 0.0f);
  EXPECT_FLOAT_EQ(frame_curve_widget->get_as<float>("value_max"_key, 0.0f), 16.0f);
  EXPECT_EQ(
      frame_curve_widget->get_as<bison::key_t>("target_component_class"_key, bison::key_t{}),
      "ParticleEmitterComponent"_key);
  EXPECT_EQ(frame_curve_widget->get_as<bison::key_t>("target_field"_key, bison::key_t{}), "frame_curve"_key);
  EXPECT_TRUE(frame_curve_widget->get_as<std::vector<float>>("keyframes"_key, {}).empty()); // default is empty.

  auto tint_curve_path = find_hand_built_field_path("ParticleEmitterComponent"_key, "Tint Curve");
  ASSERT_FALSE(tint_curve_path.empty());
  auto tint_curve_widget = find_element(tint_curve_path);
  ASSERT_TRUE(tint_curve_widget);
  EXPECT_EQ(tint_curve_widget->get_as<bison::key_t>(dynamic::CLASS, bison::key_t{}), "CurveEditor"_key);
  EXPECT_EQ(tint_curve_widget->get_as<int32_t>("value_components"_key, 0), 4);
  EXPECT_EQ(tint_curve_widget->get_as<int32_t>("stride"_key, 0), 5);
  EXPECT_EQ(tint_curve_widget->get_as<bison::key_t>("interpolation"_key, bison::key_t{}), "Linear"_key);
  EXPECT_FLOAT_EQ(tint_curve_widget->get_as<float>("value_max"_key, 0.0f), 1.0f);
}

TEST_F(InspectorWindowTest, ParticleCurveFieldReflectsTheComponentsCurrentKeyframes) {
  auto ref = create_object("A");
  ctx_->editor_manager->execute(
      *ctx_, std::make_unique<genie::add_component_command>(ref, "ParticleEmitterComponent"_key));
  auto* obj = genie::resolve_object(*ctx_, ref);
  ASSERT_NE(obj, nullptr);
  auto* comp = dynamic_cast<genie::particle_emitter_component*>(obj->find_component("ParticleEmitterComponent"_key));
  ASSERT_NE(comp, nullptr);
  (*comp)["frame_curve"_key] = std::vector<float>{0.0f, 1.0f, 2.0f, 3.0f};

  ctx_->editor_manager->select(ref);
  pump();

  auto frame_curve_path = find_hand_built_field_path("ParticleEmitterComponent"_key, "Frame Curve");
  ASSERT_FALSE(frame_curve_path.empty());
  auto widget = find_element(frame_curve_path);
  ASSERT_TRUE(widget);
  EXPECT_EQ(widget->get_as<std::vector<float>>("keyframes"_key, {}), (std::vector<float>{0.0f, 1.0f, 2.0f, 3.0f}));
}

// ── Object's own class + fields section ──────────────────────────────────────

TEST_F(InspectorWindowTest, BaseObjectShowsClassAndNameInTheHeaderWithNoObjectSection) {
  auto ref = create_object("A");
  ctx_->editor_manager->select(ref);
  pump();

  // A plain Object has no fields beyond name/id, both in the header.
  EXPECT_FALSE(find_element("vbox.sections.object"));
  EXPECT_EQ(name_value(), "A");
  EXPECT_NE(header_text().find("Object"), std::string::npos);
  EXPECT_EQ(find_element("vbox.title.icon")->get_as<std::string>("src"_key, ""), genie::genie_icon("object"));
}

TEST_F(InspectorWindowTest, ObjectSectionShowsARegisteredSubclassesOwnClassAndInheritedPlusOwnFields) {
  register_test_widget_object();
  auto cmd = std::make_unique<genie::create_object_command>(
      "Demo"_key, "L"_key, std::nullopt, bison::key_t{"w"}, "Widget", "TestWidgetObject"_key);
  auto* raw = cmd.get();
  ctx_->editor_manager->execute(*ctx_, std::move(cmd));
  ctx_->editor_manager->select(genie::object_ref{"Demo"_key, raw->created_id()});
  pump();

  auto section = find_element("vbox.sections.object");
  ASSERT_TRUE(section);
  EXPECT_EQ(section->get_as<std::string>("label"_key, ""), "Test Widget");
  EXPECT_NE(header_text().find("Test Widget"), std::string::npos);

  // The base object's name/id live in the header, not the table...
  EXPECT_FALSE(find_object_field_widget("Name"));

  // ...while the subclass's own added field is in its section.
  auto charge_field = find_object_field_widget("Charge");
  ASSERT_TRUE(charge_field);
  EXPECT_EQ(charge_field->get_as<int32_t>("value"_key, -1), 5);
}

TEST_F(InspectorWindowTest, EditingTheObjectsOwnNameFieldGoesThroughSetFieldCommandWithNoComponent) {
  auto ref = create_object("Old");
  ctx_->editor_manager->select(ref);
  pump();

  dynamic payload;
  payload["value"_key] = std::string{"New"};
  fire("vbox.title.name", "changed"_key, std::move(payload));

  auto* obj = genie::resolve_object(*ctx_, ref);
  ASSERT_NE(obj, nullptr);
  EXPECT_EQ(obj->get_as<std::string>("name"_key, ""), "New");

  ASSERT_TRUE(ctx_->editor_manager->undo(*ctx_));
  EXPECT_EQ(obj->get_as<std::string>("name"_key, ""), "Old");
}

// ── One gesture, one history entry (spec/29_undo_history section 6) ─────────

TEST_F(InspectorWindowTest, TypingANameIsOneRenameEntry) {
  auto ref = create_object("A");
  ctx_->editor_manager->select(ref);
  pump();
  const size_t depth = ctx_->editor_manager->undo_depth();
  for (const char* text : {"T", "To", "Tor", "Torch"}) {
    dynamic payload;
    payload["value"_key] = std::string{text};
    fire("vbox.title.name", "changed"_key, std::move(payload));
  }
  EXPECT_EQ(ctx_->editor_manager->undo_depth(), depth + 1);
  EXPECT_EQ(ctx_->editor_manager->undo_description(), "Rename \"A\" to \"Torch\"");
  ASSERT_TRUE(ctx_->editor_manager->undo(*ctx_));
  EXPECT_EQ(genie::resolve_object(*ctx_, ref)->get_as<std::string>("name"_key, ""), "A");
}

TEST_F(InspectorWindowTest, DraggingOneFieldIsOneEntryAndAnotherFieldIsANewOne) {
  auto ref = create_object("A");
  ctx_->editor_manager->execute(*ctx_, std::make_unique<genie::add_component_command>(ref, "PoseComponent"_key));
  ctx_->editor_manager->select(ref);
  pump();
  const size_t depth = ctx_->editor_manager->undo_depth();
  auto position = find_component_field_widget("PoseComponent"_key, "Position");
  ASSERT_TRUE(position);
  for (const char* text : {"1, 0", "2, 0", "3, 0"}) {
    dynamic payload;
    payload["value"_key] = std::string{text};
    fire_on(position, "changed"_key, std::move(payload));
  }
  EXPECT_EQ(ctx_->editor_manager->undo_depth(), depth + 1);
  auto scale = find_component_field_widget("PoseComponent"_key, "Scale");
  ASSERT_TRUE(scale);
  dynamic payload;
  payload["value"_key] = std::string{"2, 2"};
  fire_on(scale, "changed"_key, std::move(payload));
  EXPECT_EQ(ctx_->editor_manager->undo_depth(), depth + 2);
}

// ── Fields stay visible across a rebuild ─────────────────────────────────────

TEST_F(InspectorWindowTest, FieldsStayVisibleAfterAFieldEditRebuild) {
  // Component sections have no collapse/expand state (see
  // spec/09_editor/DESIGN.md's "Component sections have no collapse/expand"
  // section) -- every field is always shown, so a full sections rebuild
  // (e.g. the one triggered by editing a field) must never make an
  // unrelated field disappear.
  auto ref = create_object("A");
  ctx_->editor_manager->execute(*ctx_, std::make_unique<genie::add_component_command>(ref, "PoseComponent"_key));
  ctx_->editor_manager->select(ref);
  pump();

  auto field = find_component_field_widget("PoseComponent"_key, "Position");
  ASSERT_TRUE(field);
  dynamic value_payload;
  value_payload["value"_key] = std::string{"3.0, 4.0"};
  fire_on(field, "changed"_key, std::move(value_payload));

  EXPECT_TRUE(find_component_field_widget("PoseComponent"_key, "Position"));
  EXPECT_TRUE(find_component_field_widget("PoseComponent"_key, "Rotation"));
  auto remove_item = find_element(
      "vbox.sections.c" + std::to_string(bison::key_t{"PoseComponent"_key}.id) + ".menu.remove");
  EXPECT_TRUE(remove_item);
}

// ── Editing a field ───────────────────────────────────────────────────────────

TEST_F(InspectorWindowTest, EditingAFieldKeepsItsWidgetSoTheTextBoxKeepsFocus) {
  auto ref = create_object("A");
  ctx_->editor_manager->execute(*ctx_, std::make_unique<genie::add_component_command>(ref, "TextComponent"_key));
  ctx_->editor_manager->select(ref);
  pump();

  auto field = find_component_field_widget("TextComponent"_key, "Text");
  ASSERT_TRUE(field);

  // Every keystroke commits an edit; rebuilding the widgets would drop the
  // keyboard focus after the first character.
  dynamic payload;
  payload["value"_key] = std::string{"h"};
  fire_on(field, "changed"_key, std::move(payload));
  EXPECT_EQ(find_component_field_widget("TextComponent"_key, "Text"), field);

  auto* obj = genie::resolve_object(*ctx_, ref);
  EXPECT_EQ(obj->find_component("TextComponent"_key)->get_as<std::string>("text"_key, ""), "h");

  // Other changes (a selection change) still rebuild.
  ctx_->editor_manager->select(ref);
  pump();
  EXPECT_NE(find_component_field_widget("TextComponent"_key, "Text"), field);
}

TEST_F(InspectorWindowTest, AssetReferenceFieldsGetADropSlotNotATextRow) {
  auto ref = create_object("A");
  ctx_->editor_manager->execute(*ctx_, std::make_unique<genie::add_component_command>(ref, "TextComponent"_key));
  ctx_->editor_manager->select(ref);
  pump();

  EXPECT_FALSE(find_component_field_widget("TextComponent"_key, "Font")); // no free-text row
  const std::string slot = "vbox.sections.c" + std::to_string(bison::key_t{"TextComponent"_key}.id) + ".ref0";
  ASSERT_TRUE(find_element(slot));

  auto font_name = [&] {
    return genie::resolve_object(*ctx_, ref)->find_component("TextComponent"_key)->get_as<std::string>("font_name"_key, "");
  };
  dynamic wrong;
  wrong["payload"_key] = std::string{"TextureAsset|textures/a.png"};
  fire(slot, "dropped"_key, std::move(wrong));
  EXPECT_EQ(font_name(), "");

  std::filesystem::create_directories(ctx_->resource_dir / "fonts");
  std::ofstream(ctx_->resource_dir / "fonts/f.ttf", std::ios::binary) << std::string("\0\1\0\0", 4);
  dynamic payload;
  payload["payload"_key] = std::string{"FontAsset|fonts/f.ttf"};
  fire(slot, "dropped"_key, std::move(payload));
  EXPECT_EQ(font_name(), "fonts/f.ttf");

  ASSERT_TRUE(ctx_->editor_manager->undo(*ctx_));
  EXPECT_EQ(font_name(), "");
}

TEST_F(InspectorWindowTest, EditingAFieldGoesThroughSetFieldCommandAndUpdatesTheLiveComponent) {
  auto ref = create_object("A");
  ctx_->editor_manager->execute(*ctx_, std::make_unique<genie::add_component_command>(ref, "PoseComponent"_key));
  ctx_->editor_manager->select(ref);
  pump();

  auto field = find_component_field_widget("PoseComponent"_key, "Position");
  ASSERT_TRUE(field);

  bool could_undo_before = ctx_->editor_manager->can_undo();
  ASSERT_TRUE(could_undo_before); // create_object + add_component already pushed two entries.

  dynamic payload;
  payload["value"_key] = std::string{"5.0, 0.0"};
  fire_on(field, "changed"_key, std::move(payload));

  auto* obj = genie::resolve_object(*ctx_, ref);
  ASSERT_NE(obj, nullptr);
  auto* comp = dynamic_cast<genie::pose_component*>(obj->find_component("PoseComponent"_key));
  ASSERT_NE(comp, nullptr);
  genie::vec2 position = static_cast<genie::vec2>(genie::vec2_field_view((*comp)["position"_key]));
  EXPECT_FLOAT_EQ(position.x, 5.0f);

  // undo() reverses the field edit (the most recent command), not the
  // add_component that preceded it.
  ASSERT_TRUE(ctx_->editor_manager->undo(*ctx_));
  position = static_cast<genie::vec2>(genie::vec2_field_view((*comp)["position"_key]));
  EXPECT_FLOAT_EQ(position.x, 0.0f);
  EXPECT_NE(obj->find_component("PoseComponent"_key), nullptr); // add_component is still on the undo stack.
}

// ── Add/remove component ─────────────────────────────────────────────────────

TEST_F(InspectorWindowTest, AddComponentComboExcludesAlreadyAttachedClasses) {
  auto ref = create_object("A");
  ctx_->editor_manager->execute(*ctx_, std::make_unique<genie::add_component_command>(ref, "PoseComponent"_key));
  ctx_->editor_manager->select(ref);
  pump();

  auto items = add_combo_items();
  EXPECT_EQ(
      std::find(items.begin(), items.end(), "Pose Component"), items.end());
  EXPECT_NE(std::find(items.begin(), items.end(), "Mesh Component"), items.end());
  EXPECT_NE(std::find(items.begin(), items.end(), "Material Component"), items.end());
  EXPECT_NE(std::find(items.begin(), items.end(), "Light Component"), items.end());
}

TEST_F(InspectorWindowTest, ClickingAddComponentAttachesTheSelectedClassThroughEditorManager) {
  auto ref = create_object("A");
  ctx_->editor_manager->select(ref);
  pump();

  auto items = add_combo_items();
  ASSERT_FALSE(items.empty());
  std::string item = add_item_path("Pose Component");
  ASSERT_FALSE(item.empty());

  ASSERT_EQ(component_section_count(), 0u);
  fire(item, "clicked"_key);
  ASSERT_EQ(component_section_count(), 1u);
  // Attached now: listed disabled.
  auto after = add_combo_items();
  EXPECT_EQ(std::find(after.begin(), after.end(), "Pose Component"), after.end());

  // Proves the add went through editor_manager's command queue (not a
  // direct field write): undoing reverses just the add, leaving the object
  // itself (created by an earlier, separate command) intact.
  auto* obj = genie::resolve_object(*ctx_, ref);
  ASSERT_NE(obj, nullptr);
  ASSERT_TRUE(ctx_->editor_manager->undo(*ctx_));
  pump();
  EXPECT_EQ(component_section_count(), 0u);
  EXPECT_NE(genie::resolve_object(*ctx_, ref), nullptr);
}

TEST_F(InspectorWindowTest, RemoveComponentButtonDetachesItAndUndoRestoresIt) {
  auto ref = create_object("A");
  ctx_->editor_manager->execute(*ctx_, std::make_unique<genie::add_component_command>(ref, "PoseComponent"_key));
  ctx_->editor_manager->select(ref);
  pump();
  ASSERT_EQ(component_section_count(), 1u);

  std::string remove_path =
      "vbox.sections.c" + std::to_string(bison::key_t{"PoseComponent"_key}.id) + ".menu.remove";
  fire(remove_path, "clicked"_key);

  auto* obj = genie::resolve_object(*ctx_, ref);
  ASSERT_NE(obj, nullptr);
  EXPECT_EQ(obj->find_component("PoseComponent"_key), nullptr);
  EXPECT_EQ(component_section_count(), 0u);

  ASSERT_TRUE(ctx_->editor_manager->undo(*ctx_));
  pump();
  EXPECT_NE(obj->find_component("PoseComponent"_key), nullptr);
  EXPECT_EQ(component_section_count(), 1u);
}

// ── Header row, section collapse, rename ─────────────────────────────────────

TEST_F(InspectorWindowTest, CollapsedSectionStaysCollapsedAcrossRebuilds) {
  auto ref = create_object("A");
  ctx_->editor_manager->execute(*ctx_, std::make_unique<genie::add_component_command>(ref, "PoseComponent"_key));
  ctx_->editor_manager->select(ref);
  pump();
  std::string section = "vbox.sections.c" + std::to_string(bison::key_t{"PoseComponent"_key}.id);
  dynamic closed;
  closed["open"_key] = false;
  fire(section, "toggled"_key, std::move(closed));
  // A rebuild (here: re-selecting) recreates every section; the user's
  // collapse survives it.
  ctx_->editor_manager->select(ref);
  pump();
  EXPECT_FALSE(find_element(section)->get_as<bool>("open"_key, true));
}

TEST_F(InspectorWindowTest, RenameRequestFocusesTheNameField) {
  auto ref = create_object("A");
  ctx_->editor_manager->select(ref);
  pump();
  int32_t before = find_element("vbox.title.name")->get_as<int32_t>("focus_request"_key, 0);
  ctx_->editor_manager->request_rename();
  pump();
  EXPECT_EQ(find_element("vbox.title.name")->get_as<int32_t>("focus_request"_key, 0), before + 1);
}

TEST_F(InspectorWindowTest, ObjectMenuDuplicatesAndDeletes) {
  auto ref = create_object("A");
  ctx_->editor_manager->select(ref);
  pump();
  fire("vbox.title.menu.duplicate", "clicked"_key);
  auto clone = ctx_->editor_manager->current_selection();
  ASSERT_TRUE(clone);
  EXPECT_NE(clone->object_id, ref.object_id);
  EXPECT_EQ(name_value(), "A (1)");
  fire("vbox.title.menu.delete", "clicked"_key);
  EXPECT_EQ(genie::resolve_object(*ctx_, *clone), nullptr);
  EXPECT_FALSE(ctx_->editor_manager->current_selection());
}

TEST_F(InspectorWindowTest, PoseFieldsAreOrderedWithVectorAndAngleEditors) {
  auto ref = create_object("A");
  ctx_->editor_manager->execute(*ctx_, std::make_unique<genie::add_component_command>(ref, "PoseComponent"_key));
  ctx_->editor_manager->select(ref);
  pump();
  auto position = find_component_field_widget("PoseComponent"_key, "Position");
  ASSERT_TRUE(position);
  EXPECT_EQ(position->class_key(), "DragFloatN"_key);
  auto rotation = find_component_field_widget("PoseComponent"_key, "Rotation");
  ASSERT_TRUE(rotation);
  EXPECT_EQ(rotation->class_key(), "DragFloat"_key) << "edited in degrees";
}

// The Inspector shows rotation in degrees; the stored value must be radians.
TEST_F(InspectorWindowTest, EditingRotationInDegreesStoresRadians) {
  auto ref = create_object("A");
  ctx_->editor_manager->execute(*ctx_, std::make_unique<genie::add_component_command>(ref, "PoseComponent"_key));
  ctx_->editor_manager->select(ref);
  pump();
  auto rotation = find_component_field_widget("PoseComponent"_key, "Rotation");
  ASSERT_TRUE(rotation);
  dynamic payload;
  payload["value"_key] = 90.0f;
  fire_on(rotation, "changed"_key, std::move(payload));
  auto* pose = genie::resolve_object(*ctx_, ref)->find_component("PoseComponent"_key);
  ASSERT_NE(pose, nullptr);
  EXPECT_NEAR(pose->get_as<float>("rotation"_key, 0.0f), 1.5707964f, 1e-4f);
}

// Components built through instantiate() (the demo client, RMI, scripts) do not
// necessarily carry the prototype's attributes on their own fields; the degree
// conversion must not depend on them.
TEST_F(InspectorWindowTest, RotationDegreesConvertForAnInstantiatedComponent) {
  auto ref = create_object("A");
  auto* obj = genie::resolve_object(*ctx_, ref);
  ASSERT_NE(obj, nullptr);
  obj->set_component("PoseComponent"_key, dynamic::instantiate<genie::component>("genie"_key, "PoseComponent"_key));
  ctx_->editor_manager->select(ref);
  pump();
  auto rotation = find_component_field_widget("PoseComponent"_key, "Rotation");
  ASSERT_TRUE(rotation);
  dynamic payload;
  payload["value"_key] = 180.0f;
  fire_on(rotation, "changed"_key, std::move(payload));
  auto* pose = genie::resolve_object(*ctx_, ref)->find_component("PoseComponent"_key);
  EXPECT_NEAR(pose->get_as<float>("rotation"_key, 0.0f), 3.1415927f, 1e-4f);
}

TEST_F(InspectorWindowTest, FloatFieldsAreDragWidgetsConfiguredByReflection) {
  auto ref = create_object("A");
  ctx_->editor_manager->execute(*ctx_, std::make_unique<genie::add_component_command>(ref, "PoseComponent"_key));
  ctx_->editor_manager->execute(*ctx_, std::make_unique<genie::add_component_command>(ref, "TextComponent"_key));
  ctx_->editor_manager->select(ref);
  pump();
  auto depth = find_component_field_widget("PoseComponent"_key, "Depth");
  ASSERT_TRUE(depth);
  EXPECT_EQ(depth->class_key(), "DragFloat"_key);
  EXPECT_FLOAT_EQ(depth->get_as<float>("speed"_key, 0.0f), 0.1f); // Step(0.1)
  auto size = find_component_field_widget("TextComponent"_key, "Font Size");
  ASSERT_TRUE(size);
  EXPECT_EQ(size->class_key(), "DragFloat"_key);
  EXPECT_FLOAT_EQ(size->get_as<float>("max"_key, 0.0f), 10000.0f); // Range
  auto text = find_component_field_widget("TextComponent"_key, "Text");
  ASSERT_TRUE(text);
  EXPECT_TRUE(text->get_as<bool>("multiline"_key, false));
}

// ── Selection tracking (deselect / removed-elsewhere) ────────────────────────

TEST_F(InspectorWindowTest, ClearingSelectionResetsToThePlaceholder) {
  auto ref = create_object("A");
  ctx_->editor_manager->select(ref);
  pump();
  EXPECT_EQ(name_value(), "A");

  ctx_->editor_manager->clear_selection();
  pump();
  EXPECT_EQ(header_text(), "No object selected.");
  EXPECT_FALSE(find_element("vbox.title")->get_as<bool>("visible"_key, true));
  EXPECT_FALSE(find_element("vbox.add")->get_as<bool>("visible"_key, true));
  EXPECT_EQ(section_count(), 0u);
}

// ── Asset drop (dynamic_ptr fields + DropTarget attribute) ───────────────────

TEST_F(InspectorWindowTest, DroppingATextureOntoAnAssetReferenceFieldSetsItThroughSetFieldCommand) {
  register_test_drop_component();
  auto ref = create_object("A");
  ctx_->editor_manager->execute(*ctx_, std::make_unique<genie::add_component_command>(ref, "TestDropComponent"_key));
  ctx_->editor_manager->select(ref);
  pump();

  auto field = find_component_field_widget("TestDropComponent"_key, "Asset Ref");
  ASSERT_TRUE(field);
  EXPECT_EQ(field->as<bison::key_t>(dynamic::CLASS), "Button"_key);

  dynamic payload;
  payload["payload"_key] = std::string{"TextureAsset|textures/x.png"};
  fire_on(field, "dropped"_key, std::move(payload));

  auto* obj = genie::resolve_object(*ctx_, ref);
  ASSERT_NE(obj, nullptr);
  auto* comp = obj->find_component("TestDropComponent"_key);
  ASSERT_NE(comp, nullptr);

  auto loaded = ctx_->asset_manager->find("textures/x.png", "TextureAsset"_key);
  ASSERT_NE(loaded, nullptr);
  EXPECT_EQ((*comp)["asset_ref"_key].as<dynamic_ptr>().get(), static_cast<dynamic*>(loaded.get()));
}

TEST_F(InspectorWindowTest, UndoingAnAssetDropRestoresTheFieldsPriorValue) {
  register_test_drop_component();
  auto ref = create_object("A");
  ctx_->editor_manager->execute(*ctx_, std::make_unique<genie::add_component_command>(ref, "TestDropComponent"_key));
  ctx_->editor_manager->select(ref);
  pump();

  auto* obj = genie::resolve_object(*ctx_, ref);
  ASSERT_NE(obj, nullptr);
  auto* comp = obj->find_component("TestDropComponent"_key);
  ASSERT_NE(comp, nullptr);
  auto original = (*comp)["asset_ref"_key].as<dynamic_ptr>();

  auto field = find_component_field_widget("TestDropComponent"_key, "Asset Ref");
  ASSERT_TRUE(field);
  dynamic payload;
  payload["payload"_key] = std::string{"TextureAsset|textures/x.png"};
  fire_on(field, "dropped"_key, std::move(payload));
  ASSERT_NE((*comp)["asset_ref"_key].as<dynamic_ptr>().get(), original.get());

  ASSERT_TRUE(ctx_->editor_manager->undo(*ctx_));
  EXPECT_EQ((*comp)["asset_ref"_key].as<dynamic_ptr>().get(), original.get());
}

TEST_F(InspectorWindowTest, AnEmptyClassPayloadDoesNothing) {
  register_test_drop_component();
  auto ref = create_object("A");
  ctx_->editor_manager->execute(*ctx_, std::make_unique<genie::add_component_command>(ref, "TestDropComponent"_key));
  ctx_->editor_manager->select(ref);
  pump();
  bool could_undo_before = ctx_->editor_manager->can_undo();

  auto field = find_component_field_widget("TestDropComponent"_key, "Asset Ref");
  ASSERT_TRUE(field);
  dynamic payload;
  payload["payload"_key] = std::string{"|textures/x.png"}; // no class before '|' -- AssetWindow's
                                                            // convention for a non-image, non-
                                                            // assignable file (see
                                                            // spec/09_editor/DESIGN.md's
                                                            // "Thumbnails and drag payload").
  fire_on(field, "dropped"_key, std::move(payload));

  EXPECT_EQ(ctx_->editor_manager->can_undo(), could_undo_before);
}

TEST_F(InspectorWindowTest, DroppingOntoAFieldWithAnExistingValueReplacesIt) {
  register_test_drop_component();
  auto ref = create_object("A");
  ctx_->editor_manager->execute(*ctx_, std::make_unique<genie::add_component_command>(ref, "TestDropComponent"_key));
  ctx_->editor_manager->select(ref);
  pump();
  auto field = find_component_field_widget("TestDropComponent"_key, "Asset Ref");
  ASSERT_TRUE(field);

  dynamic payload_a;
  payload_a["payload"_key] = std::string{"TextureAsset|textures/a.png"};
  fire_on(field, "dropped"_key, std::move(payload_a));

  // The drop commits through editor_manager, which fires
  // "on_editor_scene_changed" and triggers a full section rebuild (see
  // FieldsStayVisibleAfterAFieldEditRebuild) -- object_inspector tears
  // down and re-stamps every row on each commit, so the widget captured
  // above is stale now. Re-resolve it before the second drop.
  field = find_component_field_widget("TestDropComponent"_key, "Asset Ref");
  ASSERT_TRUE(field);

  dynamic payload_b;
  payload_b["payload"_key] = std::string{"TextureAsset|textures/b.png"};
  fire_on(field, "dropped"_key, std::move(payload_b));

  auto* obj = genie::resolve_object(*ctx_, ref);
  ASSERT_NE(obj, nullptr);
  auto* comp = obj->find_component("TestDropComponent"_key);
  ASSERT_NE(comp, nullptr);

  auto loaded_b = ctx_->asset_manager->find("textures/b.png", "TextureAsset"_key);
  ASSERT_NE(loaded_b, nullptr);
  EXPECT_EQ((*comp)["asset_ref"_key].as<dynamic_ptr>().get(), static_cast<dynamic*>(loaded_b.get()));
}

// ── Material drilling (spec/09_editor/DESIGN.md's "Asset/material field
//    editing" section, closing the previously-open "Inspector never drills into
//    a referenced asset" gap)

TEST_F(InspectorWindowTest, AnAssignedAssetHasAnOpenButtonThatSelectsItInTheInspector) {
  auto created = create_object_with_material("A", "materials/hero.mat");
  ctx_->editor_manager->select(created.ref);
  pump();

  const std::string section = "vbox.sections.c" + std::to_string(bison::key_t{"MaterialComponent"_key}.id);
  // The material is no longer drawn inline under its component ...
  EXPECT_FALSE(find_element(section + ".material"));
  // ... a button beside the slot opens it as an asset instead.
  ASSERT_TRUE(find_element(section + ".ref0.open"));
  EXPECT_FALSE(ctx_->editor_manager->current_asset().has_value());
  fire(section + ".ref0.open", "clicked"_key);
  auto asset = ctx_->editor_manager->current_asset();
  ASSERT_TRUE(asset.has_value());
  EXPECT_EQ(asset->first, "MaterialAsset");
  EXPECT_EQ(asset->second, "materials/hero.mat");
}

TEST_F(InspectorWindowTest, PickingAnyAssetTypeShowsItsInfoInTheInspector) {
  ctx_->editor_manager->select_asset("FontAsset", "fonts/Karla-Regular.ttf");
  pump();
  auto info = find_element("vbox.sections.asset");
  ASSERT_TRUE(info);
  EXPECT_NE(info->get_as<std::string>("label"_key, "").find("fonts/Karla-Regular.ttf"), std::string::npos);
  EXPECT_NE(header_text().find("Font Asset"), std::string::npos);
}

TEST_F(InspectorWindowTest, EditingAMaterialFieldGoesThroughSetAssetFieldCommandAndUndoes) {
  auto* material = open_material("materials/hero.mat");
  ASSERT_NE(material, nullptr);

  auto field = find_material_field_widget("MaterialComponent"_key, "Color");
  ASSERT_TRUE(field);

  dynamic payload;
  payload["value"_key] = std::vector<float>{1.0f, 1.0f, 1.0f, 0.25f};
  fire_on(field, "changed"_key, std::move(payload));

  genie::color4 color = static_cast<genie::color4>(genie::color4_field_view((*material)["color"_key]));
  EXPECT_FLOAT_EQ(color.a, 0.25f);

  ASSERT_TRUE(ctx_->editor_manager->undo(*ctx_));
  color = static_cast<genie::color4>(genie::color4_field_view((*material)["color"_key]));
  EXPECT_FLOAT_EQ(color.a, 1.0f);
}

TEST_F(InspectorWindowTest, DroppingAShaderTileOntoTheMaterialShaderSlotAssignsItAndClears) {
  auto* material = open_material("materials/hero.mat");
  ASSERT_NE(material, nullptr);
  std::filesystem::create_directories(ctx_->resource_dir / "shaders");
  std::ofstream(ctx_->resource_dir / "shaders/toon.shader", std::ios::binary) << genie::test::baked_shader("{}");

  EXPECT_FALSE(find_material_field_widget("MaterialComponent"_key, "Shader")); // no text row
  const std::string slot = "vbox.sections.material.matshader";
  auto shader_name = [&] { return (*material)["shader_name"_key].as<std::string>(); };

  // Anything but a ShaderAsset tile is ignored.
  dynamic wrong;
  wrong["payload"_key] = std::string{"TextureAsset|textures/a.png"};
  fire(slot, "dropped"_key, std::move(wrong));
  EXPECT_EQ(shader_name(), "");

  dynamic payload;
  payload["payload"_key] = std::string{"ShaderAsset|shaders/toon.shader"};
  fire(slot, "dropped"_key, std::move(payload));
  EXPECT_EQ(shader_name(), "shaders/toon.shader");

  fire(slot + ".clear", "clicked"_key, dynamic{});
  EXPECT_EQ(shader_name(), "");

  ASSERT_TRUE(ctx_->editor_manager->undo(*ctx_));
  EXPECT_EQ(shader_name(), "shaders/toon.shader");
  ASSERT_TRUE(ctx_->editor_manager->undo(*ctx_));
  EXPECT_EQ(shader_name(), "");
}

TEST_F(InspectorWindowTest, DroppingAMatTileOntoTheMaterialSlotAssignsItAndUndoes) {
  auto created = create_object_with_material("A", "materials/hero.mat");
  ctx_->editor_manager->select(created.ref);
  pump();

  const std::string slot = "vbox.sections.c" + std::to_string(bison::key_t{"MaterialComponent"_key}.id) + ".ref0";
  auto material_name = [&] {
    auto* obj = genie::resolve_object(*ctx_, created.ref);
    return obj->find_component("MaterialComponent"_key)->get_as<std::string>("material_name"_key, "");
  };

  // Anything but a MaterialAsset tile is ignored.
  dynamic wrong;
  wrong["payload"_key] = std::string{"TextureAsset|textures/a.png"};
  fire(slot, "dropped"_key, std::move(wrong));
  EXPECT_EQ(material_name(), "materials/hero.mat");

  dynamic payload;
  payload["payload"_key] = std::string{"MaterialAsset|materials/other.mat"};
  fire(slot, "dropped"_key, std::move(payload));
  EXPECT_EQ(material_name(), "materials/other.mat");

  ASSERT_TRUE(ctx_->editor_manager->undo(*ctx_));
  EXPECT_EQ(material_name(), "materials/hero.mat");
}

TEST_F(InspectorWindowTest, EditingAMaterialRewritesItsMatFile) {
  auto* material = open_material("materials/hero.mat");
  ASSERT_NE(material, nullptr);

  auto field_path = std::string{"vbox.sections.material.field0"};
  ASSERT_FALSE(field_path.empty());
  dynamic payload;
  payload["payload"_key] = std::string{"AtlasImage|textures/hero.atlas#chair"};
  fire(field_path, "dropped"_key, std::move(payload));

  std::ifstream in(ctx_->resource_dir / "materials/hero.mat");
  std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  EXPECT_NE(text.find("textures/hero.atlas#chair"), std::string::npos) << text;
}

TEST_F(InspectorWindowTest, EditingAMaterialRewritesItsSourceAndRerunsTheToolchain) {
  // With a source directory the edit lands in the .material source, and the
  // baked .mat is regenerated from it by the "material" toolchain.
  auto source_dir = std::filesystem::temp_directory_path() / "genie_inspector_material_src";
  std::filesystem::remove_all(source_dir);
  ctx_->asset_manager->set_source_dir(source_dir);

  auto* material = open_material("materials/hero.mat");
  ASSERT_NE(material, nullptr);

  auto field_path = std::string{"vbox.sections.material.field0"};
  ASSERT_FALSE(field_path.empty());
  dynamic payload;
  payload["payload"_key] = std::string{"AtlasImage|textures/hero.atlas#chair"};
  fire(field_path, "dropped"_key, std::move(payload));

  auto read = [](const std::filesystem::path& p) {
    std::ifstream in(p);
    return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  };
  EXPECT_NE(read(source_dir / "materials/hero.material").find("hero.atlas#chair"), std::string::npos);
  EXPECT_TRUE(std::filesystem::exists(source_dir / "materials/hero.meta"));
  EXPECT_NE(read(ctx_->resource_dir / "materials/hero.mat").find("hero.atlas#chair"), std::string::npos);

  ASSERT_TRUE(ctx_->editor_manager->undo(*ctx_));
  EXPECT_EQ(read(source_dir / "materials/hero.material").find("hero.atlas#chair"), std::string::npos);
  EXPECT_EQ(read(ctx_->resource_dir / "materials/hero.mat").find("hero.atlas#chair"), std::string::npos);
  std::filesystem::remove_all(source_dir);
}

TEST_F(InspectorWindowTest, SelectingAMaterialAssetShowsItsParameters) {
  auto file = ctx_->resource_dir / "materials/pick.mat";
  std::filesystem::create_directories(file.parent_path());
  genie::test::write_baked_material(file, R"({"image": "", "color": [1.0, 0.5, 0.25, 1.0], "shader_name": ""})");

  auto created = create_object_with_material("A", "materials/hero.mat");
  ctx_->editor_manager->select(created.ref);
  ctx_->editor_manager->select_asset("MaterialAsset", "materials/pick.mat");
  EXPECT_FALSE(ctx_->editor_manager->current_selection().has_value());

  // The asset loads off-thread; its completion re-selects, rebuilding the
  // Inspector with the finished material.
  const std::string prefix = root_ + ".vbox.sections.asset";
  bool shown = false;
  for (int i = 0; i < 100 && !shown; ++i) {
    pump();
    for (const auto& [path, elem] : ctx_->ui_objects)
      shown = shown || path.rfind(prefix, 0) == 0;
    if (!shown)
      std::this_thread::sleep_for(std::chrono::milliseconds(20));
  }
  EXPECT_TRUE(shown);

  // Selecting an object again replaces the asset selection.
  ctx_->editor_manager->select(created.ref);
  EXPECT_FALSE(ctx_->editor_manager->current_asset().has_value());
}

TEST_F(InspectorWindowTest, DroppingAnAtlasImageOntoTheMaterialsImageFieldGoesThroughSetMaterialImageCommand) {
  auto* material = open_material("materials/hero.mat");
  ASSERT_NE(material, nullptr);

  // "image" is tagged Hidden (material_asset.cpp) -- object_inspector skips
  // it; the Inspector hand-builds its own drop-target row instead (see
  // build_material_image_row()).
  auto field_path = std::string{"vbox.sections.material.field0"};
  ASSERT_FALSE(field_path.empty());

  dynamic payload;
  payload["payload"_key] = std::string{"AtlasImage|textures/hero.atlas#chair"};
  fire(field_path, "dropped"_key, std::move(payload));

  EXPECT_EQ((*material)["image"_key].as<std::string>(), "textures/hero.atlas#chair");

  ASSERT_TRUE(ctx_->editor_manager->undo(*ctx_));
  EXPECT_EQ((*material)["image"_key].as<std::string>(), "");
}

// ── Sprite surface on MeshComponent (spec/42_sprite_surface step 5) ─────────

namespace {

/// @brief The Inspector path of the MeshComponent section's drop slot whose
///        tooltip names @p kind ("AtlasImage", "Shader"), or "".
std::string mesh_slot_path(const std::function<wish::ui_element_ptr(const std::string&)>& find,
    const std::string& kind) {
  const std::string base = "vbox.sections.c" + std::to_string(bison::key_t{"MeshComponent"_key}.id) + ".ref";
  for (int i = 0; i < 8; ++i) {
    auto slot = find(base + std::to_string(i));
    if (slot && slot->get_as<std::string>("tooltip"_key, "").find(" " + kind + " ") != std::string::npos)
      return base + std::to_string(i);
  }
  return {};
}

} // namespace

TEST_F(InspectorWindowTest, DroppingAnAtlasImageOnTheMeshSetsItsImageUndoably) {
  auto ref = create_object("A");
  ctx_->editor_manager->execute(*ctx_, std::make_unique<genie::add_component_command>(ref, "MeshComponent"_key));
  ctx_->editor_manager->select(ref);
  pump();

  // "image" and the shader slots are drop slots, not text rows.
  EXPECT_FALSE(find_component_field_widget("MeshComponent"_key, "Image"));
  EXPECT_FALSE(find_component_field_widget("MeshComponent"_key, "Shader Parameters"));
  EXPECT_FALSE(find_component_field_widget("MeshComponent"_key, "Shader Textures"));
  const std::string slot = mesh_slot_path([&](const std::string& p) { return find_element(p); }, "AtlasImage");
  ASSERT_FALSE(slot.empty());
  auto image = [&] {
    auto* mesh = dynamic_cast<genie::mesh_component*>(
        genie::resolve_object(*ctx_, ref)->find_component("MeshComponent"_key));
    return mesh->image();
  };

  dynamic payload;
  payload["payload"_key] = std::string{"AtlasImage|textures/hero.atlas#chair"};
  fire(slot, "dropped"_key, std::move(payload));
  EXPECT_EQ(image(), "textures/hero.atlas#chair");

  ASSERT_TRUE(ctx_->editor_manager->undo(*ctx_));
  EXPECT_EQ(image(), "");
  ASSERT_TRUE(ctx_->editor_manager->redo(*ctx_));
  EXPECT_EQ(image(), "textures/hero.atlas#chair");
}

TEST_F(InspectorWindowTest, MeshShaderParamsAreEditableAndUndoWithTheShader) {
  std::filesystem::create_directories(ctx_->resource_dir / "shaders");
  std::ofstream(ctx_->resource_dir / "shaders/toon.spv", std::ios::binary) << "SPVBYTES";
  std::ofstream(ctx_->resource_dir / "shaders/toon.shader", std::ios::binary) << genie::test::baked_shader(R"({
    "fragment_spv": "toon.spv",
    "params": [{"name": "rim", "component_count": 1, "default_value": [1], "usage": "Custom"}],
    "textures": [{"name": "mask"}]})");
  auto ref = create_object("A");
  ctx_->editor_manager->execute(*ctx_, std::make_unique<genie::add_component_command>(ref, "MeshComponent"_key));
  ctx_->editor_manager->select(ref);
  pump();
  auto mesh = [&] {
    return dynamic_cast<genie::mesh_component*>(genie::resolve_object(*ctx_, ref)->find_component("MeshComponent"_key));
  };

  const std::string slot = mesh_slot_path([&](const std::string& p) { return find_element(p); }, "Shader");
  ASSERT_FALSE(slot.empty());
  dynamic payload;
  payload["payload"_key] = std::string{"ShaderAsset|shaders/toon.shader"};
  fire(slot, "dropped"_key, std::move(payload));
  EXPECT_EQ(mesh()->shader_name(), "shaders/toon.shader");

  // The shader loads off-thread; the rows appear once it has.
  const std::string section = "vbox.sections.c" + std::to_string(bison::key_t{"MeshComponent"_key}.id);
  for (int i = 0; i < 100 && !find_element(section + ".shaderparam0"); ++i) {
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    ctx_->editor_manager->select(ref); // rebuild
    pump();
  }
  ASSERT_TRUE(find_element(section + ".shaderparam0"));
  ASSERT_TRUE(find_element(section + ".shadertex1"));
  auto rim = [&] {
    return mesh()->findField<dynamic_ptr>("shader_params"_key)->get()->get_as<std::vector<float>>("rim"_key);
  };
  EXPECT_EQ(rim(), (std::vector<float>{1.0f}));

  dynamic edit;
  edit["value"_key] = std::string{"7.5"};
  fire(section + ".shaderparam0", "changed"_key, std::move(edit));
  EXPECT_EQ(rim(), (std::vector<float>{7.5f}));

  dynamic tex;
  tex["payload"_key] = std::string{"TextureAsset|textures/mask.png"};
  fire(section + ".shadertex1", "dropped"_key, std::move(tex));
  EXPECT_EQ(mesh()->findField<dynamic_ptr>("shader_textures"_key)->get()->get_as<std::string>("mask"_key),
      "textures/mask.png");

  ASSERT_TRUE(ctx_->editor_manager->undo(*ctx_)); // texture
  ASSERT_TRUE(ctx_->editor_manager->undo(*ctx_)); // param
  EXPECT_EQ(rim(), (std::vector<float>{1.0f}));
  ASSERT_TRUE(ctx_->editor_manager->undo(*ctx_)); // shader
  EXPECT_EQ(mesh()->shader_name(), "");
}

// ── Layer section (spec/25_camera_parallax/PLAN.md step 6) ──────────────────

TEST_F(InspectorWindowTest, ShowsLayerFieldsForSelectedLayer) {
  ctx_->editor_manager->select_layer("Demo"_key, "L"_key);
  pump();

  EXPECT_EQ(header_text().rfind("Layer  |  ", 0), 0u) << header_text();
  auto fields = find_element("vbox.sections.layer.fields");
  ASSERT_TRUE(fields);
  EXPECT_TRUE(find_table_value_widget(fields, "Camera Distance"));
  EXPECT_TRUE(find_table_value_widget(fields, "Screen Space"));
  EXPECT_TRUE(find_table_value_widget(fields, "Order"));
  EXPECT_FALSE(find_table_value_widget(fields, "Objects")) << "structural, shown by the Hierarchy";
}

TEST_F(InspectorWindowTest, EditingCameraDistanceRecordsUndoableCommand) {
  ctx_->editor_manager->select_layer("Demo"_key, "L"_key);
  pump();
  auto field = find_table_value_widget(find_element("vbox.sections.layer.fields"), "Camera Distance");
  ASSERT_TRUE(field);

  dynamic payload;
  payload["value"_key] = 2.5f;
  fire_on(field, "changed"_key, std::move(payload));

  genie::layer* lyr = genie::resolve_layer(*ctx_, "Demo"_key, "L"_key);
  ASSERT_NE(lyr, nullptr);
  EXPECT_FLOAT_EQ(lyr->camera_distance(), 2.5f);
  ASSERT_TRUE(ctx_->editor_manager->undo(*ctx_));
  EXPECT_FLOAT_EQ(lyr->camera_distance(), 1.0f);
}

TEST_F(InspectorWindowTest, TheLayerNameIsAnEditableFieldAndRenamesUndoably) {
  ctx_->editor_manager->select_layer("Demo"_key, "L"_key);
  pump();
  auto name_field = find_table_value_widget(find_element("vbox.sections.layer.fields"), "Name");
  ASSERT_TRUE(name_field) << "the layer's Name must be editable";
  dynamic payload;
  payload["value"_key] = std::string{"Gameplay"};
  fire_on(name_field, "changed"_key, std::move(payload));
  genie::layer* lyr = genie::resolve_layer(*ctx_, "Demo"_key, "L"_key); // identity (the key) is unchanged
  ASSERT_NE(lyr, nullptr);
  EXPECT_EQ(lyr->get_as<std::string>("name"_key, std::string{}), "Gameplay");
  EXPECT_EQ(genie::layer_display_name(*lyr, "L"_key), "Gameplay");
  EXPECT_EQ(ctx_->editor_manager->undo_description(), "Rename Layer \"Gameplay\"");
  ASSERT_TRUE(ctx_->editor_manager->undo(*ctx_));
  EXPECT_NE(lyr->get_as<std::string>("name"_key, std::string{}), "Gameplay");
}

TEST_F(InspectorWindowTest, ClickingTheSceneShowsItsFieldsAndEditsThemUndoably) {
  ctx_->editor_manager->select_scene("Demo"_key);
  pump();
  EXPECT_EQ(header_text().rfind("Scene  |  ", 0), 0u) << header_text();
  auto fields = find_element("vbox.sections.scene.fields");
  ASSERT_TRUE(fields);
  auto name_field = find_table_value_widget(fields, "Name");
  ASSERT_TRUE(name_field) << "the scene's name must be editable";
  EXPECT_TRUE(find_table_value_widget(fields, "Nav Grid Cell Size"));
  EXPECT_FALSE(find_table_value_widget(fields, "Layers")) << "layers are shown by the Hierarchy";

  dynamic payload;
  payload["value"_key] = std::string{"Forest level"};
  fire_on(name_field, "changed"_key, std::move(payload));
  auto sc = ctx_->scene_manager->find("Demo"_key);
  EXPECT_EQ(sc->get_as<std::string>("name"_key, std::string{}), "Forest level");
  ASSERT_TRUE(ctx_->editor_manager->undo(*ctx_));
  EXPECT_EQ(sc->get_as<std::string>("name"_key, std::string{}), "");
}

// ── Linked packages (spec/36_asset_packages step 9) ─────────────────────────

TEST_F(InspectorWindowTest, SceneSectionLinksAndUnlinksPackagesUndoably) {
  bdg::genie::testing::scratch_dir dir;
  dir.write("assets/core/core.package.meta", "{}");
  dir.write("assets/sfx/sfx.package.meta", "{}");
  dir.write("assets/music/music.package.meta", "{}");
  genie::project proj;
  proj.assets_dir = dir.path / "assets";
  proj.resources_dir = dir.path / "resources";
  proj.startup_package = "core";
  ctx_->package_manager->configure(proj);

  ctx_->editor_manager->select_scene("Demo"_key);
  pump();
  auto startup = find_element("vbox.sections.scene.packages.startup");
  ASSERT_TRUE(startup);
  EXPECT_NE(startup->get_as<std::string>("text"_key, "").find("core"), std::string::npos);
  auto sc = ctx_->scene_manager->find("Demo"_key);
  auto drop = [&](const std::string& slot, const std::string& value) {
    dynamic payload;
    payload["type"_key] = std::string{"GenieAsset"};
    payload["payload"_key] = value;
    fire("vbox.sections.scene.packages." + slot, "dropped"_key, std::move(payload));
  };
  ASSERT_TRUE(find_element("vbox.sections.scene.packages.add"));
  // The startup package, unknown names and other asset kinds link nothing.
  drop("add", "AssetPackage|core");
  drop("add", "AssetPackage|nope");
  drop("add", "TextureAsset|sfx/beep.png");
  EXPECT_TRUE(sc->packages().empty());

  drop("add", "AssetPackage|sfx");
  EXPECT_EQ(sc->packages(), (std::vector<std::string>{"sfx"}));
  EXPECT_EQ(ctx_->editor_manager->undo_description(), "Link Package \"sfx\"");
  pump();
  ASSERT_TRUE(find_element("vbox.sections.scene.packages.linked0"));

  // Dropping on a linked entry replaces it, in one undo step.
  drop("linked0", "AssetPackage|music");
  EXPECT_EQ(sc->packages(), (std::vector<std::string>{"music"}));
  ASSERT_TRUE(ctx_->editor_manager->undo(*ctx_));
  EXPECT_EQ(sc->packages(), (std::vector<std::string>{"sfx"}));
  pump();

  // Unused: unlinks without asking.
  fire("vbox.sections.scene.packages.linked0.remove", "clicked"_key);
  EXPECT_TRUE(sc->packages().empty());
  ASSERT_TRUE(ctx_->editor_manager->undo(*ctx_));
  EXPECT_EQ(sc->packages(), (std::vector<std::string>{"sfx"}));
}

// ── Locked layer (spec/09_editor/DESIGN.md section 3) ───────────────────────

TEST_F(InspectorWindowTest, AnObjectInALockedLayerShowsReadOnly) {
  auto ref = create_object("A");
  ctx_->editor_manager->execute(*ctx_, std::make_unique<genie::add_component_command>(ref, "PoseComponent"_key));
  dynamic locked;
  locked["locked"_key] = true;
  ctx_->editor_manager->execute(
      *ctx_, std::make_unique<genie::set_layer_field_command>("Demo"_key, "L"_key, "locked"_key, locked));
  ctx_->editor_manager->select(ref);
  pump();

  EXPECT_NE(header_text().find("locked"), std::string::npos) << header_text();
  auto fields = find_element("vbox.sections.c" + std::to_string(bison::key_t{"PoseComponent"_key}.id) + ".fields");
  ASSERT_TRUE(fields);
  EXPECT_TRUE(fields->get_as<bool>("read_only"_key, false));

  // Unlocking makes it editable again.
  locked["locked"_key] = false;
  ctx_->editor_manager->execute(
      *ctx_, std::make_unique<genie::set_layer_field_command>("Demo"_key, "L"_key, "locked"_key, locked));
  pump();
  fields = find_element("vbox.sections.c" + std::to_string(bison::key_t{"PoseComponent"_key}.id) + ".fields");
  ASSERT_TRUE(fields);
  EXPECT_FALSE(fields->get_as<bool>("read_only"_key, true));
  EXPECT_EQ(header_text().find("locked"), std::string::npos) << header_text();
}

// ── Agent info of an asset (spec/31) ─────────────────────────────────────────

TEST_F(InspectorWindowTest, ASelectedAssetWithAMetaShowsEditableAgentInfoWrittenToItsSidecar) {
  namespace fs = std::filesystem;
  auto src = fs::temp_directory_path() / "genie_inspector_info";
  fs::remove_all(src);
  fs::create_directories(src / "fonts");
  std::ofstream(src / "fonts/Face.meta") << R"({"toolchain": "font", "sources": []})";
  ctx_->asset_manager->set_source_dir(src);
  ctx_->editor_manager->select_asset("FontAsset", "fonts/Face.ttf");
  pump();
  auto desc = find_element("vbox.sections.agent_info.description");
  ASSERT_TRUE(desc) << "assets with a .meta get an Agent Info section";
  dynamic payload;
  payload["value"_key] = std::string{"Handwriting font"};
  fire_on(desc, "changed"_key, std::move(payload));
  ASSERT_TRUE(fs::exists(src / "fonts/Face.info"));
  std::string text;
  {
    std::ifstream in(src / "fonts/Face.info");
    text.assign((std::istreambuf_iterator<char>(in)), {});
  }
  EXPECT_NE(text.find("Handwriting font"), std::string::npos);
  EXPECT_NE(text.find("\"human\""), std::string::npos); // written by a person
  ASSERT_TRUE(ctx_->editor_manager->undo(*ctx_));
  EXPECT_FALSE(fs::exists(src / "fonts/Face.info"));

  // No .meta: no section.
  ctx_->editor_manager->select_asset("FontAsset", "fonts/Other.ttf");
  pump();
  EXPECT_FALSE(find_element("vbox.sections.agent_info.description"));
  fs::remove_all(src);
}

// ── Generic property editing ────────────────────────────────────────────────

TEST_F(InspectorWindowTest, DraggedNumbersCommitOnReleaseNotWhileDragging) {
  auto ref = create_object("Dragged");
  ctx_->editor_manager->execute(*ctx_, std::make_unique<genie::add_component_command>(ref, "PoseComponent"_key));
  ctx_->editor_manager->select(ref);
  pump();
  auto depth = find_component_field_widget("PoseComponent"_key, "Depth");
  ASSERT_TRUE(depth);
  EXPECT_EQ(depth->as<bison::key_t>(dynamic::CLASS), "DragFloat"_key);
  EXPECT_FALSE(depth->get_as<bool>("live"_key, true));
}

TEST_F(InspectorWindowTest, TheSceneNavModeIsADropdown) {
  ctx_->editor_manager->select_scene("Demo"_key);
  pump();
  auto mode = find_table_value_widget(find_element("vbox.sections.scene.fields"), "Nav Mode");
  ASSERT_TRUE(mode);
  EXPECT_EQ(mode->as<bison::key_t>(dynamic::CLASS), "Combo"_key);
}

TEST_F(InspectorWindowTest, ASelectedMaterialShowsAgentInfo) {
  namespace fs = std::filesystem;
  auto src = fs::temp_directory_path() / "genie_inspector_material_info";
  fs::remove_all(src);
  fs::create_directories(src / "materials");
  std::ofstream(src / "materials/info.meta") << R"({"toolchain": "material", "sources": []})";
  ctx_->asset_manager->set_source_dir(src);
  ASSERT_TRUE(open_material("materials/info.mat"));
  EXPECT_TRUE(find_element("vbox.sections.agent_info.description"));
}

// A key or integer field with fixed choices needs an Enum attribute, or the
// Inspector can only show it as a number.
TEST_F(InspectorWindowTest, EveryKeyFieldOfAnObjectOrComponentIsAnEnum) {
  std::vector<std::string> missing;
  auto registry = dynamic::getRegistry().rlock();
  const auto& classes = registry->at("genie"_key);
  // Only what the Inspector shows as a section: objects, components, the
  // scene and layers (and their subclasses).
  auto inspected = [&](bison::key_t klass) {
    while (klass.id != 0U) {
      if (klass == "Object"_key || klass == "Component"_key || klass == "Scene"_key || klass == "Layer"_key)
        return true;
      auto it = classes.find(klass);
      if (it == classes.end())
        return false;
      klass = it->second->as<bison::key_t>(dynamic::PARENT);
    }
    return false;
  };
  for (const auto& [klass, proto] : classes) {
    if (!inspected(klass))
      continue;
    proto->forEach([&](bison::key_t key, const field& f) {
      if (key == dynamic::CLASS || key == dynamic::PARENT || key == dynamic::NAMESPACE)
        return;
      if (f.is<bison::key_t>() && !f.findAttribute<Enum>() && !f.findAttribute<Hidden>())
        missing.push_back(lookup_registered_key_name(klass.id).value_or("?") + "." +
            lookup_registered_key_name(key.id).value_or("?"));
    });
  }
  EXPECT_TRUE(missing.empty()) << ::testing::PrintToString(missing);
}

TEST_F(InspectorWindowTest, ScriptSlotsAreDisabledReorderedAndRemovedLikeEffects) {
  auto ref = create_object("Scripted");
  ctx_->editor_manager->execute(*ctx_, std::make_unique<genie::add_component_command>(ref, "ScriptComponent"_key));
  ctx_->editor_manager->select(ref);
  pump();
  auto* obj = genie::resolve_object(*ctx_, ref);
  auto scripts = [&] { return dynamic_cast<genie::script_component*>(obj->find_component("ScriptComponent"_key)); };
  const std::string base = "vbox.sections.c" + std::to_string(("ScriptComponent"_key).id);
  auto fire_on = [&](const std::string& path, bison::key_t event, dynamic payload = dynamic{}) {
    auto widget = find_element(path);
    ASSERT_TRUE(widget) << path;
    ctx_->top_level_handlers.at(root_)->on_event(
        (*widget)["__wish_id"_key].as<bison::key_t>(), event, std::move(payload));
    pump();
  };
  auto script_at = [&](int32_t i) { return scripts()->slot(i)->get_as<std::string>("script"_key); };

  for (const char* path : {"a.py", "b.py"}) {
    dynamic payload;
    payload["payload"_key] = std::string{"ScriptAsset|"} + path;
    fire_on(base + ".slot_add", "dropped"_key, std::move(payload));
  }
  ASSERT_EQ(scripts()->slot_count(), 2);

  fire_on(base + ".slot0.toggle", "clicked"_key);
  EXPECT_FALSE(scripts()->slot(0)->get_as<bool>("enabled"_key, true));
  fire_on(base + ".slot0.down", "clicked"_key);
  EXPECT_EQ(script_at(0), "b.py");
  EXPECT_EQ(script_at(1), "a.py");
  fire_on(base + ".slot0.remove", "clicked"_key);
  ASSERT_EQ(scripts()->slot_count(), 1);
  EXPECT_EQ(script_at(0), "a.py");
  ctx_->editor_manager->undo(*ctx_);
  EXPECT_EQ(scripts()->slot_count(), 2);
}

TEST_F(InspectorWindowTest, AScriptShowsAParameterTableOnlyWhenItHasParameters) {
  std::filesystem::create_directories(ctx_->resource_dir / "scripts");
  std::ofstream(ctx_->resource_dir / "scripts/plain.py")
      << "from genie import Behaviour\nclass Plain(Behaviour):\n    pass\n";
  std::ofstream(ctx_->resource_dir / "scripts/tuned.py")
      << "from genie import Behaviour\nclass Tuned(Behaviour):\n    speed: float = 2.0\n";
  auto ref = create_object("Scripted");
  ctx_->editor_manager->execute(*ctx_, std::make_unique<genie::add_component_command>(ref, "ScriptComponent"_key));
  ctx_->editor_manager->select(ref);
  pump();
  const std::string base = "vbox.sections.c" + std::to_string(("ScriptComponent"_key).id);
  for (const char* path : {"scripts/plain.py", "scripts/tuned.py"}) {
    auto add = find_element(base + ".slot_add");
    ASSERT_TRUE(add);
    dynamic payload;
    payload["payload"_key] = std::string{"ScriptAsset|"} + path;
    ctx_->top_level_handlers.at(root_)->on_event(
        (*add)["__wish_id"_key].as<bison::key_t>(), "dropped"_key, std::move(payload));
    pump();
  }
  EXPECT_FALSE(find_element(base + ".slot0.params"));
  auto params = find_element(base + ".slot1.params");
  ASSERT_TRUE(params);
  EXPECT_TRUE(find_table_value_widget(params, "speed") || find_table_value_widget(params, "Speed"));
}

// ── Camera effect slots (spec/34_post_processing PLAN step 10) ───────────────

namespace {

/// @brief A one-pass effect manifest in the session's resource dir (fake
///        shader files: the Inspector never compiles them), loaded.
std::string write_test_effect(genie::context& ctx) {
  const auto dir = ctx.resource_dir / "postfx";
  std::filesystem::create_directories(dir);
  std::ofstream(dir / "fx.frag.spv") << "SPIRV";
  std::ofstream(dir / "fx.frag.glsl") << "#version 330 core\n";
  std::ofstream(dir / "fx.postfx", std::ios::binary) << bdg::genie::test::baked_postfx(R"({"prelude_version": 1, "display_name": "Test FX", "stage": "Scene",
      "params": [{"name": "strength", "component_count": 1, "default_value": [0.5], "display_name": "Strength",
                  "min": 0, "max": 2}],
      "passes": [{"name": "main", "inputs": ["source"], "fragment_spv": "fx.frag.spv",
                  "fragment_glsl": "fx.frag.glsl"}]})");
  auto a = ctx.asset_manager->load("postfx/fx.postfx", "PostEffectAsset"_key);
  for (int i = 0; i < 200 && a->state().id == "loading"_key.id; ++i)
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  return "postfx/fx.postfx";
}

} // namespace

class InspectorCameraEffectsTest : public InspectorWindowTest {
 protected:
  genie::camera_component* camera_ = nullptr;
  genie::object_ref ref_;
  std::string base_;

  void select_camera_with_effect(bool with_effect = true) {
    const std::string path = write_test_effect(*ctx_);
    ref_ = create_object("Cam");
    ctx_->editor_manager->execute(*ctx_, std::make_unique<genie::add_component_command>(ref_, "CameraComponent"_key));
    auto* obj = genie::resolve_object(*ctx_, ref_);
    camera_ = dynamic_cast<genie::camera_component*>(obj->find_component("CameraComponent"_key));
    if (with_effect)
      camera_->add_effect(path);
    ctx_->editor_manager->select(ref_);
    pump();
    base_ = "vbox.sections.c" + std::to_string(bison::key_t{"CameraComponent"_key}.id);
  }
};

TEST_F(InspectorCameraEffectsTest, SlotsOfferOnlyEnableReorderAndRemove) {
  select_camera_with_effect();
  EXPECT_TRUE(find_element(base_ + ".effect0.toggle"));
  EXPECT_TRUE(find_element(base_ + ".effect0.remove"));
  EXPECT_FALSE(find_element(base_ + ".effect0.params"));
  EXPECT_FALSE(find_element(base_ + ".effect_library"));
  fire(base_ + ".effect0.toggle", "clicked"_key);
  EXPECT_FALSE(camera_->effect_state(0, nullptr).enabled);
}

TEST_F(InspectorCameraEffectsTest, SelectingAnEffectAssetEditsItsDefaultsUndoably) {
  select_camera_with_effect();
  ctx_->editor_manager->select_asset("PostEffectAsset", "postfx/fx.postfx");
  pump();
  auto strength = find_table_value_widget(find_element("vbox.sections.effect.fields"), "Strength");
  ASSERT_TRUE(strength);

  dynamic payload;
  payload["value"_key] = 1.5f;
  ctx_->top_level_handlers.at(root_)->on_event(
      (*strength)["__wish_id"_key].as<bison::key_t>(), "changed"_key, std::move(payload));
  auto* fx = dynamic_cast<genie::post_effect_asset*>(
      ctx_->asset_manager->load("postfx/fx.postfx", "PostEffectAsset"_key).get());
  ASSERT_TRUE(fx && fx->definition());
  EXPECT_FLOAT_EQ(fx->definition()->params[0].default_value[0], 1.5f);
  ctx_->editor_manager->undo(*ctx_);
  EXPECT_NE(fx->definition()->params[0].default_value[0], 1.5f);
}

TEST_F(InspectorCameraEffectsTest, DroppingAnEffectAddsASlotAndMenuItemsEditSlots) {
  select_camera_with_effect(/*with_effect=*/false);
  auto* obj = genie::resolve_object(*ctx_, ref_);
  auto cam = [&] { return dynamic_cast<genie::camera_component*>(obj->find_component("CameraComponent"_key)); };
  ASSERT_EQ(cam()->effect_count(), 0);

  auto add = find_element(base_ + ".effect_add.value");
  if (!add)
    add = find_element(base_ + ".effect_add");
  ASSERT_TRUE(add);
  for (int i = 0; i < 2; ++i) {
    dynamic payload;
    payload["payload"_key] = std::string{"PostEffectAsset|postfx/fx.postfx"};
    fire_on(add, "dropped"_key, std::move(payload));
    pump();
    add = find_element(base_ + ".effect_add.value");
    if (!add)
      add = find_element(base_ + ".effect_add");
  }
  ASSERT_EQ(cam()->effect_count(), 2);
  EXPECT_EQ(cam()->effect_state(1, nullptr).effect, "postfx/fx.postfx");

  fire(base_ + ".effect1.remove", "clicked"_key);
  EXPECT_EQ(cam()->effect_count(), 1);
  ASSERT_TRUE(ctx_->editor_manager->undo(*ctx_));
  EXPECT_EQ(cam()->effect_count(), 2);
}

TEST_F(InspectorCameraEffectsTest, SoloTogglesTheDebugView) {
  select_camera_with_effect();
  EXPECT_EQ(ctx_->editor_manager->post_solo_slot(), -1);
  fire(base_ + ".menu.effect0_solo", "clicked"_key);
  EXPECT_EQ(ctx_->editor_manager->post_solo_slot(), 0);
  fire(base_ + ".menu.effect0_solo", "clicked"_key);
  EXPECT_EQ(ctx_->editor_manager->post_solo_slot(), -1);
}

// A component loaded from a prefab or scene file holds plain fields, without
// the class prototype's attributes.
TEST_F(InspectorWindowTest, PivotSourceOfALoadedMeshCanBeChanged) {
  auto ref = create_object("A");
  ctx_->editor_manager->execute(*ctx_, std::make_unique<genie::add_component_command>(ref, "MeshComponent"_key));
  auto* mesh = genie::resolve_object(*ctx_, ref)->find_component("MeshComponent"_key);
  ASSERT_NE(mesh, nullptr);
  (*mesh)["pivot_source"_key] = field{bison::key_t{"Image"}};
  ctx_->editor_manager->select(ref);
  pump();

  auto combo = find_component_field_widget("MeshComponent"_key, "Pivot Source");
  ASSERT_TRUE(combo);
  dynamic payload;
  payload["value"_key] = int32_t{0};
  payload["text"_key] = std::string{"Mesh"};
  fire_on(combo, "changed"_key, std::move(payload));
  EXPECT_FALSE(static_cast<genie::mesh_component*>(mesh)->uses_image_pivot());
}

TEST(AssignFieldValueTest, EnumFieldsKeepTheirAttributesAcrossEdits) {
  field mode{bison::key_t{"Mesh"}, attr<Enum>(Enum::table{{"Mesh", 0}, {"Image", 1}})};
  genie::assign_field_value(mode, field{bison::key_t{"Image"}});
  genie::assign_field_value(mode, field{bison::key_t{"Mesh"}});
  EXPECT_EQ(mode.as<bison::key_t>().id, bison::key_t{"Mesh"}.id);
  EXPECT_NE(mode.findAttribute<Enum>(), nullptr);

  field kind{int32_t{0}, attr<Enum>(Enum::table{{"Point", 0}, {"Line", 1}})};
  genie::assign_field_value(kind, field{std::string{"Line"}});
  EXPECT_EQ(kind.as<int32_t>(), 1);
  EXPECT_NE(kind.findAttribute<Enum>(), nullptr);
}
