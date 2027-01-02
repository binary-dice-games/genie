// MIT License © 2026 Binary Dice Games
#include "tests/bake_fixture.hpp"

#include <gtest/gtest.h>

#include "src/baked/baked_input_map.hpp"
#include "src/imgui/asset_preview.hpp"
#include "src/assets/script_asset.hpp"
#include "src/assets/asset_manager.hpp"
#include "src/baked/baked_file.hpp"
#include "src/baked/tileset_definition.hpp"
#include "src/editor/asset_window.hpp"
#include "src/editor/editor_command.hpp"
#include "src/editor/building_tools.hpp"
#include "src/editor/tileset_meta.hpp"
#include "src/editor/editor_icons.hpp"
#include "src/editor/editor_manager.hpp"
#include "src/editor/inspector_window.hpp"
#include "src/editor/scene_path.hpp"
#include "src/editor/shape_commands.hpp"
#include "src/events/event_manager.hpp"
#include "src/game_ui/ui_components.hpp"
#include "src/packaging/tests/scratch_dir.hpp"
#include "src/imgui/thumbnail_generator.hpp"
#include "src/server/package_manager.hpp"
#include "src/math/field_vector_view.hpp"
#include "src/particle/particle_emitter_component.hpp"
#include "src/particle/particle_manager.hpp"
#include "src/render/post_chain.hpp"
#include "src/scene/sprite_component.hpp"
#include "src/scene/script_component.hpp"
#include "src/assets/post_effect_asset.hpp"
#include "src/scene/camera_component.hpp"
#include <imgui/imgui_ui_renderer.hpp>
#include <imgui.h>
#include "src/scene/layer.hpp"
#include "src/scene/object.hpp"
#include "src/scene/pose_component.hpp"
#include "src/scene/scene.hpp"
#include "src/scene/tilemap_component.hpp"
#include "src/scene/vision_map_component.hpp"
#include "src/vision/vision_memory.hpp"
#include "src/server/genie_context.hpp"
#include "src/server/scene_manager.hpp"
#include "src/server/tests/genie_server_test_fixture.hpp"

#include <nlohmann/json.hpp>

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
// dispatch branch (spec/09_editor/DESIGN.md's "Asset field editing"
// section) against a real registered component -- no shipped component has a
// direct dynamic_ptr field (scene fields reference assets by name). Tagged
// DropTarget("GenieAsset") -- without it, object_inspector renders a read-only reference Button, not a drop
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

  // A component/object section's fields now live inside a
  // wish::object_inspector-built Table (see inspector_window.cpp's
  // build_object_section()/build_component_section()): the object_inspector's own "children" field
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

  // Whether @p display_name has a free-text property row (rather than a
  // picker slot, which shares the property table).
  bool has_text_row(bison::key_t component_class, const std::string& display_name) const {
    auto widget = find_component_field_widget(component_class, display_name);
    return widget && widget->class_key() == "InputText"_key;
  }

  // Hand-built rows object_inspector can't produce generically (animation
  // combo, ParticleCurve fields) keep the pre-existing ".fieldN" convention -- located by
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

  // "position" -- an (x, y, z) field, rendered as drag fields (DragFloatN),
  // initialized to the registered default ({0, 0, 0}). Its name is in the
  // Table's own Name cell, not the widget's own "label".
  auto field = find_component_field_widget("PoseComponent"_key, "Position");
  ASSERT_TRUE(field);
  EXPECT_EQ(field->as<bison::key_t>(dynamic::CLASS), "DragFloatN"_key);
  EXPECT_EQ(field->get_as<std::vector<float>>("value"_key, {}), (std::vector<float>{0.0f, 0.0f, 0.0f}));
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

TEST_F(InspectorWindowTest, ParticleCurvesAreCaptionedRowsOfThePropertyTable) {
  auto ref = create_object("A");
  ctx_->editor_manager->execute(
      *ctx_, std::make_unique<genie::add_component_command>(ref, "ParticleEmitterComponent"_key));
  auto* comp = genie::resolve_object(*ctx_, ref)->find_component("ParticleEmitterComponent"_key);
  (*comp)["curve_time"_key] = "Life"_key;
  ctx_->editor_manager->select(ref);
  pump();
  for (const char* name : {"Frame Curve", "Tint Curve", "Size Curve"}) {
    const auto path = find_hand_built_field_path("ParticleEmitterComponent"_key, name);
    const auto suffix = path.rfind(".caption");
    const auto widget_path = suffix == std::string::npos ? path : path.substr(0, suffix);
    const auto caption = find_element(widget_path + ".caption");
    ASSERT_TRUE(caption) << name;
    EXPECT_EQ(caption->get_as<std::string>("text"_key, ""), name);
    EXPECT_FALSE(caption->get_as<std::string>("tooltip"_key, "").empty()) << name;
    const auto row = find_element(widget_path + ".row.r0");
    ASSERT_TRUE(row) << name;
    const auto cells = row->get_as<dynamic_ptr>("children"_key, dynamic_ptr{nullptr});
    EXPECT_EQ((*cells)[size_t{0}].as<dynamic_ptr>().get(), caption.get());
    EXPECT_EQ((*cells)[size_t{1}].as<dynamic_ptr>().get(), find_element(widget_path).get());
    EXPECT_TRUE(find_element(widget_path)->get_as<bool>("over_life"_key, false)) << "the axis says birth and death";
  }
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

  EXPECT_FALSE(has_text_row("TextComponent"_key, "Font"));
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
  EXPECT_NE(std::find(items.begin(), items.end(), "Sprite Component"), items.end());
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
  ctx_->editor_manager->execute(*ctx_, std::make_unique<genie::add_component_command>(ref, "AnimationComponent"_key));
  ctx_->editor_manager->execute(*ctx_, std::make_unique<genie::add_component_command>(ref, "TextComponent"_key));
  ctx_->editor_manager->select(ref);
  pump();
  auto speed = find_component_field_widget("AnimationComponent"_key, "Speed");
  ASSERT_TRUE(speed);
  EXPECT_EQ(speed->class_key(), "DragFloat"_key);
  EXPECT_FLOAT_EQ(speed->get_as<float>("speed"_key, 0.0f), 0.1f); // Step(0.1)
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

// ── Asset slots and picked assets ────────────────────────────────────────────

TEST_F(InspectorWindowTest, AnAssignedAssetHasAnOpenButtonThatSelectsItInTheInspector) {
  auto ref = create_object("A");
  ctx_->editor_manager->execute(*ctx_, std::make_unique<genie::add_component_command>(ref, "TextComponent"_key));
  auto* obj = genie::resolve_object(*ctx_, ref);
  ASSERT_NE(obj, nullptr);
  (*obj->find_component("TextComponent"_key))["font_name"_key] = std::string{"fonts/Face.ttf"};
  ctx_->editor_manager->select(ref);
  pump();

  const std::string section = "vbox.sections.c" + std::to_string(bison::key_t{"TextComponent"_key}.id);
  ASSERT_TRUE(find_element(section + ".ref0.open"));
  EXPECT_FALSE(ctx_->editor_manager->current_asset().has_value());
  fire(section + ".ref0.open", "clicked"_key);
  auto asset = ctx_->editor_manager->current_asset();
  ASSERT_TRUE(asset.has_value());
  EXPECT_EQ(asset->first, "FontAsset");
  EXPECT_EQ(asset->second, "fonts/Face.ttf");

  // Selecting an object again replaces the asset selection.
  ctx_->editor_manager->select(ref);
  EXPECT_FALSE(ctx_->editor_manager->current_asset().has_value());
}

TEST_F(InspectorWindowTest, PickingAnyAssetTypeShowsItsInfoInTheInspector) {
  ctx_->editor_manager->select_asset("FontAsset", "fonts/Karla-Regular.ttf");
  pump();
  auto info = find_element("vbox.sections.asset");
  ASSERT_TRUE(info);
  EXPECT_NE(info->get_as<std::string>("label"_key, "").find("fonts/Karla-Regular.ttf"), std::string::npos);
  EXPECT_NE(header_text().find("Font Asset"), std::string::npos);
}

// ── Sprite surface on SpriteComponent (spec/42_sprite_surface step 5) ─────────

namespace {

/// @brief The Inspector path of the SpriteComponent section's drop slot whose
///        tooltip names @p kind ("AtlasImage", "Shader"), or "".
std::string mesh_slot_path(const std::function<wish::ui_element_ptr(const std::string&)>& find,
    const std::string& kind) {
  const std::string base = "vbox.sections.c" + std::to_string(bison::key_t{"SpriteComponent"_key}.id) + ".ref";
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
  ctx_->editor_manager->execute(*ctx_, std::make_unique<genie::add_component_command>(ref, "SpriteComponent"_key));
  ctx_->editor_manager->select(ref);
  pump();

  // "image" and the shader slots are drop slots, not text rows.
  EXPECT_FALSE(has_text_row("SpriteComponent"_key, "Image"));
  EXPECT_FALSE(find_component_field_widget("SpriteComponent"_key, "Shader Parameters"));
  EXPECT_FALSE(find_component_field_widget("SpriteComponent"_key, "Shader Textures"));
  const std::string slot = mesh_slot_path([&](const std::string& p) { return find_element(p); }, "AtlasImage");
  ASSERT_FALSE(slot.empty());
  auto image = [&] {
    auto* mesh = dynamic_cast<genie::sprite_component*>(
        genie::resolve_object(*ctx_, ref)->find_component("SpriteComponent"_key));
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
  ctx_->editor_manager->execute(*ctx_, std::make_unique<genie::add_component_command>(ref, "SpriteComponent"_key));
  ctx_->editor_manager->select(ref);
  pump();
  auto mesh = [&] {
    return dynamic_cast<genie::sprite_component*>(genie::resolve_object(*ctx_, ref)->find_component("SpriteComponent"_key));
  };

  const std::string slot = mesh_slot_path([&](const std::string& p) { return find_element(p); }, "Shader");
  ASSERT_FALSE(slot.empty());
  dynamic payload;
  payload["payload"_key] = std::string{"ShaderAsset|shaders/toon.shader"};
  fire(slot, "dropped"_key, std::move(payload));
  EXPECT_EQ(mesh()->shader_name(), "shaders/toon.shader");

  // The shader loads off-thread; the rows appear once it has.
  const std::string section = "vbox.sections.c" + std::to_string(bison::key_t{"SpriteComponent"_key}.id);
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

// ── Previews of files (spec/09_editor "Asset previews") ─────────────────────

TEST_F(InspectorWindowTest, EachKindOfFileHasItsPreview) {
  const auto view_of = [&](const char* klass, const std::string& path, const std::string& content) {
    std::ofstream(ctx_->resource_dir / path, std::ios::binary) << content;
    ctx_->editor_manager->select_asset(klass, path);
    pump();
    return find_element("vbox.sections.preview.view");
  };
  const std::string binary{"\0\1\2", 3};
  const struct {
    const char *asset_class, *path;
    bison::key_t element;
  } cases[] = {{"FontAsset", "f.ttf", "FontPreview"_key}, {"SoundAsset", "s.wav", "AudioPreview"_key},
      {"VideoAsset", "v.ogv", "VideoPreview"_key}, {"WorldAsset", "w.world", "WorldPreview"_key},
      {"StringsAsset", "es.strings", "StringTableEditor"_key}};
  for (const auto& c : cases) {
    auto view = view_of(c.asset_class, c.path, binary);
    ASSERT_TRUE(view) << c.path;
    EXPECT_EQ((*view)[dynamic::CLASS].as<bison::key_t>(), c.element) << c.path;
    EXPECT_EQ(view->get_as<std::string>("asset"_key, ""), c.path);
  }
  EXPECT_FALSE(view_of("TextureAsset", "t.bin", binary)) << "no preview of other binary files";
}

TEST_F(InspectorWindowTest, AStringTableNamesTheLangFileItIsMadeOf) {
  const auto assets = ctx_->resource_dir / "sources";
  std::filesystem::create_directories(assets / "i18n");
  std::ofstream(assets / "i18n/strings.meta") << R"({"toolchain": "strings", "default_language": "en",
      "sources": [{"role": "en", "path": "en.lang"}, {"role": "es", "path": "es.lang"}]})";
  std::ofstream(assets / "i18n/en.lang") << "A = a\n";
  std::ofstream(assets / "i18n/es.lang") << "A = b\n";
  ctx_->asset_manager->set_source_dir(assets);
  ctx_->editor_manager->select_asset("StringsAsset", "i18n/es.strings");
  pump();
  bool named = false;
  for (int i = 0; i < 8; ++i)
    if (auto line = find_element("vbox.sections.asset.line" + std::to_string(i)))
      named |= line->get_as<std::string>("text"_key, "") == "Source: i18n/es.lang";
  EXPECT_TRUE(named);
  EXPECT_EQ(genie::asset_source_location(*ctx_, "i18n/es.strings", ""), assets / "i18n/es.lang");
}

TEST_F(InspectorWindowTest, ABakedInputMapIsShownAsJson) {
  const auto bytes = genie::baked::encode_input_maps(genie::baked::input_maps_from_json(
      R"({"action_maps":[{"name":"Menu","actions":[{"name":"MenuUp",
          "bindings":[{"device":"keyboard","control":"up"}]}]}]})"));
  std::ofstream(ctx_->resource_dir / "menu.inputmap", std::ios::binary)
      .write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
  ctx_->editor_manager->select_asset("InputMapAsset", "menu.inputmap");
  pump();
  auto view = find_element("vbox.sections.preview.view");
  ASSERT_TRUE(view);
  EXPECT_EQ((*view)[dynamic::CLASS].as<bison::key_t>(), "TextEditor"_key);
  EXPECT_EQ(view->get_as<std::string>("language"_key, ""), "json");
  std::ifstream shown(ctx_->resource_dir / view->get_as<std::string>("file_path"_key, ""), std::ios::binary);
  const std::string json{std::istreambuf_iterator<char>(shown), {}};
  EXPECT_EQ(genie::baked::input_maps_from_json(json).at(0).actions.at(0).name, "MenuUp");

  // One that cannot be decoded says so.
  std::ofstream(ctx_->resource_dir / "bad.inputmap") << "not baked";
  ctx_->editor_manager->select_asset("InputMapAsset", "bad.inputmap");
  pump();
  auto note = find_element("vbox.sections.preview.view");
  ASSERT_TRUE(note);
  EXPECT_EQ((*note)[dynamic::CLASS].as<bison::key_t>(), "Label"_key);
}

