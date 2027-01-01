// MIT License © 2026 Binary Dice Games
#include <gtest/gtest.h>

#include "src/editor/editor_command.hpp"
#include "src/editor/editor_manager.hpp"
#include "src/editor/editor_shell.hpp"
#include "src/events/event_manager.hpp"
#include "src/i18n/localization_manager.hpp"
#include "src/packaging/vfs.hpp"
#include "src/perf/perf_monitor.hpp"
#include "src/editor/scene_path.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/object.hpp"
#include "src/scene/pose_component.hpp"
#include "src/scene/scene.hpp"
#include "src/scene/sketch_layer.hpp"
#include "src/server/genie_context.hpp"
#include "src/server/scene_manager.hpp"
#include "src/server/tests/genie_server_test_fixture.hpp"

#include "src/rmi/rmi.hpp"

#include <imgui/imgui_ui_renderer.hpp>
#include <ui/ui_element.hpp>

#include <imgui.h>
#include <imgui_internal.h>

#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <thread>

using namespace bdg::bison;
using namespace bdg::bison::rmi;

namespace genie = bdg::genie;
namespace wish = bdg::wish;
namespace bison = bdg::bison;
namespace test = bdg::genie::test;

namespace {

// An EditorShell instantiated over RMI on a one-layer "Demo" scene holding
// one object ("A") -- the same path app/app_client.cpp takes.
class EditorShellTest : public test::GenieSessionTest {
  using proxy_t = bison::rmi::proxy::dynamic;

 protected:
  void SetUp() override {
    test::GenieSessionTest::SetUp();

    auto s = dynamic::instantiate<genie::scene>("genie"_key, "Scene"_key);
    auto lyr = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
    auto obj = genie::object::create("A");
    obj->set_component("PoseComponent"_key, dynamic::create_instance("genie"_key, "PoseComponent"_key));
    lyr->add_object("a"_key, obj);
    s->add_layer("L"_rkey, dynamic_ptr{std::static_pointer_cast<dynamic>(lyr)});
    s->save("scene.bin", ctx_->resource_dir);
    ctx_->scene_manager->load("scene.bin", "Demo"_key);
    a_ = genie::object_ref{"Demo"_key, obj->id()};

    proxy_.emplace(client_->instantiate("genie"_key, "EditorShell"_key).get());
    ASSERT_TRUE(proxy_->valid());
    dynamic params;
    params["scene"_key] = std::string{"Demo"};
    proxy_->set(std::move(params)).get();

    for (const auto& [k, h] : ctx_->top_level_handlers)
      if (auto* sh = dynamic_cast<genie::editor_shell*>(h)) {
        shell_ = sh;
        root_ = sh->root_key();
      }
    ASSERT_NE(shell_, nullptr);
  }

  void TearDown() override {
    proxy_.reset();
    test::GenieSessionTest::TearDown();
  }

  wish::ui_element_ptr widget(const std::string& path) const {
    auto it = ctx_->ui_objects.find(root_ + "." + path);
    return it != ctx_->ui_objects.end() ? it->second : wish::ui_element_ptr{};
  }

  void fire(const std::string& path, bison::key_t event_name = "clicked"_key) {
    auto w = widget(path);
    ASSERT_TRUE(w) << path;
    handler()->on_event((*w)["__wish_id"_key].as<bison::key_t>(), event_name, dynamic{});
  }

  // on_event() is public on the ui_root base (the session's handler type).
  wish::ui_root* handler() const {
    return shell_;
  }

  std::string prompt() const { return root_ + "_unsaved"; }
  bool prompting() const { return ctx_->top_level_objects.count(bison::key_t{prompt()}) > 0; }

  /// Fire @p event_name on the top-level element at absolute @p path.
  void fire_at(const std::string& path, bison::key_t event_name = "clicked"_key) {
    auto it = ctx_->ui_objects.find(path);
    ASSERT_NE(it, ctx_->ui_objects.end()) << path;
    handler()->on_event((*it->second)["__wish_id"_key].as<bison::key_t>(), event_name, dynamic{});
  }

  /// Press a prompt button, then report the modal closed as the renderer does.
  void answer_prompt(const std::string& button) {
    ASSERT_TRUE(prompting());
    fire_at(prompt() + ".vbox.buttons." + button);
    fire_at(prompt(), "closed"_key);
    EXPECT_FALSE(prompting());
  }

  void delete_a() {
    ctx_->editor_manager->select(a_);
    fire("menu.edit.delete");
  }

  genie::object* resolve(const genie::object_ref& ref) {
    return genie::resolve_object(*ctx_, ref);
  }

  std::optional<proxy_t> proxy_;
  genie::editor_shell* shell_ = nullptr;
  std::string root_;
  genie::object_ref a_{};
};

size_t layer_object_count(genie::context& gs, bison::key_t scene = "Demo"_key) {
  size_t n = 0;
  gs.scene_manager->find(scene)->for_each_layer_ordered([&](bison::key_t, genie::layer& lyr) {
    if (auto* objs = lyr.findField<dynamic_ptr>("objects"_key); objs && *objs)
      (*objs)->forEachChild<genie::object>([&](bison::key_t, genie::object&) { ++n; });
  });
  return n;
}

} // namespace

// ── Workspace construction ───────────────────────────────────────────────────

TEST_F(EditorShellTest, CreatesEveryPanelUnpositionedAndDockLayout) {
  ASSERT_NE(shell_->layers(), nullptr);
  ASSERT_NE(shell_->hierarchy(), nullptr);
  ASSERT_NE(shell_->inspector(), nullptr);
  ASSERT_NE(shell_->assets(), nullptr);
  ASSERT_NE(shell_->navigation(), nullptr);
  ASSERT_NE(shell_->tiles(), nullptr);
  for (const char* name : {"scene", "layers", "hierarchy", "inspector", "assets", "navigation", "tiles"})
    EXPECT_TRUE(shell_->panel_paths().count(name)) << name;

  for (const char* name : {"layers", "hierarchy", "inspector", "assets", "navigation", "tiles"}) {
    auto it = ctx_->ui_objects.find(shell_->panel_paths().at(name));
    ASSERT_NE(it, ctx_->ui_objects.end()) << name;
    EXPECT_EQ(it->second->get_as<int32_t>("pos_x"_key, -1), -1) << name << " must dock, not float";
    EXPECT_FALSE(it->second->get_as<bool>("closable"_key, true)) << name;
  }

  auto root = ctx_->ui_objects.find(root_);
  ASSERT_NE(root, ctx_->ui_objects.end());
  EXPECT_EQ(root->second->class_key(), "DockSpaceViewport"_key);
  auto layout = widget("layout");
  ASSERT_TRUE(layout);
  EXPECT_EQ(layout->get_as<int32_t>("version"_key, 0), genie::kEditorDockLayoutVersion);

  // Every panel is named by exactly one DockArea.
  std::string all_windows;
  for (auto& [path, elem] : ctx_->ui_objects)
    if (path.rfind(root_ + ".layout", 0) == 0 && elem->class_key() == "DockArea"_key)
      all_windows += elem->get_as<std::string>("windows"_key, std::string{}) + "\n";
  for (auto& [name, path] : shell_->panel_paths())
    EXPECT_NE(all_windows.find(path + "\n"), std::string::npos) << name;

  EXPECT_EQ(widget("scene.view")->get_as<std::string>("scene"_key, std::string{}), "Demo");
  EXPECT_LT(widget("scene.view")->get_as<int32_t>("width"_key, 0), 0) << "fill mode";
}

