// MIT License © 2026 Binary Dice Games
#include <gtest/gtest.h>

#include "src/assets/asset_manager.hpp"
#include "src/assets/material_asset.hpp"
#include "src/editor/editor_command.hpp"
#include "src/editor/editor_manager.hpp"
#include "src/editor/inspector_window.hpp"
#include "src/editor/scene_path.hpp"
#include "src/math/field_vector_view.hpp"
#include "src/particle/particle_emitter_component.hpp"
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
  auto proto = dynamic_ptr{"TestDropComponent"_key, {}};
  proto->addField(
      "asset_ref"_key,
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
  auto proto = dynamic_ptr{"TestWidgetObject"_key, {}};
  proto->addField("charge"_key, field{int32_t{5}, attr<DisplayName>("Charge")});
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
        find_element("vbox.sections.c" + std::to_string(component_class.id) + ".matfields"), display_name);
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

  std::vector<std::string> add_combo_items() const {
    auto e = find_element("vbox.add_row.add_combo");
    return e ? split_lines(e->get_as<std::string>("items"_key, "")) : std::vector<std::string>{};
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
  EXPECT_TRUE(ctx_->ui_objects.count(root_ + ".vbox.add_row.add_combo"));
  EXPECT_TRUE(ctx_->ui_objects.count(root_ + ".vbox.add_row.btn_add"));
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

  EXPECT_EQ(header_text(), "Selected: Empty");
  EXPECT_EQ(component_section_count(), 0u);
}