TEST_F(InspectorWindowTest, ATextFileIsShownInAReadOnlyEditor) {
  std::ofstream(ctx_->resource_dir / "a.py") << "x = 1\n";
  std::ofstream(ctx_->resource_dir / "b.json") << "{}\n";
  ctx_->editor_manager->select_asset("ScriptAsset", "a.py");
  pump();
  auto view = find_element("vbox.sections.preview.view");
  ASSERT_TRUE(view);
  EXPECT_EQ((*view)[dynamic::CLASS].as<bison::key_t>(), "TextEditor"_key);
  EXPECT_EQ(view->get_as<std::string>("file_path"_key, ""), "a.py");
  EXPECT_EQ(view->get_as<std::string>("language"_key, ""), "python");
  EXPECT_TRUE(view->get_as<bool>("read_only"_key, false));

  // The editor's text and scroll belong to the element: it is kept.
  ctx_->editor_manager->select_asset("JsonAsset", "b.json");
  pump();
  auto next = find_element("vbox.sections.preview.view");
  EXPECT_EQ(next.get(), view.get());
  EXPECT_EQ(next->get_as<std::string>("file_path"_key, ""), "b.json");
  EXPECT_EQ(next->get_as<std::string>("language"_key, ""), "json");
  EXPECT_TRUE(next->get_as<bool>("read_only"_key, false));

  // A file written meanwhile is read again, by a new editor.
  const auto file = ctx_->resource_dir / "b.json";
  std::filesystem::last_write_time(file, std::filesystem::last_write_time(file) + std::chrono::seconds(5));
  ctx_->editor_manager->select_asset("JsonAsset", "b.json");
  ctx_->event_manager->send("on_editor_select_object"_key, bison::key_t{0U}, nullptr);
  ctx_->event_manager->dispatch({"on_editor_select_object"_key});
  pump();
  auto fresh = find_element("vbox.sections.preview.view");
  ASSERT_TRUE(fresh);
  EXPECT_NE(fresh.get(), view.get());

  std::ofstream(ctx_->resource_dir / "big.txt") << std::string(1024 * 1024 + 1, 'x');
  ctx_->editor_manager->select_asset("TextAsset", "big.txt");
  pump();
  auto note = find_element("vbox.sections.preview.view");
  ASSERT_TRUE(note);
  EXPECT_EQ((*note)[dynamic::CLASS].as<bison::key_t>(), "Label"_key);
}

TEST_F(InspectorWindowTest, AScenePreviewsItsThumbnailOnceThereIsOne) {
  std::ofstream(ctx_->resource_dir / "level.scene") << "scene";
  ctx_->editor_manager->select_asset("SceneAsset", "level.scene");
  pump();
  auto view = find_element("vbox.sections.preview.view");
  ASSERT_TRUE(view);
  EXPECT_EQ((*view)[dynamic::CLASS].as<bison::key_t>(), "Label"_key);
  ASSERT_TRUE(ctx_->thumbnails);
  EXPECT_TRUE(ctx_->thumbnails->requested("level.scene"));

  std::ofstream(ctx_->resource_dir / "level.scene.thumbnail.png") << "png";
  ctx_->event_manager->send("on_asset_thumbnails_ready"_key, bison::key_t{0U}, nullptr);
  ctx_->event_manager->dispatch({"on_asset_thumbnails_ready"_key});
  pump();
  view = find_element("vbox.sections.preview.view");
  ASSERT_TRUE(view);
  EXPECT_EQ((*view)[dynamic::CLASS].as<bison::key_t>(), "Image"_key);
  EXPECT_EQ(view->get_as<std::string>("src"_key, ""), "level.scene.thumbnail.png");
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
  auto desc = find_table_value_widget(find_element("vbox.sections.agent_info.fields"), "Description");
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
  EXPECT_FALSE(find_element("vbox.sections.agent_info"));
  fs::remove_all(src);
}

