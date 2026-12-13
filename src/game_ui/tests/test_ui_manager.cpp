// MIT License © 2026 Binary Dice Games
//
// ui_manager's layout pass (spec/44_game_ui/DESIGN.md sections 4, 5).
#include <gtest/gtest.h>

#include "src/game_ui/ui_components.hpp"
#include "src/game_ui/ui_manager.hpp"
#include "src/math/field_vector_view.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/sprite_component.hpp"
#include "src/scene/object.hpp"
#include "src/scene/pose_component.hpp"
#include "src/scene/scene.hpp"
#include "src/scene/text_component.hpp"
#include "src/server/genie_registry.hpp"

#include <memory>
#include <string>

using namespace bdg::genie;
using namespace bdg::bison;

namespace {

template <typename T>
T& add(object& obj, bdg::bison::key_t klass) {
  auto comp = dynamic::instantiate<T>("genie"_key, klass);
  obj.set_component(klass, dynamic_ptr{std::static_pointer_cast<dynamic>(comp)});
  return *comp;
}

dynamic_ptr as_ptr(const std::shared_ptr<object>& o) {
  return dynamic_ptr{std::static_pointer_cast<dynamic>(o)};
}

vec2 position_of(object& obj) {
  return read_vec2_or(obj.find_component("PoseComponent"_key)->findField("position"_key), {0.0f, 0.0f});
}

class UiManagerTest : public ::testing::Test {
 protected:
  void SetUp() override {
    register_engine_classes();
    sc = dynamic::instantiate<scene>("genie"_key, "Scene"_key);
    lyr = dynamic::instantiate<layer>("genie"_key, "Layer"_key);
    (*lyr)["screen_space"_key] = true;
    sc->add_layer("UI"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(lyr)});
    canvas_obj = object::create("Canvas");
    add<pose_component>(*canvas_obj, "PoseComponent"_key);
    canvas = &add<ui_canvas_component>(*canvas_obj, "UiCanvasComponent"_key);
    (*canvas)["scale_mode"_key] = "ConstantLayerUnits"_key;
    lyr->add_object("Canvas"_key, as_ptr(canvas_obj));
    mgr = ui_manager::instantiate();
  }

  /// A child element of @p parent with a pose and a rect.
  std::shared_ptr<object> element(object& parent, const std::string& name, ui_rect_component** rc_out = nullptr) {
    auto obj = object::create(name);
    add<pose_component>(*obj, "PoseComponent"_key);
    auto& rc = add<ui_rect_component>(*obj, "UiRectComponent"_key);
    if (rc_out)
      *rc_out = &rc;
    parent.add_child(bdg::bison::key_t{name}, as_ptr(obj));
    return obj;
  }

  void run() { mgr->layout(*sc, viewport, measure); }

  scene_ptr sc;
  std::shared_ptr<layer> lyr;
  std::shared_ptr<object> canvas_obj;
  ui_canvas_component* canvas = nullptr;
  ui_manager_ptr mgr;
  ui_viewport viewport{{800.0f, 600.0f}, 2.0f, {0.0f, 0.0f}, {}};
  ui_text_measurer measure;
};

} // namespace

TEST_F(UiManagerTest, ScreenCanvasCoversTheViewAndAnchorsPlaceChildren) {
  ui_rect_component* rc = nullptr;
  auto badge = element(*canvas_obj, "Badge", &rc);
  rc->set_anchors({1.0f, 0.0f}, {1.0f, 0.0f}); // top-right corner
  rc->set_offsets({-50.0f, 10.0f}, {-10.0f, 30.0f});
  auto& mesh = add<sprite_component>(*badge, "SpriteComponent"_key);
  run();
  // 800 x 600 px at zoom 2: a 400 x 300 layer-unit view, centred.
  EXPECT_EQ(mgr->last_stats().canvases, 1);
  EXPECT_EQ(mgr->last_stats().elements, 1);
  const vec2 p = position_of(*badge);
  EXPECT_NEAR(p.x, 200.0f - 30.0f, 1e-4f); // pivot at the centre of [150, 190]
  EXPECT_NEAR(p.y, -150.0f + 20.0f, 1e-4f);
  EXPECT_FLOAT_EQ(mesh.width(), 40.0f);
  EXPECT_FLOAT_EQ(mesh.height(), 20.0f);
  const rect local = rc->laid_out_rect();
  EXPECT_FLOAT_EQ(local.min.x, -20.0f);
  EXPECT_FLOAT_EQ(local.max.y, 10.0f);
}