// ── Edit menu ────────────────────────────────────────────────────────────────

TEST_F(EditorShellTest, UndoRedoThroughTheMenuAndToolbar) {
  EXPECT_FALSE(widget("menu.edit.undo")->get_as<bool>("enabled"_key, true));
  fire("menu.create.c0.i0"); // the first creatable class
  EXPECT_EQ(layer_object_count(*ctx_), 2u);
  EXPECT_TRUE(widget("menu.edit.undo")->get_as<bool>("enabled"_key, false));
  EXPECT_NE(widget("menu.edit.undo")->get_as<std::string>("label"_key, std::string{}).find("Create"), std::string::npos);

  fire("toolbar.undo");
  EXPECT_EQ(layer_object_count(*ctx_), 1u);
  EXPECT_TRUE(widget("menu.edit.redo")->get_as<bool>("enabled"_key, false));
  fire("menu.edit.redo");
  EXPECT_EQ(layer_object_count(*ctx_), 2u);
}

TEST_F(EditorShellTest, CreateGoesUnderTheSelectedObject) {
  ctx_->editor_manager->select(a_);
  fire("menu.create.c0.i0");
  auto sel = ctx_->editor_manager->current_selection();
  ASSERT_TRUE(sel);
  auto loc = genie::locate_object(*ctx_, *sel);
  ASSERT_TRUE(loc);
  ASSERT_TRUE(loc->parent_object);
  EXPECT_EQ(*loc->parent_object, a_);
}

TEST_F(EditorShellTest, DuplicateCreatesAFreshIdCloneAndUndoRemovesIt) {
  ctx_->editor_manager->select(a_);
  fire("menu.edit.duplicate");
  auto sel = ctx_->editor_manager->current_selection();
  ASSERT_TRUE(sel);
  EXPECT_NE(sel->object_id, a_.object_id);
  auto* clone = resolve(*sel);
  ASSERT_NE(clone, nullptr);
  EXPECT_EQ(clone->get_as<std::string>("name"_key, std::string{}), "A (1)");
  EXPECT_NE(clone->find_component("PoseComponent"_key), nullptr);
  EXPECT_EQ(layer_object_count(*ctx_), 2u);

  fire("menu.edit.undo");
  EXPECT_EQ(layer_object_count(*ctx_), 1u);
  EXPECT_EQ(resolve(*sel), nullptr);
}

TEST_F(EditorShellTest, DeleteRemovesTheSelectionUndoably) {
  ctx_->editor_manager->select(a_);
  fire("menu.edit.delete");
  EXPECT_EQ(resolve(a_), nullptr);
  EXPECT_FALSE(ctx_->editor_manager->current_selection());
  fire("menu.edit.undo");
  EXPECT_NE(resolve(a_), nullptr);
}

TEST_F(EditorShellTest, DeleteRemovesASelectedLayerUndoablyAndCreateMenuAddsLayers) {
  auto count_layers = [&] {
    size_t n = 0;
    ctx_->scene_manager->find("Demo"_key)->for_each_layer_ordered([&](bison::key_t, genie::layer&) { ++n; });
    return n;
  };
  const size_t base = count_layers();
  fire("menu.create.layer");
  EXPECT_EQ(count_layers(), base + 1);
  auto sel = ctx_->editor_manager->selected_layer();
  ASSERT_TRUE(sel.has_value()); // the new layer is selected
  fire("menu.create.sketch_layer");
  EXPECT_EQ(count_layers(), base + 2);
  EXPECT_EQ(genie::sketch_layers(*ctx_->scene_manager->find("Demo"_key)).size(), 1u);
  ctx_->editor_manager->select_layer(sel->first, sel->second);
  fire("menu.edit.delete");
  EXPECT_EQ(count_layers(), base + 1);
  EXPECT_FALSE(ctx_->editor_manager->selected_layer().has_value());
  fire("menu.edit.undo");
  EXPECT_EQ(count_layers(), base + 2);
}

TEST_F(EditorShellTest, ANewSketchIsDrawnForTheActiveView) {
  auto newest = [&] { return genie::sketch_layers(*ctx_->scene_manager->find("Demo"_key)).back().second->plane().view; };
  ctx_->editor_manager->set_view_pitch(genie::view_pitch::side);
  ctx_->editor_manager->set_view_direction(genie::view_heading::west);
  fire("menu.create.sketch_layer");
  EXPECT_EQ(newest(), genie::sketch_view::west);
  ctx_->editor_manager->set_view_pitch(genie::view_pitch::isometric);
  fire("menu.create.sketch_layer");
  EXPECT_EQ(newest(), genie::sketch_view::ground);
}

// ── Tools, view toggles, panels ──────────────────────────────────────────────

TEST_F(EditorShellTest, ToolButtonsAndShortcutItemsDriveTheTransformTool) {
  EXPECT_TRUE(widget("toolbar.pan")->get_as<bool>("checked"_key, false));
  fire("toolbar.rotate");
  EXPECT_EQ(ctx_->editor_manager->current_tool(), genie::transform_tool::rotate);
  EXPECT_TRUE(widget("toolbar.rotate")->get_as<bool>("checked"_key, false));
  EXPECT_FALSE(widget("toolbar.pan")->get_as<bool>("checked"_key, true));
  // The Edit menu's tool items carry the bare-key shortcuts (Q/W/E/R),
  // app-scoped so they work from any docked panel.
  EXPECT_EQ(widget("menu.edit.move")->get_as<std::string>("shortcut"_key, std::string{}), "W");
  EXPECT_EQ(widget("menu.edit.move")->get_as<std::string>("shortcut_scope"_key, std::string{}), "app");
  fire("menu.edit.move");
  EXPECT_EQ(ctx_->editor_manager->current_tool(), genie::transform_tool::move);
}