// ── Generic property editing ────────────────────────────────────────────────

TEST_F(InspectorWindowTest, DraggedNumbersCommitOnReleaseNotWhileDragging) {
  auto ref = create_object("Dragged");
  ctx_->editor_manager->execute(*ctx_, std::make_unique<genie::add_component_command>(ref, "AnimationComponent"_key));
  ctx_->editor_manager->select(ref);
  pump();
  auto speed = find_component_field_widget("AnimationComponent"_key, "Speed");
  ASSERT_TRUE(speed);
  EXPECT_EQ(speed->as<bison::key_t>(dynamic::CLASS), "DragFloat"_key);
  EXPECT_FALSE(speed->get_as<bool>("live"_key, true));
}

TEST_F(InspectorWindowTest, TheScenePhysicsPlaneIsADropdown) {
  ctx_->editor_manager->select_scene("Demo"_key);
  pump();
  auto mode = find_table_value_widget(find_element("vbox.sections.scene.fields"), "Physics Plane");
  ASSERT_TRUE(mode);
  EXPECT_EQ(mode->as<bison::key_t>(dynamic::CLASS), "Combo"_key);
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

TEST_F(InspectorWindowTest, ScriptParamAttributesPickTheWidgets) {
  std::filesystem::create_directories(ctx_->resource_dir / "scripts");
  auto source = [](const std::string& max) {
    return std::string{} + "from genie import Behaviour, Param\n"
                           "class Decorated(Behaviour):\n"
                           "    speed: float = Param(70.0, 'Walk Speed', hint='Units per second',\n"
                           "                         category='Movement', range=(0, " + max + "))\n"
                           "    mode: str = Param('Idle', 'Mode', options=['Idle', 'Walk'])\n"
                           "    team: int = Param(1, 'Team', options={'Red': 1, 'Blue': 5})\n"
                           "    count: int = Param(2, 'Count', range=(0, 9))\n"
                           "    secret: int = Param(4, 'Secret', hidden=True)\n"
                           "    undecorated_total: int = 3\n";
  };
  std::ofstream(ctx_->resource_dir / "scripts/decorated.py") << source("500");
  auto ref = create_object("Scripted");
  ctx_->editor_manager->execute(*ctx_, std::make_unique<genie::add_component_command>(ref, "ScriptComponent"_key));
  ctx_->editor_manager->select(ref);
  pump();
  const std::string base = "vbox.sections.c" + std::to_string(("ScriptComponent"_key).id);
  dynamic drop;
  drop["payload"_key] = std::string{"ScriptAsset|scripts/decorated.py"};
  fire(base + ".slot_add", "dropped"_key, std::move(drop));
  pump();

  auto* scripts = dynamic_cast<genie::script_component*>(
      genie::resolve_object(*ctx_, ref)->find_component("ScriptComponent"_key));
  auto saved = [&] { return scripts->slot(0)->get_as<dynamic_ptr>("params"_key, dynamic_ptr{nullptr}); };
  auto param = [&](const std::string& name) {
    return find_table_value_widget(find_element(base + ".slot0.params"), name);
  };
  auto pick = [&](const std::string& name, const std::string& text) {
    dynamic payload;
    payload["value"_key] = int32_t{0};
    payload["text"_key] = text;
    fire_on(param(name), "changed"_key, std::move(payload));
    pump();
  };

  ASSERT_TRUE(param("Count"));
  EXPECT_EQ(param("Count")->class_key(), "SliderInt"_key);
  EXPECT_FALSE(param("Secret"));

  // A category is a collapsible group of its own.
  EXPECT_FALSE(param("Walk Speed"));
  auto group = find_element(base + ".slot0.category0");
  ASSERT_TRUE(group);
  EXPECT_EQ(group->get_as<std::string>("label"_key), "Movement");
  auto speed = [&] {
    return find_table_value_widget(find_element(base + ".slot0.category0.params"), "Walk Speed");
  };
  ASSERT_TRUE(speed());
  EXPECT_FLOAT_EQ(speed()->get_as<float>("max"_key), 500.0f);
  dynamic edit;
  edit["value"_key] = 80.0f;
  fire_on(speed(), "changed"_key, std::move(edit));
  pump();
  EXPECT_FLOAT_EQ(saved()->get_as<float>("speed"_key), 80.0f);

  // A name no C++ code registered as a key is saved under itself.
  dynamic total;
  total["value"_key] = int32_t{8};
  fire_on(param("undecorated_total"), "changed"_key, std::move(total));
  pump();
  EXPECT_EQ(saved()->get_as<int32_t>(bison::key_t{std::string{"undecorated_total"}}, 0), 8);

  // Choices are dropdowns that save the parameter's own type.
  ASSERT_TRUE(param("Mode"));
  EXPECT_EQ(param("Mode")->class_key(), "Combo"_key);
  EXPECT_EQ(param("Mode")->get_as<std::string>("items"_key), "Idle\nWalk");
  pick("Mode", "Walk");
  ASSERT_TRUE(saved()->findField("mode"_key)->is<std::string>());
  EXPECT_EQ(saved()->get_as<std::string>("mode"_key), "Walk");
  pick("Team", "Blue");
  ASSERT_TRUE(saved()->findField("team"_key)->is<int32_t>());
  EXPECT_EQ(saved()->get_as<int32_t>("team"_key), 5);
  EXPECT_EQ(param("Team")->get_as<int32_t>("value"_key), 1);

  // A reload that changes only an attribute is shown.
  auto asset = std::dynamic_pointer_cast<genie::script_asset>(
      std::shared_ptr<dynamic>{ctx_->asset_manager->load("scripts/decorated.py", "ScriptAsset"_key)});
  ASSERT_TRUE(asset);
  ASSERT_TRUE(asset->set_source(source("900")));
  ctx_->editor_manager->clear_selection();
  pump();
  ctx_->editor_manager->select(ref);
  pump();
  ASSERT_TRUE(speed());
  EXPECT_FLOAT_EQ(speed()->get_as<float>("max"_key), 900.0f);

  // A saved value that is no longer a choice is shown, and kept.
  scripts->set_param(0, "mode"_key, field{std::string{"Swim"}});
  ctx_->editor_manager->clear_selection();
  pump();
  ctx_->editor_manager->select(ref);
  pump();
  EXPECT_EQ(param("Mode")->get_as<std::string>("items"_key), "Idle\nWalk\nSwim (not an option)");
  EXPECT_EQ(param("Mode")->get_as<int32_t>("value"_key), 2);
  pick("Mode", "Swim (not an option)");
  EXPECT_EQ(saved()->get_as<std::string>("mode"_key), "Swim");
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

// ── Live preview (spec/63_shader_thumbnails/DESIGN.md section 8) ─────────────

TEST_F(InspectorCameraEffectsTest, AnEffectHasAPreviewThatKnowsItsRows) {
  write_test_effect(*ctx_);
  ctx_->editor_manager->select_asset("PostEffectAsset", "postfx/fx.postfx");
  pump();
  auto view = find_element("vbox.sections.preview.view");
  ASSERT_TRUE(view);
  EXPECT_EQ(view->as<bison::key_t>(dynamic::CLASS), "AssetPreview"_key);
  EXPECT_EQ(view->get_as<std::string>("asset"_key, ""), "postfx/fx.postfx");

  ASSERT_TRUE(ctx_->asset_preview);
  EXPECT_EQ(ctx_->asset_preview->path(), "postfx/fx.postfx");
  auto row = find_table_value_widget(find_element("vbox.sections.effect.fields"), "Strength");
  ASSERT_TRUE(row);
  ASSERT_EQ(ctx_->asset_preview->rows().size(), 1u);
  EXPECT_EQ(ctx_->asset_preview->rows()[0].name, "strength");
  EXPECT_EQ(ctx_->asset_preview->rows()[0].widget.lock().get(), row.get());

  // An edit reloads the effect, which may rebuild the rows: they are bound
  // again, and playback is not reset.
  ctx_->asset_preview->set_playing(false);
  const size_t undo_steps = ctx_->editor_manager->undo_depth();
  dynamic payload;
  payload["value"_key] = 1.5f;
  ctx_->top_level_handlers.at(root_)->on_event(
      (*row)["__wish_id"_key].as<bison::key_t>(), "changed"_key, std::move(payload));
  EXPECT_EQ(ctx_->editor_manager->undo_depth(), undo_steps + 1);
  ctx_->editor_manager->notify_asset_loaded("PostEffectAsset", "postfx/fx.postfx");
  pump();
  row = find_table_value_widget(find_element("vbox.sections.effect.fields"), "Strength");
  ASSERT_EQ(ctx_->asset_preview->rows().size(), 1u);
  EXPECT_EQ(ctx_->asset_preview->rows()[0].widget.lock().get(), row.get());
  EXPECT_FALSE(ctx_->asset_preview->playing());
}

TEST_F(InspectorCameraEffectsTest, AShaderHasThePreviewOfTheRealPipeline) {
  const auto dir = ctx_->resource_dir / "shaders";
  std::filesystem::create_directories(dir);
  std::ofstream(dir / "s.shader", std::ios::binary) << bdg::genie::test::baked_shader(R"({"params": []})");
  ctx_->editor_manager->select_asset("ShaderAsset", "shaders/s.shader");
  pump();
  auto view = find_element("vbox.sections.preview.view");
  ASSERT_TRUE(view);
  EXPECT_EQ((*view)[dynamic::CLASS].as<bison::key_t>(), "AssetPreview"_key);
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

// Drawn for real: a row can be in ui_objects yet hang from no drawn table.
TEST_F(InspectorCameraEffectsTest, EffectSlotsAreDrawn) {
  select_camera_with_effect();
  ImGuiContext* imgui = ImGui::CreateContext();
  ImGuiIO& io = ImGui::GetIO();
  io.IniFilename = nullptr;
  io.DisplaySize = ImVec2(400.0f, 1400.0f);
  io.DeltaTime = 1.0f / 60.0f;
  unsigned char* pixels;
  int w, h;
  io.Fonts->GetTexDataAsRGBA32(&pixels, &w, &h);
  io.Fonts->SetTexID(ImTextureID{1});
  {
    wish::imgui_renderer renderer;
    for (int frame = 0; frame < 12; ++frame) {
      renderer.begin_frame();
      wish::detail::current_context = ctx_;
      ImGui::SetNextWindowSize(io.DisplaySize);
      ctx_->current_top_level_key = bison::key_t{root_};
      renderer.render_session(*ctx_->top_level_objects.at(bison::key_t{root_}), *ctx_);
      wish::detail::current_context = nullptr;
      renderer.end_frame();
    }
    for (const char* row : {".effect0.asset", ".effect0.remove", ".effect_add"}) {
      auto widget = find_element(base_ + row);
      ASSERT_TRUE(widget) << row;
      EXPECT_GT(widget->last_rendered_size().y, 0.0f) << row;
    }
  }
  ImGui::DestroyContext(imgui);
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
  ctx_->editor_manager->execute(*ctx_, std::make_unique<genie::add_component_command>(ref, "SpriteComponent"_key));
  auto* mesh = genie::resolve_object(*ctx_, ref)->find_component("SpriteComponent"_key);
  ASSERT_NE(mesh, nullptr);
  (*mesh)["pivot_source"_key] = field{bison::key_t{"Image"}};
  ctx_->editor_manager->select(ref);
  pump();

  auto combo = find_component_field_widget("SpriteComponent"_key, "Pivot Source");
  ASSERT_TRUE(combo);
  dynamic payload;
  payload["value"_key] = int32_t{0};
  payload["text"_key] = std::string{"Mesh"};
  fire_on(combo, "changed"_key, std::move(payload));
  EXPECT_FALSE(static_cast<genie::sprite_component*>(mesh)->uses_image_pivot());
}

// ── Shapes (spec/74_shapes/DESIGN.md section 5.2) ────────────────────────────

class InspectorShapeTest : public InspectorWindowTest {
 protected:
  genie::shaped_component& add(bison::key_t klass) {
    if (!object_.object_id.id)
      object_ = create_object("A");
    ctx_->editor_manager->execute(*ctx_, std::make_unique<genie::add_component_command>(object_, klass));
    ctx_->editor_manager->select(object_);
    pump();
    return *static_cast<genie::shaped_component*>(genie::resolve_object(*ctx_, object_)->find_component(klass));
  }
  /// The names of the shown rows of @p klass, in order.
  std::vector<std::string> rows(bison::key_t klass) const {
    std::vector<std::string> out;
    dynamic_ptr fields{find_element("vbox.sections.c" + std::to_string(klass.id) + ".fields")};
    const auto table = nth_child(fields, 0);
    const size_t count = (*table->findField<dynamic_ptr>("children"_key))->size();
    for (size_t i = 2; i < count; ++i) // after the two columns
      if (const auto row = nth_child(table, i); row->get_as<bool>("visible"_key, true))
        out.push_back(nth_child(row, 0)->get_as<std::string>("text"_key, ""));
    return out;
  }
  bool shows(bison::key_t klass, const std::string& name) const {
    const auto all = rows(klass);
    return std::find(all.begin(), all.end(), name) != all.end();
  }
  void choose(bison::key_t klass, const std::string& kind) {
    dynamic payload;
    payload["value"_key] = int32_t{0};
    payload["text"_key] = kind;
    fire_on(find_component_field_widget(klass, "Shape"), "changed"_key, std::move(payload));
    pump();
  }
  void menu(bison::key_t klass, const std::string& label) {
    const std::string prefix = root_ + ".vbox.sections.c" + std::to_string(klass.id) + ".menu.";
    for (auto& [path, elem] : ctx_->ui_objects)
      if (path.rfind(prefix, 0) == 0 && elem->get_as<std::string>("label"_key, "") == label) {
        fire(path.substr(root_.size() + 1), "clicked"_key);
        pump();
        return;
      }
    ADD_FAILURE() << label;
  }
  genie::object_ref object_{};
};

TEST_F(InspectorShapeTest, OnlyTheRowsOfTheKindShow) {
  const auto trigger = "TriggerComponent"_key;
  add(trigger);
  EXPECT_TRUE(shows(trigger, "Offset") && shows(trigger, "Width") && shows(trigger, "Height"));
  EXPECT_FALSE(shows(trigger, "Radius") || shows(trigger, "Points"));
  EXPECT_TRUE(shows(trigger, "Collision Layer"));
  choose(trigger, "Circle");
  EXPECT_TRUE(shows(trigger, "Offset") && shows(trigger, "Radius"));
  EXPECT_FALSE(shows(trigger, "Width") || shows(trigger, "Height"));
  choose(trigger, "Polygon");
  EXPECT_TRUE(shows(trigger, "Points: 8")); // a circle's corners
  EXPECT_FALSE(shows(trigger, "Points") || shows(trigger, "Offset") || shows(trigger, "Radius"));
}

TEST_F(InspectorShapeTest, CurveTimeRescalesTheCurvesAsOneStep) {
  const auto klass = "ParticleEmitterComponent"_key;
  auto& emitter = add(klass);
  emitter["life"_key] = std::vector<float>{1.0f, 4.0f};
  emitter["size_curve"_key] = std::vector<float>{0.0f, 1.0f, 2.0f, 3.0f};
  emitter["tint_curve"_key] = std::vector<float>{1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 4.0f, 0.0f, 0.0f, 0.0f, 0.0f};
  const auto floats = [&](bison::key_t name) { return emitter.get_as<std::vector<float>>(name, {}); };
  const auto domain = [&] {
    const auto widget = find_element(find_hand_built_field_path(klass, "Size Curve"));
    return widget ? widget->get_as<float>("domain_max"_key, 0.0f) : 0.0f;
  };
  EXPECT_EQ(domain(), 5.0f);
  const size_t depth = ctx_->editor_manager->undo_depth();
  dynamic payload;
  payload["value"_key] = int32_t{1};
  payload["text"_key] = std::string{"Life"};
  fire_on(find_component_field_widget(klass, "Curve Time"), "changed"_key, std::move(payload));
  pump();
  EXPECT_EQ(emitter.get_as<bison::key_t>("curve_time"_key, {}).id, "Life"_key.id);
  EXPECT_EQ(floats("size_curve"_key), (std::vector<float>{0.0f, 1.0f, 0.5f, 3.0f}));
  EXPECT_EQ(floats("tint_curve"_key),
      (std::vector<float>{0.25f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f}));
  EXPECT_EQ(domain(), 1.0f);
  EXPECT_EQ(ctx_->editor_manager->undo_depth(), depth + 1);
  EXPECT_TRUE(ctx_->editor_manager->undo(*ctx_));
  EXPECT_EQ(floats("size_curve"_key)[2], 2.0f);
  EXPECT_EQ(emitter.get_as<bison::key_t>("curve_time"_key, {}).id, "Seconds"_key.id);
}

TEST_F(InspectorShapeTest, AnEmittersPreviewCanBePausedAndRestarted) {
  const auto klass = "ParticleEmitterComponent"_key;
  add(klass);
  ctx_->editor_manager->enter_edit_mode(*ctx_);
  const std::string row = "vbox.sections.c" + std::to_string(klass.id) + ".preview";
  auto* window = dynamic_cast<genie::inspector_window*>(ctx_->top_level_handlers.at(root_));
  const auto text = [&](const char* part, bison::key_t field) {
    const auto widget = find_element(row + part);
    return widget ? widget->get_as<std::string>(field, "") : "missing";
  };
  const auto refresh = [&] {
    if (window)
      window->refresh_particle_preview(*ctx_);
  };
  EXPECT_EQ(text(".count", "text"_key), "0 particles");
  auto scene = ctx_->scene_manager->find(object_.scene_name);
  ASSERT_NE(scene, nullptr);
  ctx_->particle_manager->preview(*scene, {object_.object_id}, 0.1f);
  refresh();
  fire(row + ".pause", "clicked"_key);
  EXPECT_TRUE(ctx_->editor_manager->particle_preview_paused());
  EXPECT_EQ(text(".pause", "label"_key), "Resume");
  EXPECT_EQ(text(".count", "text"_key), "1 particle");
  fire(row + ".restart", "clicked"_key);
  EXPECT_EQ(text(".count", "text"_key), "0 particles");
}

TEST_F(InspectorShapeTest, AnotherKindKeepsTheSizeAndUndoBringsBackTheOld) {
  const auto klass = "TriggerComponent"_key;
  auto& trigger = add(klass);
  genie::write_shape(trigger, {.kind = genie::shape_kind::box, .offset = {5.0f, 0.0f}, .width = 40.0f, .height = 20.0f});
  const size_t depth = ctx_->editor_manager->undo_depth();
  choose(klass, "Polygon");
  ASSERT_EQ(trigger.shape().params().points.size(), 4u);
  EXPECT_EQ(trigger.shape().bounds().min.x, -15.0f);
  EXPECT_EQ(trigger.shape().bounds().max.y, 10.0f);
  EXPECT_EQ(ctx_->editor_manager->undo_depth(), depth + 1);
  EXPECT_TRUE(ctx_->editor_manager->undo(*ctx_));
  EXPECT_EQ(trigger.shape().kind(), genie::shape_kind::box);
  EXPECT_TRUE(trigger.shape().params().points.empty());
  EXPECT_EQ(trigger.shape().params().width, 40.0f);
}

TEST_F(InspectorShapeTest, AShapeIsCopiedToAnotherComponent) {
  auto& trigger = add("TriggerComponent"_key);
  auto& terrain = add("NavTerrainComponent"_key);
  auto& body = add("RigidbodyComponent"_key);
  genie::write_shape(trigger,
      {.kind = genie::shape_kind::polygon, .points = {{0.0f, 0.0f}, {80.0f, 0.0f}, {80.0f, 40.0f}, {20.0f, 60.0f}}});
  menu("TriggerComponent"_key, "Copy Shape");
  menu("NavTerrainComponent"_key, "Paste Shape");
  EXPECT_EQ(terrain.shape().params().points, trigger.shape().params().points);
  EXPECT_EQ(ctx_->editor_manager->active_shape(), "NavTerrainComponent"_key);
  // A body takes no polygon: the box around it.
  menu("RigidbodyComponent"_key, "Paste Shape");
  EXPECT_EQ(body.shape().kind(), genie::shape_kind::box);
  EXPECT_EQ(body.shape().params().width, 80.0f);
  EXPECT_EQ(body.shape().params().offset, (genie::vec2{40.0f, 30.0f}));
}

TEST_F(InspectorShapeTest, PointsAreReset) {
  const auto klass = "TriggerComponent"_key;
  auto& trigger = add(klass);
  genie::write_shape(
      trigger, {.kind = genie::shape_kind::polygon, .points = {{0.0f, 0.0f}, {900.0f, 0.0f}, {80.0f, 400.0f}}});
  ctx_->editor_manager->clear_selection();
  pump();
  ctx_->editor_manager->select(object_);
  pump();
  fire("vbox.sections.c" + std::to_string(klass.id) + ".shape_points.reset", "clicked"_key);
  EXPECT_EQ(trigger.shape().params().points.size(), 4u);
  EXPECT_EQ(trigger.shape().bounds().max.x, 32.0f);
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

// ── Game UI rects (spec/44_game_ui step 12) ─────────────────────────────────

TEST_F(InspectorWindowTest, AnchorPresetsKeepTheRectsEdgesInOneUndoStep) {
  auto canvas_ref = create_object("Canvas");
  ctx_->editor_manager->execute(*ctx_, std::make_unique<genie::add_component_command>(canvas_ref, "UiCanvasComponent"_key));
  auto cmd = std::make_unique<genie::create_object_command>(
      "Demo"_key, "L"_key, canvas_ref, bison::key_t{"Box"}, "Box");
  auto* raw = cmd.get();
  ctx_->editor_manager->execute(*ctx_, std::move(cmd));
  const genie::object_ref box_ref{"Demo"_key, raw->created_id()};
  ctx_->editor_manager->execute(*ctx_, std::make_unique<genie::add_component_command>(box_ref, "UiRectComponent"_key));
  auto* canvas = dynamic_cast<genie::ui_canvas_component*>(
      genie::resolve_object(*ctx_, canvas_ref)->find_component("UiCanvasComponent"_key));
  ASSERT_NE(canvas, nullptr);
  canvas->set_laid_out_rect(genie::rect{{-100.0f, -50.0f}, {100.0f, 50.0f}}); // as a layout pass leaves it
  ctx_->editor_manager->select(box_ref);
  pump();

  const std::string path = find_hand_built_field_path("UiRectComponent"_key, "Anchors");
  ASSERT_FALSE(path.empty());
  EXPECT_EQ(find_element(path)->get_as<int32_t>("value"_key, -1), 5) << "Center (after Custom)";
  dynamic payload;
  payload["value"_key] = int32_t{1}; // Top Left
  payload["text"_key] = std::string{"Top Left"};
  fire(path, "changed"_key, std::move(payload));

  auto* rc = dynamic_cast<genie::ui_rect_component*>(
      genie::resolve_object(*ctx_, box_ref)->find_component("UiRectComponent"_key));
  ASSERT_NE(rc, nullptr);
  const genie::ui::rect_spec spec = rc->spec();
  EXPECT_FLOAT_EQ(spec.anchor_max.x, 0.0f);
  EXPECT_FLOAT_EQ(spec.offset_min.x, 50.0f) << "the left edge stays at -50: 50 right of the canvas's left";
  EXPECT_FLOAT_EQ(spec.offset_min.y, 35.0f);
  EXPECT_FLOAT_EQ(spec.offset_max.x, 150.0f);
  EXPECT_FLOAT_EQ(spec.offset_max.y, 65.0f);

  EXPECT_TRUE(ctx_->editor_manager->undo(*ctx_));
  EXPECT_FLOAT_EQ(rc->spec().anchor_min.x, 0.5f) << "one undo restores anchors and offsets";
  EXPECT_FLOAT_EQ(rc->spec().offset_min.x, -50.0f);
}


// ── Tilemap pages (spec/45_animated_tilemap) ─────────────────────────────────

TEST_F(InspectorWindowTest, VisionMapSectionResetsExploration) {
  auto ref = create_object("Fog");
  ctx_->editor_manager->execute(*ctx_, std::make_unique<genie::add_component_command>(ref, "VisionMapComponent"_key));
  auto* map = dynamic_cast<genie::vision_map_component*>(
      genie::resolve_object(*ctx_, ref)->find_component("VisionMapComponent"_key));
  ASSERT_NE(map, nullptr);
  auto memory = std::make_shared<genie::vision_memory>();
  genie::vision_cell cell;
  cell.explored = 255;
  memory->set({1, 2}, cell);
  map->attach_memory(memory);
  ctx_->editor_manager->select(ref);
  ctx_->event_manager->dispatch({"on_editor_select_object"_key});

  fire("vbox.sections.c" + std::to_string(bison::key_t{"VisionMapComponent"}.id) + ".reset_exploration",
      "clicked"_key);
  EXPECT_FALSE(map->is_explored({1, 2}));
}

TEST_F(InspectorWindowTest, TilemapPageDropdownAndCenterFlipPivot) {
  auto ref = create_object("Map");
  ctx_->editor_manager->execute(*ctx_, std::make_unique<genie::add_component_command>(ref, "TilemapComponent"_key));
  auto map = [&] {
    genie::object* obj = genie::resolve_object(*ctx_, ref);
    return dynamic_cast<genie::tilemap_component*>(obj->find_component("TilemapComponent"_key));
  };
  (*map())["cell_size"_key] = std::vector<float>{10.0f, 10.0f};
  map()->set_tiles({{1, 0}}, {1});
  map()->add_page("walk");
  ctx_->editor_manager->select(ref);
  ctx_->event_manager->dispatch({"on_editor_select_object"_key});

  const std::string section = "vbox.sections.c" + std::to_string(bison::key_t{"TilemapComponent"}.id);

  dynamic chosen;
  chosen["text"_key] = std::string{"walk"};
  // The combo is the value widget of the row build_combo_row() stamps.
  for (const auto& [path, elem] : ctx_->ui_objects)
    if (path.rfind(root_ + "." + section + ".field", 0) == 0 && elem &&
        elem->findField<std::string>("items"_key)) {
      fire_on(elem, "changed"_key, chosen);
      break;
    }
  EXPECT_EQ(map()->page(), "walk");
  ctx_->editor_manager->undo(*ctx_);
  EXPECT_EQ(map()->page(), "");

  ctx_->event_manager->dispatch({"on_editor_scene_changed"_key});
  fire(section + ".center_pivot", "clicked"_key);
  EXPECT_FLOAT_EQ(map()->flip_pivot().x, 1.5f);
  ctx_->editor_manager->undo(*ctx_);
  EXPECT_FLOAT_EQ(map()->flip_pivot().x, 0.0f);
}

// spec/64_directional_sprites/DESIGN.md section 7.
TEST_F(InspectorWindowTest, DirectionSetsAreChosenLikeImagesAndPages) {
  auto ref = create_object("Car");
  ctx_->editor_manager->execute(*ctx_, std::make_unique<genie::add_component_command>(ref, "SpriteComponent"_key));
  ctx_->editor_manager->execute(*ctx_, std::make_unique<genie::add_component_command>(ref, "TileSpriteComponent"_key));
  auto component = [&](bison::key_t klass) { return genie::resolve_object(*ctx_, ref)->find_component(klass); };
  auto map = [&] { return dynamic_cast<genie::tilemap_component*>(component("TileSpriteComponent"_key)); };
  ASSERT_NE(map(), nullptr);
  map()->add_page("car-down");
  map()->add_page("car-right");
  ctx_->editor_manager->select(ref);
  ctx_->event_manager->dispatch({"on_editor_select_object"_key});

  // The Assets window drags a set as its name.
  dynamic payload;
  payload["payload"_key] = std::string{"AtlasImage|props.atlas#car"};
  fire(mesh_slot_path([&](const std::string& p) { return find_element(p); }, "AtlasImage"), "dropped"_key,
      std::move(payload));
  auto image = [&] { return dynamic_cast<genie::sprite_component*>(component("SpriteComponent"_key))->image(); };
  EXPECT_EQ(image(), "props.atlas#car");
  ASSERT_TRUE(ctx_->editor_manager->undo(*ctx_));
  EXPECT_EQ(image(), "");

  // The Page dropdown lists the set before its pages.
  const std::string rows =
      root_ + ".vbox.sections.c" + std::to_string(bison::key_t{"TileSpriteComponent"}.id) + ".field";
  wish::ui_element_ptr pages;
  for (const auto& [path, elem] : ctx_->ui_objects)
    if (path.rfind(rows, 0) == 0 && elem && elem->findField<std::string>("items"_key))
      pages = elem;
  ASSERT_TRUE(pages);
  EXPECT_EQ(pages->get_as<std::string>("items"_key), "(default)\ncar\ncar-down\ncar-right");
  dynamic chosen;
  chosen["text"_key] = std::string{"car"};
  fire_on(pages, "changed"_key, chosen);
  EXPECT_EQ(map()->page(), "car");
  EXPECT_TRUE(map()->directional());
  ASSERT_TRUE(ctx_->editor_manager->undo(*ctx_));
  EXPECT_EQ(map()->page(), "");

  // The other tilemap row works for tile sprites, too.
  (*map())["cell_size"_key] = std::vector<float>{10.0f, 10.0f};
  map()->set_tiles({{1, 0}}, {1});
  ctx_->event_manager->dispatch({"on_editor_scene_changed"_key});
  fire(rows.substr(root_.size() + 1, rows.size() - root_.size() - 7) + ".center_pivot", "clicked"_key);
  EXPECT_FLOAT_EQ(map()->flip_pivot().x, 1.5f);
}

// ── Sprite pivots and collider of an atlas image (spec/27 section 3.8) ──────

namespace {

/// @brief Reads @p file as JSON.
nlohmann::ordered_json read_json(const std::filesystem::path& file) {
  std::ifstream in(file);
  return nlohmann::ordered_json::parse(in);
}

} // namespace

class InspectorSpriteTest : public InspectorWindowTest {
 protected:
  std::filesystem::path src_;
  std::filesystem::path meta_;

  /// Selects image "hero" (16x16) of "textures/hero.atlas", baked with the
  /// points "fist" (an own entry of its .meta) and "head" (baked but in no
  /// exact entry of the .meta, so it reads as inherited).
  void select_hero() {
    namespace fs = std::filesystem;
    src_ = fs::temp_directory_path() / ("genie_inspector_sprite_" +
        std::string(::testing::UnitTest::GetInstance()->current_test_info()->name()));
    fs::remove_all(src_);
    fs::create_directories(src_ / "textures");
    meta_ = src_ / "textures/hero.meta";
    std::ofstream(meta_) << R"({"toolchain": "texture_atlas", "sources": [{"role": "images", "path": "hero"}],
        "pivots": [{"image": "hero", "name": "fist", "pivot_px": [20, 4]}]})";
    ctx_->asset_manager->set_source_dir(src_);
    test::write_baked_atlas(ctx_->resource_dir / "textures/hero.atlas", R"({"page_size": 64, "channels": {"albedo": 1},
        "images": [{"name": "hero", "page": 0, "x": 0, "y": 0, "w": 16, "h": 16, "pivot": [0.5, 1.0],
                    "points": [{"name": "fist", "pivot": [1.25, 0.25]}, {"name": "head", "pivot": [0.5, 0.0]}]}]})");
    ASSERT_TRUE(ctx_->asset_manager->load_sync("textures/hero.atlas", "AtlasAsset"_key));
    ctx_->editor_manager->select_asset("AtlasImage", "textures/hero.atlas#hero");
    pump();
  }

  void TearDown() override {
    std::filesystem::remove_all(src_);
    InspectorWindowTest::TearDown();
  }
};

TEST_F(InspectorSpriteTest, ShowsThePreviewWithInheritedPointsHollow) {
  select_hero();
  auto preview = find_element("vbox.sections.sprite.preview");
  ASSERT_TRUE(preview);
  EXPECT_EQ(preview->as<bison::key_t>(dynamic::CLASS), "SpritePivotEditor"_key);
  EXPECT_EQ(preview->get_as<std::string>("image"_key, ""), "textures/hero.atlas#hero");
  EXPECT_EQ(preview->get_as<std::string>("inherited"_key, ""), "head\n");
  auto fields = find_element("vbox.sections.sprite.fields");
  ASSERT_TRUE(find_table_value_widget(fields, "Ground Pivot (px)"));
  // One row per named pivot; only the own point can be renamed or removed.
  auto own = find_element("vbox.sections.sprite.point0.name");
  ASSERT_TRUE(own);
  EXPECT_EQ(own->get_as<std::string>("value"_key, ""), "fist");
  EXPECT_TRUE(find_element("vbox.sections.sprite.point0.value"));
  EXPECT_TRUE(find_element("vbox.sections.sprite.point0.remove"));
  auto inherited = find_element("vbox.sections.sprite.point1.name");
  ASSERT_TRUE(inherited);
  EXPECT_EQ(inherited->get_as<std::string>("text"_key, ""), "head (inherited)");
  EXPECT_TRUE(find_element("vbox.sections.sprite.point1.value"));
  EXPECT_FALSE(find_element("vbox.sections.sprite.point1.remove"));
}

TEST_F(InspectorSpriteTest, ShowsTheCoverageOfItsAtlas) {
  select_hero();
  auto map = find_element("vbox.sections.coverage.map");
  ASSERT_TRUE(map);
  EXPECT_EQ(map->as<bison::key_t>(dynamic::CLASS), "AtlasCoverageMap"_key);
  EXPECT_EQ(map->get_as<std::string>("image"_key, ""), "textures/hero.atlas#hero");
  // One 16x16 image in a 64x64 page; the default 1 px padding, clipped at
  // the top and left edges, adds 33 px.
  auto summary = find_element("vbox.sections.coverage.summary");
  ASSERT_TRUE(summary);
  EXPECT_EQ(summary->get_as<std::string>("text"_key, "").rfind("Sprites 6.2% · Padding 0.8% · Unused 92.9%", 0), 0u)
      << summary->get_as<std::string>("text"_key, "");
}

// ── Selected tileset ────────────────────────────────────────────────────────

class InspectorTilesetTest : public InspectorWindowTest {
 protected:
  std::filesystem::path src_;
  std::filesystem::path meta_;

  /// Selects "tilesets/set.tileset": grass and water, baked, with a
  /// generator `.meta` that gives water collision.
  void select_tileset() {
    namespace fs = std::filesystem;
    src_ = fs::temp_directory_path() / ("genie_inspector_tileset_" +
        std::string(::testing::UnitTest::GetInstance()->current_test_info()->name()));
    fs::remove_all(src_);
    fs::create_directories(src_ / "tilesets");
    meta_ = src_ / "tilesets/set.meta";
    std::ofstream(meta_) << R"({"toolchain": "tileset", "terrains": [{"name": "grass"}, {"name": "water"}]})";
    ctx_->asset_manager->set_source_dir(src_);
    genie::tileset_definition def;
    std::string error;
    ASSERT_TRUE(genie::parse_tileset(R"({"format": 1, "atlas": "textures/none.atlas",
        "groups": [{"id": 1, "name": "grass", "kind": "Terrain"}, {"id": 2, "name": "water", "kind": "Terrain"}],
        "tiles": [{"id": 1, "image": "grass", "group": 1}, {"id": 2, "image": "water", "group": 2}],
        "next_tile_id": 3, "next_group_id": 3})",
        def, error)) << error;
    fs::create_directories(ctx_->resource_dir / "tilesets");
    ASSERT_TRUE(genie::baked::write_file(
        ctx_->resource_dir / "tilesets/set.tileset", genie::baked::encode_tileset(def), error)) << error;
    ctx_->editor_manager->select_asset("TilesetAsset", "tilesets/set.tileset");
    pump();
  }

  void TearDown() override {
    std::filesystem::remove_all(src_);
    InspectorWindowTest::TearDown();
  }
};