TEST_F(UiManagerTest, CleanCanvasWritesNothing) {
  ui_rect_component* rc = nullptr;
  auto panel = element(*canvas_obj, "Panel", &rc);
  rc->set_anchors({0.0f, 0.0f}, {1.0f, 1.0f});
  rc->set_offsets({10.0f, 10.0f}, {-10.0f, -10.0f});
  add<sprite_component>(*panel, "SpriteComponent"_key);
  add<text_component>(*panel, "TextComponent"_key);
  run();
  EXPECT_GT(mgr->last_stats().writes, 0);
  run();
  EXPECT_EQ(mgr->last_stats().writes, 0);
  EXPECT_EQ(mgr->last_stats().elements, 1);
  // A new view size is a change again.
  viewport.size_px = {1000.0f, 600.0f};
  run();
  EXPECT_GT(mgr->last_stats().writes, 0);
}

TEST_F(UiManagerTest, ReferenceResolutionScalesTheCanvasPose) {
  (*canvas)["scale_mode"_key] = "ReferenceResolution"_key;
  (*canvas)["reference_resolution"_key] = std::vector<float>{400.0f, 300.0f};
  run();
  // 800 x 600 px over a 400 x 300 reference: 2 px per unit = 1 layer unit.
  const vec2 s = read_vec2_or(canvas_obj->find_component("PoseComponent"_key)->findField("scale"_key), {0, 0});
  EXPECT_NEAR(s.x, 1.0f, 1e-5f);
  mgr->set_ui_scale(1.5f);
  run();
  const vec2 s2 = read_vec2_or(canvas_obj->find_component("PoseComponent"_key)->findField("scale"_key), {0, 0});
  EXPECT_NEAR(s2.x, 1.5f, 1e-5f);
}

TEST_F(UiManagerTest, VerticalLayoutSkipsHiddenChildren) {
  ui_rect_component* rc = nullptr;
  auto list = element(*canvas_obj, "List", &rc);
  rc->set_anchors({0.0f, 0.0f}, {0.0f, 0.0f});
  rc->set_offsets({0.0f, 0.0f}, {100.0f, 200.0f});
  auto& lc = add<ui_layout_component>(*list, "UiLayoutComponent"_key);
  lc["control_child_height"_key] = true;
  ui_rect_component* a_rc = nullptr;
  ui_rect_component* b_rc = nullptr;
  ui_rect_component* c_rc = nullptr;
  auto a = element(*list, "A", &a_rc);
  auto b = element(*list, "B", &b_rc);
  auto c = element(*list, "C", &c_rc);
  (*a)["sibling_order"_key] = 0;
  (*b)["sibling_order"_key] = 1;
  (*c)["sibling_order"_key] = 2;
  for (auto* r : {a_rc, b_rc, c_rc})
    r->set_offsets({0.0f, 0.0f}, {50.0f, 20.0f});
  (*b)["visible"_key] = false;
  run();
  EXPECT_EQ(mgr->last_stats().elements, 3); // list, A, C
  // The list's local rect is [-50,-100]..[50,100]; children stack from the top.
  EXPECT_NEAR(position_of(*a).y, -100.0f + 10.0f, 1e-4f);
  EXPECT_NEAR(position_of(*c).y, -100.0f + 30.0f, 1e-4f);
}