TEST_F(EditorShellTest, ViewTogglesAndRenderMode) {
  fire("toolbar.grid");
  EXPECT_TRUE(ctx_->editor_manager->show_grid());
  EXPECT_TRUE(widget("menu.view.grid")->get_as<bool>("checked"_key, false));
  EXPECT_FALSE(ctx_->editor_manager->snap_to_grid());
  fire("toolbar.snap");
  EXPECT_TRUE(ctx_->editor_manager->snap_to_grid());
  EXPECT_TRUE(widget("toolbar.snap")->get_as<bool>("checked"_key, false));
  EXPECT_TRUE(widget("menu.view.snap")->get_as<bool>("checked"_key, false));
  fire("menu.view.snap");
  EXPECT_FALSE(ctx_->editor_manager->snap_to_grid());
  EXPECT_FALSE(ctx_->editor_manager->cull_preview());
  fire("menu.view.cull");
  EXPECT_TRUE(ctx_->editor_manager->cull_preview());
  EXPECT_TRUE(widget("menu.view.cull")->get_as<bool>("checked"_key, false));
  EXPECT_TRUE(ctx_->editor_manager->particle_preview());
  EXPECT_TRUE(widget("menu.view.particles")->get_as<bool>("checked"_key, false));
  fire("menu.view.particles");
  EXPECT_FALSE(ctx_->editor_manager->particle_preview());
  EXPECT_FALSE(widget("menu.view.particles")->get_as<bool>("checked"_key, true));
  EXPECT_FALSE(widget("toolbar.snap")->get_as<bool>("checked"_key, true));
  fire("scene.bar.mode.m1");
  EXPECT_EQ(ctx_->editor_manager->current_debug_view(), genie::viewport_debug_view::wireframe);
  EXPECT_EQ(widget("scene.bar.mode")->get_as<std::string>("label"_key, std::string{}), "Wireframe");
  EXPECT_TRUE(widget("menu.view.mode.m1")->get_as<bool>("checked"_key, false));
}

TEST_F(EditorShellTest, RectToolAndLanguagePreview) {
  fire("toolbar.rect_tool");
  EXPECT_EQ(ctx_->editor_manager->current_tool(), genie::transform_tool::rect);
  EXPECT_TRUE(widget("menu.edit.rect_tool")->get_as<bool>("checked"_key, false));
  EXPECT_EQ(widget("menu.edit.rect_tool")->get_as<std::string>("shortcut"_key, std::string{}), "T");

  // No strings in this project: the menu holds just the pseudo-locale.
  fire("scene.bar.language.l0");
  EXPECT_EQ(ctx_->localization_manager->requested_language(), "qps");
  EXPECT_EQ(widget("scene.bar.language")->get_as<std::string>("label"_key, std::string{}), "Language: qps");
  EXPECT_TRUE(widget("scene.bar.language.l0")->get_as<bool>("checked"_key, false));
}

TEST_F(EditorShellTest, GamePanelShowsTheProjectsScreenOrAChosenAspect) {
  auto size = [&] { return widget("game.view")->get_as<std::vector<float>>("reference_size"_key, {}); };
  auto label = [&] { return widget("game.bar.aspect")->get_as<std::string>("label"_key, std::string{}); };
  // By default the screen the player opens with: the project's resolution.
  EXPECT_EQ(size(), (std::vector<float>{1280.0f, 720.0f}));
  EXPECT_EQ(label(), "Project (1280x720)");
  EXPECT_TRUE(widget("game.bar.aspect.a0")->get_as<bool>("checked"_key, false));

  auto choose = [&](const std::string& name) {
    for (int i = 0; auto item = widget("game.bar.aspect.a" + std::to_string(i)); ++i)
      if (item->get_as<std::string>("label"_key, std::string{}) == name) {
        fire("game.bar.aspect.a" + std::to_string(i));
        EXPECT_TRUE(item->get_as<bool>("checked"_key, false));
        EXPECT_EQ(label(), name);
        return;
      }
    ADD_FAILURE() << "no aspect " << name;
  };
  choose("4:3"); // the project's height, so cameras frame the same rows
  EXPECT_EQ(size(), (std::vector<float>{960.0f, 720.0f}));
  EXPECT_FALSE(widget("game.bar.aspect.a0")->get_as<bool>("checked"_key, true));
  choose("16:10");
  EXPECT_EQ(size(), (std::vector<float>{1152.0f, 720.0f}));
  choose("16:9");
  EXPECT_EQ(size(), (std::vector<float>{1280.0f, 720.0f}));
  choose("Free"); // fills the panel
  EXPECT_EQ(size(), (std::vector<float>{0.0f, 0.0f}));
}

TEST_F(EditorShellTest, WindowMenuTogglesPanelsAndResetLayoutRestoresThem) {
  auto hierarchy = ctx_->ui_objects.at(shell_->panel_paths().at("hierarchy"));
  fire("menu.window.hierarchy");
  EXPECT_FALSE(hierarchy->get_as<bool>("visible"_key, true));
  EXPECT_FALSE(widget("menu.window.hierarchy")->get_as<bool>("checked"_key, true));
  int32_t before = ctx_->ui_objects.at(root_)->get_as<int32_t>("layout_reset_request"_key, 0);
  fire("menu.window.reset");
  EXPECT_TRUE(hierarchy->get_as<bool>("visible"_key, false));
  EXPECT_EQ(ctx_->ui_objects.at(root_)->get_as<int32_t>("layout_reset_request"_key, 0), before + 1);
}

// ── Scene files ──────────────────────────────────────────────────────────────

TEST_F(EditorShellTest, SaveAsThenOpenRoundTripsAndClearsHistory) {
  fire("menu.file.save_as");
  std::string dialog = root_ + "_dialog";
  ASSERT_TRUE(ctx_->top_level_objects.count(bison::key_t{dialog}));
  auto path_input = ctx_->ui_objects.at(dialog + ".vbox.path");
  EXPECT_EQ(path_input->get_as<std::string>("value"_key, std::string{}), "scenes/Demo.scene");
  auto ok = ctx_->ui_objects.at(dialog + ".vbox.buttons.ok");
  handler()->on_event((*ok)["__wish_id"_key].as<bison::key_t>(), "clicked"_key, dynamic{});
  EXPECT_TRUE(std::filesystem::exists(ctx_->resource_dir / "scenes" / "Demo.scene"));

  // Change the scene, then reopen the saved file.
  ctx_->editor_manager->select(a_);
  fire("menu.edit.delete");
  EXPECT_EQ(resolve(a_), nullptr);
  fire("menu.file.open");
  answer_prompt("discard");
  // The dialog lists the saved file; picking it fills the path field.
  auto pick = ctx_->ui_objects.find(dialog + ".vbox.body.files.f0");
  ASSERT_NE(pick, ctx_->ui_objects.end());
  handler()->on_event((*pick->second)["__wish_id"_key].as<bison::key_t>(), "changed"_key, dynamic{});
  EXPECT_EQ(ctx_->ui_objects.at(dialog + ".vbox.path")->get_as<std::string>("value"_key, std::string{}),
            "scenes/Demo.scene");
  ok = ctx_->ui_objects.at(dialog + ".vbox.buttons.ok");
  handler()->on_event((*ok)["__wish_id"_key].as<bison::key_t>(), "clicked"_key, dynamic{});
  EXPECT_NE(resolve(a_), nullptr) << "reopened scene has the object back";
  EXPECT_FALSE(ctx_->editor_manager->can_undo());
}

TEST_F(EditorShellTest, ClosedDialogsReleaseTheirWidgets) {
  const std::string dialog = root_ + "_dialog";
  std::weak_ptr<wish::ui_element> input;
  std::size_t registered = 0;
  for (int i = 0; i < 3; ++i) {
    fire("menu.file.save_as");
    input = std::static_pointer_cast<wish::ui_element>(ctx_->ui_objects.at(dialog + ".vbox.path"));
    fire_at(dialog + ".vbox.buttons.cancel");
    fire_at(dialog, "closed"_key); // as the renderer reports it
    EXPECT_TRUE(input.expired());
    delete_a();
    fire("menu.file.open"); // edited scene: asks first
    answer_prompt("cancel");
    fire("menu.edit.undo");
    if (i == 0)
      registered = ctx_->objects.size();
  }
  EXPECT_EQ(ctx_->objects.size(), registered);
}