TEST_F(InspectorTilesetTest, ShowsTheTilesetEditor) {
  select_tileset();
  auto editor = find_element("vbox.sections.tileset.editor");
  ASSERT_TRUE(editor);
  EXPECT_EQ(editor->as<bison::key_t>(dynamic::CLASS), "TilesetEditor"_key);
  EXPECT_EQ(editor->get_as<std::string>("tileset"_key, ""), "tilesets/set.tileset");
}

TEST_F(InspectorTilesetTest, PaintingEditsTheMetaUndoablyAndWaitsForARebuild) {
  select_tileset();
  const genie::tile_def tile{.id = 1, .image = "grass", .group = 1};
  auto cmd = genie::make_tileset_meta_command(*ctx_, "tilesets/set.tileset", "collision",
      [&](nlohmann::ordered_json& meta) {
        return genie::tileset_meta::set_tile_property(meta, tile, "collision", std::string{"Full"});
      });
  ASSERT_TRUE(cmd);
  const std::string before = [&] {
    std::ifstream in(meta_);
    return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
  }();
  ASSERT_TRUE(ctx_->editor_manager->execute(*ctx_, std::move(cmd)));
  EXPECT_EQ(read_json(meta_)["tiles"]["grass"]["properties"]["collision"], "Full");
  EXPECT_TRUE(ctx_->editor_manager->unbaked_assets().contains("tilesets/set.tileset"));
  ASSERT_TRUE(ctx_->editor_manager->undo(*ctx_));
  std::ifstream in(meta_);
  EXPECT_EQ(std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()), before);
  EXPECT_FALSE(ctx_->editor_manager->unbaked_assets().contains("tilesets/set.tileset"));
}