TEST_F(InspectorWindowTest, SelectingAnObjectWithAComponentShowsItsSection) {
  auto ref = create_object("A");
  ctx_->editor_manager->execute(*ctx_, std::make_unique<genie::add_component_command>(ref, "PoseComponent"_key));
  ctx_->editor_manager->select(ref);
  pump();

  ASSERT_EQ(component_section_count(), 1u);
  auto title = find_element(
      "vbox.sections.c" + std::to_string(bison::key_t{"PoseComponent"_key}.id) + ".title");
  ASSERT_TRUE(title);
  EXPECT_EQ(title->get_as<std::string>("text"_key, ""), "Pose Component");

  auto remove_btn = find_element(
      "vbox.sections.c" + std::to_string(bison::key_t{"PoseComponent"_key}.id) + ".remove");
  ASSERT_TRUE(remove_btn);
  EXPECT_EQ(remove_btn->get_as<std::string>("label"_key, ""), "Remove Component");
  // Must be a real wish::ui_button, not a type-sliced plain ui_element:
  // render_button() static_casts the node to ui_button and reads members
  // off it, an out-of-bounds read on a plain ui_element.
  EXPECT_NE(dynamic_cast<wish::ui_button*>(remove_btn.get()), nullptr);

  // "position" -- a single-vector field (vec2), rendered as an InputText of
  // comma-separated floats (wish has no dedicated multi-component-vector
  // widget), initialized to the registered default ({0, 0}). Its name is
  // shown in the Table's own Name cell now, not baked into the widget's
  // own "label" (which object_inspector leaves empty for table cells).
  auto field = find_component_field_widget("PoseComponent"_key, "Position");
  ASSERT_TRUE(field);
  EXPECT_EQ(field->as<bison::key_t>(dynamic::CLASS), "InputText"_key);
  EXPECT_EQ(field->get_as<std::string>("value"_key, ""), "0.000000, 0.000000");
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

TEST_F(InspectorWindowTest, ObjectSectionShowsTheBaseObjectClassAndItsOwnFields) {
  auto ref = create_object("A");
  ctx_->editor_manager->select(ref);
  pump();

  auto title = find_element("vbox.sections.object.title");
  ASSERT_TRUE(title);
  EXPECT_EQ(title->get_as<std::string>("text"_key, ""), "Class: Object");

  // "name" is a base object field, editable as an InputText -- the part of
  // the Inspector's contract ("show the object class and the fields of the
  // class, so they can be edited") that was previously entirely missing.
  auto name_field = find_object_field_widget("Name");
  ASSERT_TRUE(name_field);
  EXPECT_EQ(name_field->get_as<std::string>("value"_key, ""), "A");
}

TEST_F(InspectorWindowTest, ObjectSectionShowsARegisteredSubclassesOwnClassAndInheritedPlusOwnFields) {
  register_test_widget_object();
  auto cmd = std::make_unique<genie::create_object_command>(
      "Demo"_key, "L"_key, std::nullopt, bison::key_t{"w"}, "Widget", "TestWidgetObject"_key);
  auto* raw = cmd.get();
  ctx_->editor_manager->execute(*ctx_, std::move(cmd));
  ctx_->editor_manager->select(genie::object_ref{"Demo"_key, raw->created_id()});
  pump();

  auto title = find_element("vbox.sections.object.title");
  ASSERT_TRUE(title);
  EXPECT_EQ(title->get_as<std::string>("text"_key, ""), "Class: Test Widget");

  // Base object field, inherited through the PARENT chain...
  EXPECT_TRUE(find_object_field_widget("Name"));

  // ...alongside the subclass's own added field.
  auto charge_field = find_object_field_widget("Charge");
  ASSERT_TRUE(charge_field);
  EXPECT_EQ(charge_field->get_as<int32_t>("value"_key, -1), 5);
}

TEST_F(InspectorWindowTest, EditingTheObjectsOwnNameFieldGoesThroughSetFieldCommandWithNoComponent) {
  auto ref = create_object("Old");
  ctx_->editor_manager->select(ref);
  pump();

  auto name_field = find_object_field_widget("Name");
  ASSERT_TRUE(name_field);

  dynamic payload;
  payload["value"_key] = std::string{"New"};
  fire_on(name_field, "changed"_key, std::move(payload));

  auto* obj = genie::resolve_object(*ctx_, ref);
  ASSERT_NE(obj, nullptr);
  EXPECT_EQ(obj->get_as<std::string>("name"_key, ""), "New");

  ASSERT_TRUE(ctx_->editor_manager->undo(*ctx_));
  EXPECT_EQ(obj->get_as<std::string>("name"_key, ""), "Old");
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
  auto remove_btn = find_element(
      "vbox.sections.c" + std::to_string(bison::key_t{"PoseComponent"_key}.id) + ".remove");
  EXPECT_TRUE(remove_btn);
}

// ── Editing a field ───────────────────────────────────────────────────────────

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
  std::string expected_label = items.front();

  auto combo = find_element("vbox.add_row.add_combo");
  ASSERT_TRUE(combo);
  (*combo)["value"_key] = int32_t{0};

  ASSERT_EQ(component_section_count(), 0u);
  fire("vbox.add_row.btn_add", "clicked"_key);
  ASSERT_EQ(component_section_count(), 1u);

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
      "vbox.sections.c" + std::to_string(bison::key_t{"PoseComponent"_key}.id) + ".remove";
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

// ── Selection tracking (deselect / removed-elsewhere) ────────────────────────

TEST_F(InspectorWindowTest, ClearingSelectionResetsToThePlaceholder) {
  auto ref = create_object("A");
  ctx_->editor_manager->select(ref);
  pump();
  EXPECT_EQ(header_text(), "Selected: A");

  ctx_->editor_manager->clear_selection();
  pump();
  EXPECT_EQ(header_text(), "No object selected.");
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

TEST_F(InspectorWindowTest, SelectingAnObjectWithAMaterialShowsTheMaterialsOwnFields) {
  auto created = create_object_with_material("A", "materials/hero.mat");
  ctx_->editor_manager->select(created.ref);
  pump();

  auto separator = find_element(
      "vbox.sections.c" + std::to_string(bison::key_t{"MaterialComponent"_key}.id) + ".matsep");
  ASSERT_TRUE(separator);
  EXPECT_NE(separator->get_as<std::string>("text"_key, "").find("materials/hero.mat"), std::string::npos);

  // "color" is tagged ColorField (material_asset.cpp) -- object_inspector
  // renders it as a ColorEdit, not a comma-text InputText.
  auto field = find_material_field_widget("MaterialComponent"_key, "Color");
  ASSERT_TRUE(field);
  EXPECT_EQ(field->as<bison::key_t>(dynamic::CLASS), "ColorEdit"_key);
  EXPECT_EQ(
      field->get_as<std::vector<float>>("value"_key, {}), (std::vector<float>{1.0f, 1.0f, 1.0f, 1.0f}));
}

TEST_F(InspectorWindowTest, EditingAMaterialFieldGoesThroughSetAssetFieldCommandAndUndoes) {
  auto created = create_object_with_material("A", "materials/hero.mat");
  ASSERT_NE(created.material, nullptr);
  ctx_->editor_manager->select(created.ref);
  pump();

  auto field = find_material_field_widget("MaterialComponent"_key, "Color");
  ASSERT_TRUE(field);

  dynamic payload;
  payload["value"_key] = std::vector<float>{1.0f, 1.0f, 1.0f, 0.25f};
  fire_on(field, "changed"_key, std::move(payload));

  genie::color4 color = static_cast<genie::color4>(genie::color4_field_view((*created.material)["color"_key]));
  EXPECT_FLOAT_EQ(color.a, 0.25f);

  ASSERT_TRUE(ctx_->editor_manager->undo(*ctx_));
  color = static_cast<genie::color4>(genie::color4_field_view((*created.material)["color"_key]));
  EXPECT_FLOAT_EQ(color.a, 1.0f);
}

TEST_F(InspectorWindowTest, EditingTheShaderNameFieldGoesThroughSetMaterialShaderCommand) {
  auto created = create_object_with_material("A", "materials/hero.mat");
  ASSERT_NE(created.material, nullptr);
  ctx_->editor_manager->select(created.ref);
  pump();

  auto field = find_material_field_widget("MaterialComponent"_key, "Shader");
  ASSERT_TRUE(field);

  dynamic payload;
  payload["value"_key] = std::string{"shaders/toon.shader"};
  fire_on(field, "changed"_key, std::move(payload));

  EXPECT_EQ((*created.material)["shader_name"_key].as<std::string>(), "shaders/toon.shader");

  ASSERT_TRUE(ctx_->editor_manager->undo(*ctx_));
  EXPECT_EQ((*created.material)["shader_name"_key].as<std::string>(), "");
}

TEST_F(InspectorWindowTest, DroppingAnAtlasImageOntoTheMaterialsImageFieldGoesThroughSetMaterialImageCommand) {
  auto created = create_object_with_material("A", "materials/hero.mat");
  ASSERT_NE(created.material, nullptr);
  ctx_->editor_manager->select(created.ref);
  pump();

  // "image" is tagged Hidden (material_asset.cpp) -- object_inspector skips
  // it; the Inspector hand-builds its own drop-target row instead (see
  // build_material_image_row()).
  auto field_path = find_hand_built_field_path("MaterialComponent"_key, "Image");
  ASSERT_FALSE(field_path.empty());

  dynamic payload;
  payload["payload"_key] = std::string{"AtlasImage|textures/hero.atlas#chair"};
  fire(field_path, "dropped"_key, std::move(payload));

  EXPECT_EQ((*created.material)["image"_key].as<std::string>(), "textures/hero.atlas#chair");

  ASSERT_TRUE(ctx_->editor_manager->undo(*ctx_));
  EXPECT_EQ((*created.material)["image"_key].as<std::string>(), "");
}