TEST_F(EditorShellTest, OpenDialogSelectsOneFileAndPreviewsIt) {
  std::filesystem::create_directories(ctx_->resource_dir / "scenes");
  std::ofstream(ctx_->resource_dir / "scenes" / "a.scene") << "{}";
  std::ofstream(ctx_->resource_dir / "scenes" / "b.scene") << "{}";
  std::ofstream(ctx_->resource_dir / "scenes" / "b.scene.thumbnail.png") << "png";

  fire("menu.file.open");
  const std::string dialog = root_ + "_dialog";
  auto at = [&](const std::string& path) { return ctx_->ui_objects.at(dialog + path); };
  auto selected = [&](const char* item) {
    return at(std::string(".vbox.body.files.") + item)->get_as<bool>("selected"_key, false);
  };
  auto thumbnail = [&] { return at(".vbox.body.preview.thumbnail")->get_as<std::string>("src"_key, std::string{}); };

  fire_at(dialog + ".vbox.body.files.f0", "changed"_key);
  EXPECT_TRUE(selected("f0"));
  EXPECT_EQ(thumbnail(), "");

  fire_at(dialog + ".vbox.body.files.f1", "changed"_key);
  EXPECT_FALSE(selected("f0"));
  EXPECT_TRUE(selected("f1"));
  EXPECT_EQ(thumbnail(), "scenes/b.scene.thumbnail.png");

  // The widget toggles itself off on a second click; it stays selected.
  (*at(".vbox.body.files.f1"))["selected"_key] = false;
  fire_at(dialog + ".vbox.body.files.f1", "changed"_key);
  EXPECT_TRUE(selected("f1"));

  (*at(".vbox.path"))["value"_key] = std::string{"scenes/other.scene"};
  fire_at(dialog + ".vbox.path", "changed"_key);
  EXPECT_FALSE(selected("f1"));
  EXPECT_EQ(thumbnail(), "");
}

TEST_F(EditorShellTest, OpenDialogLaysOutListPreviewAndButtons) {
  std::filesystem::create_directories(ctx_->resource_dir / "scenes");
  for (int i = 0; i < 20; ++i)
    std::ofstream(ctx_->resource_dir / "scenes" / ("s" + std::to_string(i) + ".scene")) << "{}";
  fire("menu.file.open");
  const std::string dialog = root_ + "_dialog";

  ImGuiContext* imgui = ImGui::CreateContext();
  ImGuiIO& io = ImGui::GetIO();
  io.IniFilename = nullptr;
  io.DisplaySize = ImVec2(1280.0f, 720.0f);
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
      ctx_->current_top_level_key = bison::key_t{dialog};
      renderer.render_session(*ctx_->top_level_objects.at(bison::key_t{dialog}), *ctx_);
      wish::detail::current_context = nullptr;
      renderer.end_frame();
    }
    auto size = [&](const std::string& path) { return ctx_->ui_objects.at(dialog + path)->last_rendered_size(); };
    EXPECT_GE(size(".vbox.body").y, 200.0f);
    EXPECT_GE(size(".vbox.body.files").y, 200.0f);
    EXPECT_GE(size(".vbox.body.preview").y, 200.0f);
    // The enclosing column must make room for the row, or it clips it and
    // pushes the buttons out.
    EXPECT_GE(size(".vbox").y, size(".vbox.body").y + size(".vbox.path").y + size(".vbox.buttons").y);
  }
  ImGui::DestroyContext(imgui);
}

// ── History panel and save points (spec/29_undo_history) ────────────────────

TEST_F(EditorShellTest, HistoryPanelIsDockedWithTheInspector) {
  ASSERT_NE(shell_->history(), nullptr);
  ASSERT_TRUE(shell_->panel_paths().count("history"));
  const std::string& history_path = shell_->panel_paths().at("history");
  const std::string& inspector_path = shell_->panel_paths().at("inspector");
  bool same_area = false;
  for (auto& [path, elem] : ctx_->ui_objects)
    if (path.rfind(root_ + ".layout", 0) == 0 && elem->class_key() == "DockArea"_key) {
      const std::string windows = elem->get_as<std::string>("windows"_key, std::string{}) + "\n";
      if (windows.find(history_path + "\n") != std::string::npos &&
          windows.find(inspector_path + "\n") != std::string::npos) {
        same_area = true;
        EXPECT_EQ(elem->get_as<std::string>("focused"_key, std::string{}), inspector_path);
      }
    }
  EXPECT_TRUE(same_area);
  EXPECT_EQ(genie::kEditorDockLayoutVersion, 14); // bumped with the default arrangement
}

TEST_F(EditorShellTest, PerformancePanelCollectsOnlyWhileShown) {
  auto& monitor = bdg::genie::perf::monitor::instance();
  auto panel = ctx_->ui_objects.at(shell_->panel_paths().at("performance"));
  EXPECT_FALSE(panel->get_as<bool>("visible"_key, true));
  EXPECT_FALSE(monitor.enabled());
  fire("menu.window.performance");
  EXPECT_TRUE(panel->get_as<bool>("visible"_key, false));
  EXPECT_TRUE(monitor.enabled());
  fire("menu.window.performance");
  EXPECT_FALSE(monitor.enabled());
  fire("menu.window.performance");
  fire("menu.window.reset");
  EXPECT_FALSE(monitor.enabled());
}

// A refresh must not make an idle editor draw (it would measure itself).
TEST_F(EditorShellTest, PerformanceRefreshRequestsNoFrame) {
  auto& monitor = bdg::genie::perf::monitor::instance();
  fire("menu.window.performance");
  monitor.begin_frame();
  monitor.end_frame();
  server_->pump_editor_events(); // drain what the setup queued
  monitor.begin_frame();
  monitor.end_frame();
  std::this_thread::sleep_for(genie::server::kPerfRefreshInterval);
  auto dirty = [&] { return bdg::wish::context_rlock{*session_}->dirty.load(); };
  const auto before = dirty();
  server_->pump_editor_events();
  EXPECT_LE(dirty(), before); // the render loop may have drawn one down
  fire("menu.window.performance");
}

TEST_F(EditorShellTest, WindowMenuTogglesHistory) {
  auto history = ctx_->ui_objects.at(shell_->panel_paths().at("history"));
  fire("menu.window.history");
  EXPECT_FALSE(history->get_as<bool>("visible"_key, true));
  fire("menu.window.history");
  EXPECT_TRUE(history->get_as<bool>("visible"_key, false));
}