TEST_F(InspectorTilesetTest, ATilesetWithoutAGeneratorMetaCannotBePainted) {
  select_tileset();
  std::ofstream(meta_) << R"({"toolchain": "tileset_definition", "sources": []})";
  const genie::tile_def tile{.id = 1, .image = "grass", .group = 1};
  EXPECT_FALSE(genie::make_tileset_meta_command(*ctx_, "tilesets/set.tileset", "collision",
      [&](nlohmann::ordered_json& meta) {
        return genie::tileset_meta::set_tile_property(meta, tile, "collision", std::string{"Full"});
      }));
}

TEST_F(InspectorTilesetTest, ANewBuildingJoinsAHandMadeDefinition) {
  select_tileset();
  std::ofstream(meta_) << R"({"toolchain": "tileset_definition", "sources": [{"role": "definition", "path": "set.tileset.json"}]})";
  const auto source = src_ / "tilesets/set.tileset.json";
  std::ofstream(source) << R"({"format": 1, "atlas": "textures/none.atlas",
      "groups": [{"id": 1, "name": "grass", "kind": "Terrain"}],
      "tiles": [{"id": 1, "image": "grass", "group": 1}], "next_tile_id": 3, "next_group_id": 3})";
  std::string error;
  const auto make = [&](const char* name, std::array<int32_t, 3> box) {
    return genie::make_new_building_command(*ctx_, "tilesets/set.tileset", {.name = name, .box = box}, error);
  };
  for (const auto& [name, box] : std::vector<std::pair<const char*, std::array<int32_t, 3>>>{
           {"", {1, 1, 1}}, {"a/b", {1, 1, 1}}, {"grass", {1, 1, 1}}, {"inn", {0, 1, 1}}, {"inn", {1, 1, 999}}}) {
    EXPECT_FALSE(make(name, box)) << name;
    EXPECT_FALSE(error.empty()) << name;
  }
  auto cmd = make("inn", {3, 2, 4});
  ASSERT_TRUE(cmd) << error;
  ASSERT_TRUE(ctx_->editor_manager->execute(*ctx_, std::move(cmd)));
  const auto doc = read_json(source);
  ASSERT_EQ(doc["groups"].size(), 2U);
  EXPECT_EQ(doc["groups"][1]["kind"], "Building");
  EXPECT_EQ(doc["groups"][1]["box"], nlohmann::ordered_json({3, 2, 4}));
  EXPECT_EQ(doc["tiles"][1]["image"], "inn");
  ASSERT_TRUE(ctx_->editor_manager->undo(*ctx_));
  EXPECT_EQ(read_json(source)["groups"].size(), 1U);
}