TEST_F(UiManagerTest, LongerTranslationGrowsAContentSizedButton) {
  // Every glyph is 10 units wide and the line 20 high.
  measure = [](text_component& text, float) -> std::optional<vec2> {
    return vec2{10.0f * static_cast<float>(text.text().size()), 20.0f};
  };
  ui_rect_component* button_rc = nullptr;
  auto button = element(*canvas_obj, "Button", &button_rc);
  (*button_rc)["size_mode_x"_key] = "Content"_key;
  (*button_rc)["size_mode_y"_key] = "Content"_key;
  auto& lc = add<ui_layout_component>(*button, "UiLayoutComponent"_key);
  lc["layout"_key] = "Horizontal"_key;
  lc["padding"_key] = std::vector<float>{8.0f, 4.0f, 8.0f, 4.0f};
  lc["control_child_height"_key] = true;
  auto& bg = add<sprite_component>(*button, "SpriteComponent"_key);
  ui_rect_component* label_rc = nullptr;
  auto label = element(*button, "Label", &label_rc);
  (*label_rc)["size_mode_x"_key] = "Content"_key;
  (*label_rc)["size_mode_y"_key] = "Content"_key;
  auto& text = add<text_component>(*label, "TextComponent"_key);
  text["text"_key] = std::string{"Play"};
  run();
  EXPECT_FLOAT_EQ(bg.width(), 4 * 10.0f + 16.0f);
  EXPECT_FLOAT_EQ(bg.height(), 20.0f + 8.0f);
  EXPECT_FLOAT_EQ(text.local_rect().max.x - text.local_rect().min.x, 40.0f);
  text["text"_key] = std::string{"Jugar ahora"};
  run();
  EXPECT_FLOAT_EQ(bg.width(), 11 * 10.0f + 16.0f);
  EXPECT_FLOAT_EQ(text.local_rect().max.x - text.local_rect().min.x, 110.0f);
}

TEST_F(UiManagerTest, NestedCanvasIsNotARoot) {
  auto inner = object::create("Inner");
  add<pose_component>(*inner, "PoseComponent"_key);
  add<ui_canvas_component>(*inner, "UiCanvasComponent"_key);
  canvas_obj->add_child("Inner"_key, as_ptr(inner));
  run();
  EXPECT_EQ(mgr->last_stats().canvases, 1);
  ASSERT_TRUE(mgr->last_viewport(*sc));
  EXPECT_EQ(*mgr->last_viewport(*sc), viewport);
}

TEST_F(UiManagerTest, NestedMasksIntersectAndClipOnlyDescendants) {
  auto mask = [&](object& obj) {
    obj.set_component("UiMaskComponent"_key,
        dynamic_ptr{std::static_pointer_cast<dynamic>(
            dynamic::instantiate<ui_mask_component>("genie"_key, "UiMaskComponent"_key))});
  };
  ui_rect_component* outer_rc = nullptr;
  auto outer = element(*canvas_obj, "Outer", &outer_rc);
  outer_rc->set_offsets({-50.0f, -50.0f}, {50.0f, 50.0f}); // [-50, 50] on both axes
  mask(*outer);
  ui_rect_component* inner_rc = nullptr;
  auto inner = element(*outer, "Inner", &inner_rc);
  inner_rc->set_anchors({1.0f, 0.5f}, {1.0f, 0.5f});
  inner_rc->set_offsets({-20.0f, -10.0f}, {20.0f, 10.0f}); // x [30, 70], y [-10, 10]
  mask(*inner);
  auto leaf = element(*inner, "Leaf");
  run();
  EXPECT_EQ(mgr->clip_of(*sc, *outer), nullptr) << "a mask does not clip itself";
  const rect* inner_clip = mgr->clip_of(*sc, *inner);
  ASSERT_NE(inner_clip, nullptr);
  EXPECT_FLOAT_EQ(inner_clip->max.x, 50.0f);
  const rect* leaf_clip = mgr->clip_of(*sc, *leaf);
  ASSERT_NE(leaf_clip, nullptr);
  EXPECT_FLOAT_EQ(leaf_clip->min.x, 30.0f);
  EXPECT_FLOAT_EQ(leaf_clip->max.x, 50.0f);
  EXPECT_FLOAT_EQ(leaf_clip->min.y, -10.0f);
  EXPECT_FLOAT_EQ(leaf_clip->max.y, 10.0f);
  // Padding shrinks it; a disabled mask does not clip.
  (*inner->find_component("UiMaskComponent"_key))["padding"_key] = std::vector<float>{2.0f, 0.0f, 0.0f, 0.0f};
  run();
  EXPECT_FLOAT_EQ(mgr->clip_of(*sc, *leaf)->min.x, 32.0f);
  (*outer->find_component("UiMaskComponent"_key))["enabled"_key] = false;
  (*inner->find_component("UiMaskComponent"_key))["enabled"_key] = false;
  run();
  EXPECT_EQ(mgr->clip_of(*sc, *leaf), nullptr);
}