TEST_F(EditorShellTest, SaveAndSaveAsRecordSavePointsAndStatusTracksUnsaved) {
  auto save_as = [&](const std::string& path) {
    fire("menu.file.save_as");
    std::string dialog = root_ + "_dialog";
    (*ctx_->ui_objects.at(dialog + ".vbox.path"))["value"_key] = path;
    auto ok = ctx_->ui_objects.at(dialog + ".vbox.buttons.ok");
    handler()->on_event((*ok)["__wish_id"_key].as<bison::key_t>(), "clicked"_key, dynamic{});
  };
  save_as("scenes/one.scene");
  ctx_->editor_manager->select(a_);
  fire("menu.edit.delete");
  EXPECT_NE(widget("menu.status")->get_as<std::string>("text"_key, std::string{}).find(" *"), std::string::npos);
  save_as("scenes/two.scene");
  fire("menu.file.save"); // same file, same position: no new point
  auto points = ctx_->editor_manager->history(10).save_points;
  ASSERT_EQ(points.size(), 2u);
  EXPECT_EQ(points[0].path, "scenes/one.scene");
  EXPECT_EQ(points[0].position, 0u);
  EXPECT_EQ(points[1].path, "scenes/two.scene");
  EXPECT_EQ(points[1].position, 1u);
  EXPECT_EQ(widget("menu.status")->get_as<std::string>("text"_key, std::string{}).find(" *"), std::string::npos);
}

TEST_F(EditorShellTest, OpenRecordsAnOpenedPoint) {
  fire("menu.file.save_as");
  std::string dialog = root_ + "_dialog";
  auto ok = ctx_->ui_objects.at(dialog + ".vbox.buttons.ok");
  handler()->on_event((*ok)["__wish_id"_key].as<bison::key_t>(), "clicked"_key, dynamic{});
  fire("menu.file.open");
  ok = ctx_->ui_objects.at(dialog + ".vbox.buttons.ok");
  (*ctx_->ui_objects.at(dialog + ".vbox.path"))["value"_key] = std::string{"scenes/Demo.scene"};
  handler()->on_event((*ok)["__wish_id"_key].as<bison::key_t>(), "clicked"_key, dynamic{});
  auto points = ctx_->editor_manager->history(10).save_points;
  ASSERT_EQ(points.size(), 1u);
  EXPECT_TRUE(points[0].opened);
  EXPECT_EQ(points[0].path, "scenes/Demo.scene");
}

TEST_F(EditorShellTest, FailedSaveRecordsNothing) {
  fire("menu.file.save_as");
  std::string dialog = root_ + "_dialog";
  // A directory where the file should go makes the write fail.
  std::filesystem::create_directories(ctx_->resource_dir / "scenes" / "dir.scene");
  (*ctx_->ui_objects.at(dialog + ".vbox.path"))["value"_key] = std::string{"scenes/dir.scene"};
  auto ok = ctx_->ui_objects.at(dialog + ".vbox.buttons.ok");
  handler()->on_event((*ok)["__wish_id"_key].as<bison::key_t>(), "clicked"_key, dynamic{});
  EXPECT_TRUE(ctx_->editor_manager->history(10).save_points.empty());
}

TEST_F(EditorShellTest, UndoMenuShowsTheDescriptiveLabel) {
  ctx_->editor_manager->select(a_);
  fire("menu.edit.delete");
  ctx_->event_manager->dispatch();
  EXPECT_EQ(widget("menu.edit.undo")->get_as<std::string>("label"_key, std::string{}), "&Undo Delete \"A\"");
}

TEST_F(EditorShellTest, NewSceneStartsEmptyWithOneLayer) {
  fire("menu.file.new");
  EXPECT_FALSE(ctx_->scene_manager->find("Demo"_key)) << "replaced";
  EXPECT_EQ(ctx_->scene_manager->active(), "untitled"_key);
  ASSERT_TRUE(ctx_->scene_manager->find("untitled"_key));
  EXPECT_EQ(layer_object_count(*ctx_, "untitled"_key), 0u);
  int layers = 0;
  ctx_->scene_manager->find("untitled"_key)->for_each_layer_ordered([&](bison::key_t, genie::layer&) { ++layers; });
  EXPECT_EQ(layers, 1);
}

TEST_F(EditorShellTest, SaveAsNeverSuggestsAnotherScenesFileForANewScene) {
  std::filesystem::create_directories(ctx_->resource_dir / "scenes");
  std::filesystem::copy_file(ctx_->resource_dir / "scene.bin", ctx_->resource_dir / "scenes/village.scene");
  ctx_->editor_manager->request_open_scene("scenes/village.scene");
  server_->pump_editor_events();
  const auto suggested = [&] {
    fire("menu.file.save"); // never saved: Save As opens
    const std::string dialog = root_ + "_dialog";
    const auto path = ctx_->ui_objects.at(dialog + ".vbox.path")->get_as<std::string>("value"_key, std::string{});
    fire_at(dialog + ".vbox.buttons.ok");
    fire_at(dialog, "closed"_key);
    return path;
  };
  fire("menu.file.new");
  EXPECT_EQ(widget("scene.view")->get_as<std::string>("scene"_key, std::string{}), "untitled");
  EXPECT_EQ(suggested(), "scenes/untitled.scene");
  fire("menu.file.new");
  EXPECT_EQ(suggested(), "scenes/untitled_2.scene") << "the first one was saved";
}

// ── Frame Selected ───────────────────────────────────────────────────────────

TEST(FrameCameraTest, CentersAndFitsWithMargin) {
  genie::rect bounds{{-50.0f, 0.0f}, {50.0f, 20.0f}};
  auto [center, zoom] = genie::frame_camera(bounds, 600.0f, 400.0f, 1.0f);
  EXPECT_FLOAT_EQ(center.x, 0.0f);
  EXPECT_FLOAT_EQ(center.y, 10.0f);
  EXPECT_FLOAT_EQ(zoom, 600.0f / 120.0f);
  // A point (no extent) keeps the zoom; an unknown view size too.
  EXPECT_FLOAT_EQ(genie::frame_camera({{5, 5}, {5, 5}}, 600, 400, 2.0f).second, 2.0f);
  EXPECT_FLOAT_EQ(genie::frame_camera(bounds, 0, 0, 3.0f).second, 3.0f);
}

TEST_F(EditorShellTest, FrameSelectedMovesTheCameraToTheSelection) {
  if (auto* pose = dynamic_cast<genie::pose_component*>(resolve(a_)->find_component("PoseComponent"_key)))
    pose->set_position(100.0f, 40.0f);
  ctx_->editor_manager->select(a_);
  fire("scene.bar.frame");
  auto cam = widget("scene.view")->get_as<std::vector<float>>("camera_position"_key, std::vector<float>{});
  ASSERT_EQ(cam.size(), 2u);
  EXPECT_FLOAT_EQ(cam[0], 100.0f);
  EXPECT_FLOAT_EQ(cam[1], 40.0f);
}

// ── Play mode ────────────────────────────────────────────────────────────────