TEST_F(InspectorSpriteTest, AddRenameAndRemovePivotsEditTheMetaUndoably) {
  select_hero();
  fire("vbox.sections.sprite.add_pivot", "clicked"_key);
  auto pivots = read_json(meta_)["pivots"];
  ASSERT_EQ(pivots.size(), 2u);
  EXPECT_EQ(pivots[1]["image"], "hero");
  EXPECT_EQ(pivots[1]["name"], "pivot");
  EXPECT_EQ(pivots[1]["pivot_px"], nlohmann::ordered_json::parse("[8, 8]")); // the image centre
  ASSERT_TRUE(ctx_->editor_manager->undo(*ctx_));
  EXPECT_EQ(read_json(meta_)["pivots"].size(), 1u);
  pump();

  dynamic payload;
  payload["value"_key] = std::string{"punch"};
  fire("vbox.sections.sprite.point0.name", "changed"_key, std::move(payload));
  EXPECT_EQ(read_json(meta_)["pivots"][0]["name"], "punch");
  ASSERT_TRUE(ctx_->editor_manager->undo(*ctx_));
  pump();

  fire("vbox.sections.sprite.point0.remove", "clicked"_key);
  EXPECT_FALSE(read_json(meta_).contains("pivots"));
  ASSERT_TRUE(ctx_->editor_manager->undo(*ctx_));
  EXPECT_EQ(read_json(meta_)["pivots"][0]["name"], "fist");
}