TEST_F(EditorShellTest, StartsInEditModeAndThePlayButtonsDriveIt) {
  using ps = genie::editor_manager::play_state;
  EXPECT_EQ(ctx_->editor_manager->current_play_state(*ctx_), ps::editing);
  fire("toolbar.play");
  EXPECT_EQ(ctx_->editor_manager->current_play_state(*ctx_), ps::playing);
  EXPECT_TRUE(widget("toolbar.play")->get_as<bool>("checked"_key, false));
  EXPECT_EQ(widget("scene")->get_as<std::string>("title"_key, ""), "Scene  - Playing");
  fire("toolbar.pause");
  EXPECT_EQ(ctx_->editor_manager->current_play_state(*ctx_), ps::paused);
  EXPECT_TRUE(widget("toolbar.pause")->get_as<bool>("checked"_key, false));
  fire("menu.edit.play"); // Stop
  EXPECT_EQ(ctx_->editor_manager->current_play_state(*ctx_), ps::editing);
  EXPECT_EQ(widget("scene")->get_as<std::string>("title"_key, ""), "Scene");
  EXPECT_EQ(widget("menu.edit.play")->get_as<std::string>("shortcut"_key, ""), "Ctrl+P");
}

// What play mode creates or changes is temporary: no way of saving writes it.
TEST_F(EditorShellTest, PlayModeSavesNothing) {
  const std::string dialog = root_ + "_dialog";
  fire("menu.file.save_as");
  (*ctx_->ui_objects.at(dialog + ".vbox.path"))["value"_key] = std::string{"scenes/one.scene"};
  fire_at(dialog + ".vbox.buttons.ok");
  fire_at(dialog, "closed"_key);
  const auto file = [&] {
    std::ifstream in(ctx_->resource_dir / "scenes/one.scene", std::ios::binary);
    return std::string{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
  };
  const std::string before = file();
  ASSERT_FALSE(before.empty());

  fire("toolbar.play");
  EXPECT_FALSE(widget("menu.file.save")->get_as<bool>("enabled"_key, true));
  EXPECT_FALSE(widget("menu.file.save_as")->get_as<bool>("enabled"_key, true));
  ctx_->editor_manager->select(a_);
  fire("menu.edit.delete"); // the played scene now differs from the file
  ASSERT_EQ(resolve(a_), nullptr);
  fire("menu.file.save");
  fire("menu.file.save_as");
  EXPECT_FALSE(ctx_->top_level_objects.count(bison::key_t{dialog})) << "Save As does not open";
  EXPECT_EQ(file(), before);

  fire("toolbar.play"); // Stop
  EXPECT_NE(resolve(a_), nullptr);
  EXPECT_TRUE(widget("menu.file.save")->get_as<bool>("enabled"_key, false));
  EXPECT_TRUE(widget("menu.file.save_as")->get_as<bool>("enabled"_key, false));
}

// ── The shell follows the editor's active scene (spec/22_mcp_server) ─────────

TEST_F(EditorShellTest, ViewFollowsTheActiveSceneAndLeavesAnUnloadedOne) {
  auto& em = *ctx_->editor_manager;
  em.execute(*ctx_, std::make_unique<genie::create_scene_command>("Other", std::vector<std::string>{"L2"}));
  em.set_active_scene("Other"_key);
  server_->pump_editor_events();
  EXPECT_EQ(widget("scene.view")->get_as<std::string>("scene"_key, std::string{}), "Other");

  // Undoing the creation unloads the scene: the view moves to a loaded one.
  em.undo(*ctx_);
  server_->pump_editor_events();
  EXPECT_EQ(widget("scene.view")->get_as<std::string>("scene"_key, std::string{}), "Demo");
}

TEST_F(EditorShellTest, TheSceneFileFollowsTheShownScene) {
  auto& em = *ctx_->editor_manager;
  const auto status = [&] { return widget("menu.status")->get_as<std::string>("text"_key, std::string{}); };
  em.mark_saved("Demo"_key, "scenes/demo.scene", /*opened=*/true);
  em.execute(*ctx_, std::make_unique<genie::create_scene_command>("Other", std::vector<std::string>{"L2"}));
  em.set_active_scene("Demo"_key);
  server_->pump_editor_events();
  EXPECT_NE(status().find("scenes/demo.scene"), std::string::npos) << status();

  // A new scene has no file: it must not inherit (and overwrite) Demo's.
  em.set_active_scene("Other"_key);
  server_->pump_editor_events();
  EXPECT_EQ(status().find("scenes/demo.scene"), std::string::npos) << status();

  // Going back restores it, even after the history was cleared.
  em.clear_history();
  em.set_active_scene("Demo"_key);
  server_->pump_editor_events();
  EXPECT_NE(status().find("scenes/demo.scene"), std::string::npos) << status();
}

TEST_F(EditorShellTest, ARequestedPanelIsShownAndFocused) {
  auto& em = *ctx_->editor_manager;
  const auto before = widget("game")->get_as<int32_t>("focus_request"_key, 0);
  em.request_panel("game");
  server_->pump_editor_events();
  EXPECT_EQ(widget("game")->get_as<int32_t>("focus_request"_key, 0), before + 1);
  server_->pump_editor_events();
  EXPECT_EQ(widget("game")->get_as<int32_t>("focus_request"_key, 0), before + 1); // once
}

TEST_F(EditorShellTest, ARequestedViewMovesTheSceneCamera) {
  auto& em = *ctx_->editor_manager;
  genie::view_request request;
  request.center = genie::vec2{30.0f, -40.0f};
  request.zoom = 2.5f;
  em.request_view(request);
  server_->pump_editor_events();
  auto view = widget("scene.view");
  EXPECT_EQ(view->get_as<std::vector<float>>("camera_position"_key, {}), (std::vector<float>{30.0f, -40.0f}));
  EXPECT_FLOAT_EQ(view->get_as<float>("camera_zoom"_key, 0.0f), 2.5f);
}

// ── Camera parallax (spec/25_camera_parallax/PLAN.md step 7) ────────────────

TEST_F(EditorShellTest, FrameSelectedOnFarLayerFitsItsOnScreenSize) {
  genie::object* obj = resolve(a_);
  if (auto* pose = dynamic_cast<genie::pose_component*>(obj->find_component("PoseComponent"_key)))
    pose->set_position(100.0f, 40.0f);
  auto mesh = dynamic::create_instance("genie"_key, "SpriteComponent"_key);
  (*mesh)["width"_key] = 100.0f;
  (*mesh)["height"_key] = 20.0f;
  obj->set_component("SpriteComponent"_key, mesh);
  genie::layer* lyr = genie::resolve_layer(*ctx_, "Demo"_key, "L"_key);
  ASSERT_NE(lyr, nullptr);
  (*lyr)["camera_distance"_key] = 2.0f;

  auto view = widget("scene.view");
  (*view)["__view_width"_key] = int32_t{600};
  (*view)["__view_height"_key] = int32_t{400};
  ctx_->editor_manager->select(a_);
  fire("scene.bar.frame");

  // Centred on the object (layers coincide at the camera centre); the layer
  // zoom that fits it is 600 / 120 = 5, i.e. a camera zoom of 10 at half scale.
  auto cam = view->get_as<std::vector<float>>("camera_position"_key, std::vector<float>{});
  ASSERT_EQ(cam.size(), 2u);
  EXPECT_FLOAT_EQ(cam[0], 100.0f);
  EXPECT_FLOAT_EQ(cam[1], 40.0f);
  EXPECT_FLOAT_EQ(view->get_as<float>("camera_zoom"_key, 0.0f), 10.0f);
}

TEST_F(EditorShellTest, TilesPanelDocksBesideInspector) {
  std::string area;
  for (auto& [path, elem] : ctx_->ui_objects)
    if (path.rfind(root_ + ".layout", 0) == 0 && elem->class_key() == "DockArea"_key) {
      auto windows = elem->get_as<std::string>("windows"_key, std::string{});
      if (windows.find(shell_->panel_paths().at("inspector")) != std::string::npos)
        area = windows;
    }
  EXPECT_NE(area.find(shell_->panel_paths().at("tiles")), std::string::npos);
}

TEST_F(EditorShellTest, ToolbarPivotMenuSetsThePivotModeAndItsLabel) {
  fire("toolbar.pivot.p1");
  EXPECT_EQ(ctx_->editor_manager->current_pivot_mode(), genie::pivot_mode::individual);
  EXPECT_EQ(widget("toolbar.pivot")->get_as<std::string>("label"_key, ""), "Individual");
  EXPECT_TRUE(widget("toolbar.pivot.p1")->get_as<bool>("checked"_key, false));
  EXPECT_FALSE(widget("toolbar.pivot.p0")->get_as<bool>("checked"_key, true));
}

// ── Unsaved changes ──────────────────────────────────────────────────────────

TEST_F(EditorShellTest, NewSceneAsksBeforeDroppingUnsavedChanges) {
  delete_a();
  fire("menu.file.new");
  answer_prompt("cancel");
  EXPECT_TRUE(ctx_->editor_manager->can_undo()) << "nothing was replaced";
  fire("menu.file.new");
  answer_prompt("discard");
  EXPECT_FALSE(ctx_->editor_manager->can_undo());
}

TEST_F(EditorShellTest, ClosingTheWindowQuitsAtOnceWhenNothingIsUnsaved) {
  int quits = 0;
  ctx_->on_quit_requested = [&] { ++quits; };
  ASSERT_TRUE(ctx_->on_close_requested);
  ctx_->on_close_requested(*ctx_);
  EXPECT_EQ(quits, 1);
  EXPECT_FALSE(prompting());
}

TEST_F(EditorShellTest, ClosingWithUnsavedChangesSavesAsThenQuits) {
  int quits = 0;
  ctx_->on_quit_requested = [&] { ++quits; };
  delete_a();
  ctx_->on_close_requested(*ctx_);
  EXPECT_EQ(quits, 0);
  answer_prompt("save"); // never saved: Save As opens
  const std::string dialog = root_ + "_dialog";
  fire_at(dialog + ".vbox.buttons.ok");
  EXPECT_EQ(quits, 0) << "quits once the dialog has closed";
  fire_at(dialog, "closed"_key);
  EXPECT_EQ(quits, 1);
  EXPECT_TRUE(std::filesystem::exists(ctx_->resource_dir / "scenes" / "Demo.scene"));
}

TEST_F(EditorShellTest, ARequestedSceneOpensAfterAskingAboutUnsavedChanges) {
  auto& em = *ctx_->editor_manager;
  std::filesystem::copy_file(ctx_->resource_dir / "scene.bin", ctx_->resource_dir / "other.scene");
  delete_a();
  em.request_open_scene("other.scene");
  server_->pump_editor_events();
  EXPECT_EQ(layer_object_count(*ctx_), 0u);
  answer_prompt("discard");
  ASSERT_TRUE(ctx_->scene_manager->find("other"_key));
  EXPECT_EQ(layer_object_count(*ctx_, "other"_key), 1u) << "the file's scene, not the edited one";
  EXPECT_EQ(em.scene_path("other"_key), "other.scene");
  server_->pump_editor_events();
  EXPECT_FALSE(prompting()) << "one request opens once";
}

TEST_F(EditorShellTest, ARequestedSceneOpensWithoutAnyOtherChange) {
  auto& em = *ctx_->editor_manager;
  std::filesystem::copy_file(ctx_->resource_dir / "scene.bin", ctx_->resource_dir / "other.scene");
  server_->pump_editor_events(); // nothing else is left to refresh the shell
  em.request_open_scene("other.scene");
  server_->pump_editor_events();
  EXPECT_FALSE(prompting());
  EXPECT_EQ(em.scene_path("other"_key), "other.scene");
}

TEST_F(EditorShellTest, AnOpenedSceneIsNamedAfterItsFile) {
  auto& em = *ctx_->editor_manager;
  auto& scenes = *ctx_->scene_manager;
  const auto copy_scene = [&](const std::string& to) {
    std::filesystem::create_directories((ctx_->resource_dir / to).parent_path());
    std::filesystem::copy_file(ctx_->resource_dir / "scene.bin", ctx_->resource_dir / to);
  };
  const auto open = [&](const std::string& path) {
    em.request_open_scene(path);
    server_->pump_editor_events();
    server_->pump_editor_events();
  };
  const auto shown = [&] { return widget("scene.view")->get_as<std::string>("scene"_key, std::string{}); };
  copy_scene("a/cave.scene");
  copy_scene("b/cave.scene");
  copy_scene("b/lake.scene");

  open("a/cave.scene");
  EXPECT_EQ(shown(), "cave");
  EXPECT_EQ(em.active_scene(), "cave"_key);
  EXPECT_EQ(scenes.active(), "cave"_key);
  EXPECT_FALSE(scenes.find("Demo"_key)) << "replaced";
  const std::string status = widget("menu.status")->get_as<std::string>("text"_key, std::string{});
  EXPECT_EQ(status.rfind("cave (a/cave.scene)", 0), 0u) << status;

  open("b/cave.scene"); // the name is the edited scene's own
  EXPECT_EQ(shown(), "cave");
  EXPECT_EQ(em.scene_path("cave"_key), "b/cave.scene");

  open("missing.scene");
  EXPECT_EQ(shown(), "cave") << "a failed open changes nothing";
  EXPECT_TRUE(scenes.find("cave"_key));
  EXPECT_FALSE(scenes.find("missing"_key));

  const auto lake = scenes.create("lake"_key); // another loaded scene
  open("b/lake.scene");
  EXPECT_EQ(shown(), "lake_2");
  EXPECT_EQ(scenes.find("lake"_key), lake);
}

TEST_F(EditorShellTest, ViewMenuTogglesTheWorld) {
  EXPECT_TRUE(ctx_->editor_manager->show_world());
  fire("menu.view.world");
  EXPECT_FALSE(ctx_->editor_manager->show_world());
  EXPECT_FALSE(widget("menu.view.world")->get_as<bool>("checked"_key, true));
}

TEST_F(EditorShellTest, DefaultTabOrderOfTheDockedPanels) {
  auto tabs = [&](std::initializer_list<const char*> names) {
    std::string out;
    for (const char* n : names)
      out += (out.empty() ? "" : "\n") + shell_->panel_paths().at(n);
    return out;
  };
  const std::string right = tabs({"inspector", "tiles", "sketch", "history"});
  const std::string bottom = tabs({"assets", "world", "animation", "navigation", "log", "performance"});
  int found = 0;
  for (auto& [path, elem] : ctx_->ui_objects)
    if (path.rfind(root_ + ".layout", 0) == 0 && elem->class_key() == "DockArea"_key) {
      const std::string windows = elem->get_as<std::string>("windows"_key, std::string{});
      if (windows == right || windows == bottom)
        ++found;
    }
  EXPECT_EQ(found, 2);
}

TEST_F(EditorShellTest, ToolbarSwitchesBetweenLocalAndGlobalGizmoAxes) {
  EXPECT_EQ(ctx_->editor_manager->current_gizmo_space(), genie::gizmo_space::local);
  fire("toolbar.space");
  EXPECT_EQ(ctx_->editor_manager->current_gizmo_space(), genie::gizmo_space::world);
  EXPECT_EQ(widget("toolbar.space")->get_as<std::string>("label"_key, ""), "Global");
  fire("toolbar.space");
  EXPECT_EQ(widget("toolbar.space")->get_as<std::string>("label"_key, ""), "Local");
}

// ── Default layout, rendered headlessly ──────────────────────────────────

TEST_F(EditorShellTest, TheInspectorIsTheRightDockAreasActiveTabAtStartup) {
  ImGuiContext* imgui = ImGui::CreateContext();
  ImGuiIO& io = ImGui::GetIO();
  io.IniFilename = nullptr;
  io.ConfigFlags |= ImGuiConfigFlags_DockingEnable;
  io.DisplaySize = ImVec2(1280.0f, 720.0f);
  io.DeltaTime = 1.0f / 60.0f;
  unsigned char* pixels;
  int w, h;
  io.Fonts->GetTexDataAsRGBA32(&pixels, &w, &h);
  io.Fonts->SetTexID(ImTextureID{1});
  {
    wish::imgui_renderer renderer;
    // The server loop's order: dock hosts first, then every other top level.
    auto is_host = [](const wish::ui_element_ptr& e) {
      return e->class_key() == "DockLayout"_key || e->class_key() == "DockSpaceViewport"_key;
    };
    for (int frame = 0; frame < 12; ++frame) {
      renderer.begin_frame();
      wish::detail::current_context = ctx_;
      for (bool hosts : {true, false})
        for (const auto& [key, win] : ctx_->top_level_objects)
          if (win && is_host(win) == hosts) {
            ctx_->current_top_level_key = key;
            renderer.render_session(*win, *ctx_);
          }
      wish::detail::current_context = nullptr;
      renderer.end_frame();
    }
    const ImGuiWindow* inspector = nullptr;
    for (const ImGuiWindow* window : ImGui::GetCurrentContext()->Windows)
      if (std::string(window->Name).rfind("Inspector###", 0) == 0 && std::string(window->Name).find('/') == std::string::npos)
        inspector = window;
    ASSERT_NE(inspector, nullptr);
    ASSERT_NE(inspector->DockNode, nullptr);
    ASSERT_NE(inspector->DockNode->VisibleWindow, nullptr);
    EXPECT_STREQ(inspector->DockNode->VisibleWindow->Name, inspector->Name);
  }
  ImGui::DestroyContext(imgui);
}

TEST_F(EditorShellTest, ViewModeMenuPicksThePitch) {
  auto& em = *ctx_->editor_manager;
  const auto checked = [&](const std::string& item) {
    return widget("scene.bar.pitch." + item)->get_as<bool>("checked"_key, false);
  };
  const auto label = [&] { return widget("scene.bar.pitch")->get_as<std::string>("label"_key, ""); };
  EXPECT_EQ(widget("scene.bar.pitch")->class_key(), "MenuButton"_key);
  EXPECT_EQ(em.scene_view_pitch(), genie::view_pitch::top);

  fire("scene.bar.pitch.p1");
  EXPECT_EQ(em.scene_view_pitch(), genie::view_pitch::side);
  EXPECT_EQ(em.current_tile_surface(), genie::tile_surface::wall);
  EXPECT_EQ(label(), "Side");
  EXPECT_TRUE(checked("p1"));
  EXPECT_FALSE(checked("p0"));
  fire("scene.bar.pitch.p2");
  EXPECT_EQ(em.scene_view_pitch(), genie::view_pitch::isometric);
  fire("scene.bar.pitch.p0");
  EXPECT_EQ(em.scene_view_pitch(), genie::view_pitch::top);
  EXPECT_EQ(label(), "Top");
}

TEST_F(EditorShellTest, View3dButtonTogglesTheSceneViewsPerspective) {
  const auto label = [&] { return widget("scene.bar.view3d")->get_as<std::string>("label"_key, ""); };
  EXPECT_FALSE(ctx_->editor_manager->view_perspective());
  EXPECT_EQ(label(), "2D");
  fire("scene.bar.view3d");
  EXPECT_TRUE(ctx_->editor_manager->view_perspective());
  EXPECT_EQ(label(), "3D");
  fire("menu.view.view3d");
  EXPECT_FALSE(ctx_->editor_manager->view_perspective());
}

// ── Scene views (spec/21_editor_ux/DESIGN.md section 4.1) ───────────────────

TEST_F(EditorShellTest, SceneViewsAreWindowsWithTheirOwnView) {
  auto& em = *ctx_->editor_manager;
  auto open = [&](const std::string& window) { return widget(window)->get_as<bool>("visible"_key, true); };
  EXPECT_TRUE(open("scene"));
  for (const char* window : {"scene2", "scene3", "scene4"}) {
    EXPECT_FALSE(open(window)) << window;
    EXPECT_EQ(widget(std::string{window} + ".view")->get_as<std::string>("scene"_key, ""), "Demo");
  }

  // Opened for the first time, a view starts where the active one is.
  (*widget("scene.view"))["camera_position"_key] = std::vector<float>{30.0f, 40.0f};
  (*widget("scene.view"))["camera_zoom"_key] = 2.0f;
  fire("menu.window.scene2");
  ASSERT_TRUE(open("scene2"));
  EXPECT_EQ(widget("scene2.view")->get_as<std::vector<float>>("camera_position"_key, {}),
      (std::vector<float>{30.0f, 40.0f}));
  EXPECT_FLOAT_EQ(widget("scene2.view")->get_as<float>("camera_zoom"_key, 0.0f), 2.0f);
  EXPECT_EQ(widget("scene.bar.pitch")->get_as<std::string>("label"_key, ""), "Top");
  EXPECT_EQ(widget("scene2.bar.pitch")->get_as<std::string>("label"_key, ""), "Side");

  // A view's bar changes that view only, and makes it the menus' one.
  fire("scene2.bar.mode.m1");
  EXPECT_EQ(em.active_view(), 1);
  EXPECT_NE(em.current_debug_view(1), genie::viewport_debug_view::normal);
  EXPECT_EQ(em.current_debug_view(0), genie::viewport_debug_view::normal);
  fire("menu.view.view3d");
  EXPECT_TRUE(em.view_perspective(1));
  EXPECT_FALSE(em.view_perspective(0));

  // Closing it hands the menus back to an open one.
  fire("menu.window.scene2");
  EXPECT_FALSE(open("scene2"));
  EXPECT_EQ(em.active_view(), 0);
}