TEST_F(InspectorSpriteTest, EditingValuesWritesPixelsAndTheCollider) {
  select_hero();
  auto head = find_element("vbox.sections.sprite.point1.value");
  ASSERT_TRUE(head);
  dynamic payload;
  payload["value"_key] = std::vector<float>{8.0f, -3.5f};
  fire_on(head, "changed"_key, std::move(payload));
  // Editing an inherited point overrides it for this image.
  auto pivots = read_json(meta_)["pivots"];
  ASSERT_EQ(pivots.size(), 2u);
  EXPECT_EQ(pivots[1]["name"], "head");
  EXPECT_EQ(pivots[1]["pivot_px"], nlohmann::ordered_json::parse("[8, -3.5]"));

  auto collider = find_table_value_widget(find_element("vbox.sections.sprite.fields"), "Collider");
  ASSERT_TRUE(collider);
  dynamic choice;
  choice["value"_key] = int32_t{1};
  choice["text"_key] = std::string{"Box"};
  fire_on(collider, "changed"_key, std::move(choice));
  auto colliders = read_json(meta_)["colliders"];
  ASSERT_EQ(colliders.size(), 1u);
  EXPECT_EQ(colliders[0]["image"], "hero");
  EXPECT_EQ(colliders[0]["box_px"], nlohmann::ordered_json::parse("[0, 0, 16, 16]"));
}

TEST_F(InspectorSpriteTest, TheLightOccluderIsABoxOrCircleLikeTheCollider) {
  select_hero();
  auto occluder = find_table_value_widget(find_element("vbox.sections.sprite.fields"), "Light Occluder");
  ASSERT_TRUE(occluder);
  dynamic choice;
  choice["value"_key] = int32_t{1};
  choice["text"_key] = std::string{"Box"};
  fire_on(occluder, "changed"_key, std::move(choice));
  auto occluders = read_json(meta_)["occluders"];
  ASSERT_EQ(occluders.size(), 1u);
  EXPECT_EQ(occluders[0]["image"], "hero");
  // A new box starts on the lower half of the 16 x 16 image.
  EXPECT_EQ(occluders[0]["box_px"], nlohmann::ordered_json::parse("[0, 8, 16, 8]"));

  select_hero();
  occluder = find_table_value_widget(find_element("vbox.sections.sprite.fields"), "Light Occluder");
  ASSERT_TRUE(occluder);
  dynamic circle;
  circle["value"_key] = int32_t{2};
  circle["text"_key] = std::string{"Circle"};
  fire_on(occluder, "changed"_key, std::move(circle));
  occluders = read_json(meta_)["occluders"];
  ASSERT_EQ(occluders.size(), 1u);
  EXPECT_EQ(occluders[0]["circle_px"], nlohmann::ordered_json::parse("[8, 8, 8]"));
}

TEST_F(InspectorSpriteTest, EditsShowBeforeTheAtlasIsRebaked) {
  select_hero();
  const auto baked = ctx_->resource_dir / "textures/hero.atlas";
  const auto baked_time = std::filesystem::last_write_time(baked);
  fire("vbox.sections.sprite.add_pivot", "clicked"_key);
  pump();
  EXPECT_EQ(std::filesystem::last_write_time(baked), baked_time) << "nothing is baked by an edit";
  EXPECT_TRUE(ctx_->editor_manager->unbaked_assets().contains("textures/hero.atlas#hero"));
  auto added = find_element("vbox.sections.sprite.point1.name");
  ASSERT_TRUE(added);
  EXPECT_EQ(added->get_as<std::string>("value"_key, ""), "pivot");
  ASSERT_TRUE(ctx_->editor_manager->undo(*ctx_));
  EXPECT_TRUE(ctx_->editor_manager->unbaked_assets().pending().empty());
}

TEST_F(InspectorSpriteTest, FrameButtonsOfAnAnimationHaveIcons) {
  select_hero();
  test::write_baked_atlas(ctx_->resource_dir / "textures/walk.atlas", R"({"page_size": 64, "channels": {"albedo": 1},
      "images": [{"name": "walk_01", "anim": "walk", "frame": 1, "page": 0, "x": 0, "y": 0, "w": 16, "h": 16},
                 {"name": "walk_02", "anim": "walk", "frame": 2, "page": 0, "x": 16, "y": 0, "w": 16, "h": 16}]})");
  ASSERT_TRUE(ctx_->asset_manager->load_sync("textures/walk.atlas", "AtlasAsset"_key));
  ctx_->editor_manager->select_asset("AtlasImage", "textures/walk.atlas#walk_01");
  pump();
  // The buttons are icon-only: a name with no file leaves them blank.
  const auto icons = std::filesystem::path{SKETCH_RESOURCE_DIR} / "../../extern/wish/resources/embedded";
  for (const char* key : {"prev", "next"}) {
    auto button = find_element(std::string("vbox.sections.sprite.frames.") + key);
    ASSERT_TRUE(button) << key;
    const std::string icon = button->get_as<std::string>("icon"_key, "");
    ASSERT_EQ(icon.rfind("res/", 0), 0u) << icon;
    EXPECT_TRUE(std::filesystem::is_regular_file(icons / icon.substr(4))) << icon;
  }
}

TEST_F(InspectorSpriteTest, OtherAssetsHaveNoSpriteSection) {
  select_hero();
  ctx_->editor_manager->select_asset("FontAsset", "fonts/Face.ttf");
  pump();
  EXPECT_FALSE(find_element("vbox.sections.sprite.preview"));
}

// ── Game UI reference fields ────────────────────────────────────────────────

TEST_F(InspectorWindowTest, UiToggleReferenceFieldsGetSlotsForAssetsAndObjects) {
  (*genie::resolve_layer(*ctx_, "Demo"_key, "L"_key))["name"_key] = std::string{"L"};
  const auto ref = create_object("Tab");
  const auto page = create_object("Page");
  ctx_->editor_manager->execute(*ctx_, std::make_unique<genie::add_component_command>(ref, "UiToggleComponent"_key));
  ctx_->editor_manager->select(ref);
  pump();

  EXPECT_FALSE(has_text_row("UiToggleComponent"_key, "Page"));
  EXPECT_FALSE(has_text_row("UiToggleComponent"_key, "Press Sound"));

  const std::string section =
      "vbox.sections.c" + std::to_string(bison::key_t{"UiToggleComponent"_key}.id) + ".ref";
  auto slot_of = [&](const std::string& caption) {
    for (int i = 0; i < 40; ++i) {
      const std::string path = section + std::to_string(i);
      auto label = find_element(path + ".caption");
      if (label && label->get_as<std::string>("text"_key, "") == caption)
        return path;
    }
    return std::string{};
  };
  auto value = [&](const char* field_name) {
    return genie::resolve_object(*ctx_, ref)
        ->find_component("UiToggleComponent"_key)
        ->get_as<std::string>(bison::key_t{field_name}, "");
  };
  // Object references are stored as ids.
  auto linked = [&](const char* field_name) {
    return genie::resolve_object(*ctx_, ref)
        ->find_component("UiToggleComponent"_key)
        ->get_as<bison::key_t>(bison::key_t{field_name}, bison::key_t{})
        .id;
  };
  auto drop = [&](const std::string& slot, const char* type, const std::string& payload) {
    dynamic params;
    params["type"_key] = std::string{type};
    params["payload"_key] = payload;
    fire(slot, "dropped"_key, std::move(params));
    pump();
  };

  EXPECT_FALSE(slot_of("Focus Up").empty());
  ASSERT_FALSE(slot_of("Page").empty());
  drop(slot_of("Page"), "HierarchyObject", std::to_string(page.object_id.id));
  EXPECT_EQ(linked("page"), page.object_id.id);

  // The atlas image tile binds as is.
  ASSERT_FALSE(slot_of("On Image").empty());
  drop(slot_of("On Image"), "GenieAsset", "AtlasImage|ui.atlas#on");
  EXPECT_EQ(value("on_image"), "ui.atlas#on");

  // A group needs a UiToggleGroupComponent.
  drop(slot_of("Group"), "HierarchyObject", std::to_string(page.object_id.id));
  EXPECT_EQ(linked("group"), 0u);

  fire(slot_of("Page") + ".clear", "clicked"_key, dynamic{});
  pump();
  EXPECT_EQ(linked("page"), 0u);
  ASSERT_TRUE(ctx_->editor_manager->undo(*ctx_));
  EXPECT_EQ(linked("page"), page.object_id.id);
}

TEST_F(InspectorWindowTest, PickerRowsJoinThePropertyTableAndKeepTheirDrawnSizesAcrossRebuilds) {
  const auto ref = create_object("Button");
  ctx_->editor_manager->execute(*ctx_, std::make_unique<genie::add_component_command>(ref, "UiButtonComponent"_key));
  ctx_->editor_manager->select(ref);
  pump();

  const std::string section = "vbox.sections.c" + std::to_string(bison::key_t{"UiButtonComponent"_key}.id);
  EXPECT_TRUE(find_element(section + ".ref0.row.r0")); // a row of the shared table...
  EXPECT_FALSE(find_element(section + ".ref0.row"));   // ...not a table of its own

  // What the renderer records after drawing a widget.
  find_element(section + ".ref0")->set_last_rendered_size({100.0f, 18.0f});
  ctx_->editor_manager->execute(*ctx_, std::make_unique<genie::add_component_command>(ref, "TextComponent"_key));
  pump();

  auto rebuilt = find_element(section + ".ref0");
  ASSERT_TRUE(rebuilt);
  EXPECT_EQ(rebuilt->last_rendered_size().x, 100.0f);
  EXPECT_EQ(rebuilt->last_rendered_size().y, 18.0f);
}

// ── Lock ──────────────────────────────────────────────────────────────────────

TEST_F(InspectorWindowTest, ALockedInspectorKeepsItsObjectWhenTheSelectionChanges) {
  auto a = create_object("A");
  auto b = create_object("B");
  ctx_->editor_manager->select(a);
  pump();
  fire("vbox.title.lock", "clicked"_key);
  ctx_->editor_manager->select(b);
  pump();
  EXPECT_EQ(name_value(), "A");
  fire("vbox.title.lock", "clicked"_key);
  EXPECT_EQ(name_value(), "B");
}

TEST_F(InspectorWindowTest, AnImportedAssetShowsItsImportAndCanBeDetached) {
  const auto assets = ctx_->resource_dir / "sources";
  std::filesystem::create_directories(assets / "textures");
  const auto meta = assets / "textures/hero.meta";
  std::ofstream(meta) << R"({"import": {"importer": "aseprite", "sources": ["hero.aseprite"]},
      "toolchain": "texture", "sources": [{"role": "image", "path": "hero_src.png"}]})";
  std::ofstream(assets / "textures/other.meta")
      << R"({"toolchain": "texture", "sources": [{"role": "image", "path": "o.png"}]})";
  ctx_->asset_manager->set_source_dir(assets);
  const auto lines = [&] {
    std::string all;
    for (int i = 0; i < 20; ++i)
      if (auto line = find_element("vbox.sections.asset.line" + std::to_string(i)))
        all += line->get_as<std::string>("text"_key, "") + "\n";
    return all;
  };

  ctx_->editor_manager->select_asset("TextureAsset", "textures/other.png");
  pump();
  EXPECT_EQ(lines().find("Import"), std::string::npos) << lines();
  EXPECT_FALSE(find_element("vbox.sections.asset.reimport"));

  ctx_->editor_manager->select_asset("TextureAsset", "textures/hero.png");
  pump();
  EXPECT_NE(lines().find("Imported by: aseprite (textures/hero.meta)"), std::string::npos) << lines();
  EXPECT_NE(lines().find("Imported from: hero.aseprite"), std::string::npos) << lines();
  EXPECT_NE(lines().find("Import: out of date"), std::string::npos) << lines();
  EXPECT_TRUE(find_element("vbox.sections.asset.reimport"));

  // Discarding edits asks first.
  EXPECT_FALSE(find_element("vbox.sections.asset.reimport_confirm"));
  fire("vbox.sections.asset.reimport_discard", "clicked"_key);
  EXPECT_TRUE(find_element("vbox.sections.asset.reimport_confirm"));
  fire("vbox.sections.asset.reimport_cancel", "clicked"_key);
  EXPECT_FALSE(find_element("vbox.sections.asset.reimport_confirm"));

  fire("vbox.sections.asset.detach", "clicked"_key);
  EXPECT_FALSE(find_element("vbox.sections.asset.reimport"));
  std::ifstream in(meta);
  const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  EXPECT_EQ(text.find("import"), std::string::npos) << text;
  EXPECT_NE(text.find("texture"), std::string::npos) << text;
}
