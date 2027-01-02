// MIT License © 2026 Binary Dice Games
#include <gtest/gtest.h>

#include "src/assets/asset_manager.hpp"
#include "src/math/field_vector_view.hpp"
#include "src/scene/camera_component.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/light_component.hpp"
#include "src/particle/particle_emitter_component.hpp"
#include "src/scene/sprite_component.hpp"
#include "src/scene/tilemap_component.hpp"
#include "src/scene/nav_blocking_component.hpp"
#include "src/scene/nav_terrain_component.hpp"
#include "src/scene/object.hpp"
#include "src/scene/pose_component.hpp"
#include "src/scene/rigidbody_component.hpp"
#include "src/scene/scene.hpp"
#include "src/scene/text_component.hpp"
#include "src/scene/trigger_component.hpp"
#include "src/server/genie_registry.hpp"

#include <context/context.hpp>

#include <atomic>
#include <cmath>
#include <memory>

using namespace bdg::bison;

namespace genie = bdg::genie;
namespace wish = bdg::wish;
namespace bison = bdg::bison;

namespace {

class SceneClassesTest : public ::testing::Test {
 protected:
  void SetUp() override { genie::register_engine_classes(); }
};

// One session's worth of state, mirroring src/assets/tests/test_asset_manager.cpp's
// asset_manager_fixture, for text_component's lazy-by-name font resolution.
struct TextComponentTest : public ::testing::Test {
  wish::sync_context_ptr sync_sess;
  genie::asset_manager_ptr manager;

  void SetUp() override {
    genie::register_engine_classes();
    static std::atomic<uint32_t> next_id{1};
    sync_sess = std::make_shared<wish::sync_context>(
        std::in_place, std::make_unique<wish::context>(bison::key_t{next_id.fetch_add(1)}));
    auto resource_dir = wish::context_wlock{*sync_sess}->resource_dir;
    manager = genie::asset_manager::instantiate(resource_dir, sync_sess);
  }
};

} // namespace

// ── Registration ─────────────────────────────────────────────────────────────

TEST_F(SceneClassesTest, RegistrationIsIdempotent) {
  EXPECT_NO_THROW(genie::register_engine_classes());
  EXPECT_NO_THROW(genie::register_engine_classes());
}

// ── pose_component ───────────────────────────────────────────────────────────

TEST_F(SceneClassesTest, PoseComponentDefaultsToIdentityTransform) {
  auto pose = dynamic::instantiate<genie::pose_component>("genie"_key, "PoseComponent"_key);
  ASSERT_NE(pose, nullptr);
  auto t = pose->local_transform();
  EXPECT_FLOAT_EQ(t.tx, 0.0f);
  EXPECT_FLOAT_EQ(t.ty, 0.0f);
  EXPECT_FLOAT_EQ(t.m00, 1.0f);
  EXPECT_FLOAT_EQ(t.m11, 1.0f);
}

TEST_F(SceneClassesTest, PoseComponentClonePreservesConcreteType) {
  auto pose = dynamic::instantiate<genie::pose_component>("genie"_key, "PoseComponent"_key);
  pose->set_position(3.0f, 0.0f);

  dynamic_ptr cloned = pose->clone_ptr();
  auto* cloned_pose = dynamic_cast<genie::pose_component*>(cloned.get());
  ASSERT_NE(cloned_pose, nullptr);
  EXPECT_FLOAT_EQ(static_cast<genie::vec2>(genie::vec2_field_view((*cloned_pose)["position"_key])).x, 3.0f);
}

TEST_F(SceneClassesTest, PoseComponentHasNoDepthField) {
  // Depth is a coordinate now (spec/56_scene_grid/DESIGN.md section 3.7).
  auto pose = dynamic::instantiate<genie::pose_component>("genie"_key, "PoseComponent"_key);
  ASSERT_NE(pose, nullptr);
  EXPECT_EQ(pose->findField("depth"_key), nullptr);
}

TEST_F(SceneClassesTest, PoseComponentPositionRotationScaleCachedAccessorsSurviveWrites) {
  auto pose = dynamic::instantiate<genie::pose_component>("genie"_key, "PoseComponent"_key);
  ASSERT_NE(pose, nullptr);

  // Warm the cached field* for each hot field before writing through it, so
  // this actually exercises "the cache observes a later write" rather than
  // "the first read happens to see the write."
  (void)pose->local_transform();

  pose->set_position(2.0f, -3.0f);
  pose->set_rotation(1.5f);
  pose->set_scale(4.0f, 0.5f);

  auto t = pose->local_transform();
  EXPECT_FLOAT_EQ(t.tx, 2.0f);
  EXPECT_FLOAT_EQ(t.ty, -3.0f);
  EXPECT_FLOAT_EQ(static_cast<genie::vec2>(genie::vec2_field_view((*pose)["scale"_key])).x, 4.0f);
  EXPECT_FLOAT_EQ(static_cast<genie::vec2>(genie::vec2_field_view((*pose)["scale"_key])).y, 0.5f);
}

// ── sprite_component ───────────────────────────────────────────────────────────

TEST_F(SceneClassesTest, SpriteComponentGridDefaultsToOneByOne) {
  auto mesh = dynamic::instantiate<genie::sprite_component>("genie"_key, "SpriteComponent"_key);
  ASSERT_NE(mesh, nullptr);
  EXPECT_EQ((*mesh)["grid_cols"_key].as<int32_t>(), 1);
  EXPECT_EQ((*mesh)["grid_rows"_key].as<int32_t>(), 1);
  EXPECT_EQ(mesh->grid_cols(), 1);
  EXPECT_EQ(mesh->grid_rows(), 1);
  EXPECT_EQ(mesh->cell_count(), 1);
}

TEST_F(SceneClassesTest, SpriteComponentCachedAccessorsSurviveWritesAfterFirstRead) {
  auto mesh = dynamic::instantiate<genie::sprite_component>("genie"_key, "SpriteComponent"_key);
  ASSERT_NE(mesh, nullptr);

  // Warm every cached field* before writing through it (see the identical
  // pose_component test above for why).
  EXPECT_EQ(mesh->cell_count(), 1);

  (*mesh)["grid_cols"_key] = int32_t{2};
  (*mesh)["grid_rows"_key] = int32_t{3};
  (*mesh)["width"_key] = 4.0f;
  (*mesh)["height"_key] = 6.0f;

  EXPECT_EQ(mesh->grid_cols(), 2);
  EXPECT_EQ(mesh->grid_rows(), 3);
  EXPECT_FLOAT_EQ(mesh->width(), 4.0f);
  EXPECT_FLOAT_EQ(mesh->height(), 6.0f);
  EXPECT_EQ(mesh->cell_count(), 6);

  genie::rect cell0 = mesh->local_cell_rect(0);
  EXPECT_FLOAT_EQ(cell0.min.x, -2.0f);
  EXPECT_FLOAT_EQ(cell0.min.y, -3.0f);
  EXPECT_FLOAT_EQ(cell0.max.x, 0.0f);
  EXPECT_FLOAT_EQ(cell0.max.y, -1.0f);
}

// ── sprite_component pivot (spec/27_sprite_sorting step 3) ─────────────────────

TEST_F(SceneClassesTest, SpriteComponentCentrePivotMatchesLegacyRect) {
  auto mesh = dynamic::instantiate<genie::sprite_component>("genie"_key, "SpriteComponent"_key);
  (*mesh)["width"_key] = 4.0f;
  (*mesh)["height"_key] = 6.0f;
  EXPECT_FLOAT_EQ(mesh->pivot().x, 0.5f);
  EXPECT_FLOAT_EQ(mesh->pivot().y, 0.5f);
  EXPECT_EQ(mesh->pivot_source().id, "Mesh"_key.id);
  genie::rect r = mesh->local_cell_rect(0);
  EXPECT_FLOAT_EQ(r.min.x, -2.0f);
  EXPECT_FLOAT_EQ(r.min.y, -3.0f);
  EXPECT_FLOAT_EQ(r.max.x, 2.0f);
  EXPECT_FLOAT_EQ(r.max.y, 3.0f);
}

TEST_F(SceneClassesTest, SpriteComponentFeetPivotPlacesRectAboveOrigin) {
  auto mesh = dynamic::instantiate<genie::sprite_component>("genie"_key, "SpriteComponent"_key);
  (*mesh)["width"_key] = 4.0f;
  (*mesh)["height"_key] = 6.0f;
  (*mesh)["pivot"_key] = std::vector<float>{0.5f, 1.0f};
  genie::rect r = mesh->local_cell_rect(0);
  EXPECT_FLOAT_EQ(r.min.x, -2.0f);
  EXPECT_FLOAT_EQ(r.min.y, -6.0f);
  EXPECT_FLOAT_EQ(r.max.x, 2.0f);
  EXPECT_FLOAT_EQ(r.max.y, 0.0f);
}

TEST_F(SceneClassesTest, ReadVec2OrAcceptsIntegerAndFloatVectors) {
  // from_json stores an all-integer array ([0, 1]) as std::vector<int32_t>.
  bison::field ints{std::vector<int32_t>{0, 1}};
  genie::vec2 v = genie::read_vec2_or(&ints, {0.5f, 0.5f});
  EXPECT_FLOAT_EQ(v.x, 0.0f);
  EXPECT_FLOAT_EQ(v.y, 1.0f);
  bison::field floats{std::vector<float>{0.25f, 0.75f}};
  EXPECT_FLOAT_EQ(genie::read_vec2_or(&floats, {}).y, 0.75f);
  bison::field wrong_size{std::vector<float>{1.0f}};
  EXPECT_FLOAT_EQ(genie::read_vec2_or(&wrong_size, {0.5f, 0.5f}).x, 0.5f);
  EXPECT_FLOAT_EQ(genie::read_vec2_or(nullptr, {0.5f, 0.5f}).y, 0.5f);
}

TEST_F(SceneClassesTest, SpriteComponentGridCellsFollowPivot) {
  auto mesh = dynamic::instantiate<genie::sprite_component>("genie"_key, "SpriteComponent"_key);
  (*mesh)["width"_key] = 4.0f;
  (*mesh)["height"_key] = 4.0f;
  (*mesh)["grid_cols"_key] = int32_t{2};
  (*mesh)["grid_rows"_key] = int32_t{2};
  (*mesh)["pivot"_key] = std::vector<float>{0.0f, 0.0f};
  genie::rect last = mesh->local_cell_rect(3);
  EXPECT_FLOAT_EQ(last.min.x, 2.0f);
  EXPECT_FLOAT_EQ(last.min.y, 2.0f);
  EXPECT_FLOAT_EQ(last.max.x, 4.0f);
  EXPECT_FLOAT_EQ(last.max.y, 4.0f);
}

TEST_F(SceneClassesTest, SpriteComponentImageSourceUsesImagePivotOnceSet) {
  auto mesh = dynamic::instantiate<genie::sprite_component>("genie"_key, "SpriteComponent"_key);
  (*mesh)["pivot_source"_key] = "Image"_key;
  mesh->set_image_pivot({0.25f, 1.0f});
  EXPECT_FLOAT_EQ(mesh->pivot().x, 0.25f);
  EXPECT_FLOAT_EQ(mesh->pivot().y, 1.0f);
}

TEST_F(SceneClassesTest, SpriteComponentImageSourceFallsBackToFieldPivot) {
  auto mesh = dynamic::instantiate<genie::sprite_component>("genie"_key, "SpriteComponent"_key);
  (*mesh)["pivot_source"_key] = "Image"_key;
  (*mesh)["pivot"_key] = std::vector<float>{0.5f, 0.75f};
  EXPECT_FLOAT_EQ(mesh->pivot().y, 0.75f);
  // A Mesh-source component ignores an image pivot.
  auto plain = dynamic::instantiate<genie::sprite_component>("genie"_key, "SpriteComponent"_key);
  plain->set_image_pivot({0.0f, 0.0f});
  EXPECT_FLOAT_EQ(plain->pivot().x, 0.5f);
}

TEST_F(SceneClassesTest, SpriteComponentImagePivotIsNotCloned) {
  auto mesh = dynamic::instantiate<genie::sprite_component>("genie"_key, "SpriteComponent"_key);
  (*mesh)["pivot_source"_key] = "Image"_key;
  mesh->set_image_pivot({0.25f, 1.0f});
  auto clone = std::dynamic_pointer_cast<genie::sprite_component>(mesh->clone_ptr());
  ASSERT_NE(clone, nullptr);
  EXPECT_FALSE(clone->image_pivot().has_value());
  EXPECT_FLOAT_EQ(clone->pivot().y, 0.5f);
}

// ── sprite_component surface (spec/42_sprite_surface) ──────────────────────────

TEST_F(SceneClassesTest, SpriteComponentSurfaceDefaults) {
  auto mesh = dynamic::instantiate<genie::sprite_component>("genie"_key, "SpriteComponent"_key);
  ASSERT_NE(mesh, nullptr);
  EXPECT_EQ(mesh->image(), "");
  EXPECT_EQ(mesh->current_image(), "");
  EXPECT_FLOAT_EQ(mesh->emissive(), 0.0f);
  EXPECT_EQ(mesh->shader_name(), "");
  EXPECT_FALSE(mesh->frame_image().has_value());
}

TEST_F(SceneClassesTest, SpriteComponentFrameImageOverridesImageAndIsNotCloned) {
  auto mesh = dynamic::instantiate<genie::sprite_component>("genie"_key, "SpriteComponent"_key);
  // Through generic bison dispatch, as RMI and MCP reach it.
  dynamic params;
  params["name"_key] = std::string{"textures/a.atlas#rest"};
  static_cast<dynamic&>(*mesh).call("set_image"_key, params);
  EXPECT_EQ(mesh->image(), "textures/a.atlas#rest");
  EXPECT_EQ(mesh->current_image(), "textures/a.atlas#rest");

  mesh->set_frame_image("textures/a.atlas#walk_01");
  EXPECT_EQ(mesh->current_image(), "textures/a.atlas#walk_01");
  EXPECT_EQ(mesh->image(), "textures/a.atlas#rest"); // the saved field is untouched
  dynamic none;
  EXPECT_EQ(static_cast<dynamic&>(*mesh).call("current_image"_key, none).get_as<std::string>("image"_key, ""),
      "textures/a.atlas#walk_01");

  auto clone = std::static_pointer_cast<genie::sprite_component>(mesh->clone_ptr());
  EXPECT_EQ(clone->current_image(), "textures/a.atlas#rest");

  mesh->clear_frame_image();
  EXPECT_EQ(mesh->current_image(), "textures/a.atlas#rest");
}

TEST_F(SceneClassesTest, SpriteComponentEmissiveIsClamped) {
  auto mesh = dynamic::instantiate<genie::sprite_component>("genie"_key, "SpriteComponent"_key);
  (*mesh)["emissive"_key] = 3.0f;
  EXPECT_FLOAT_EQ(mesh->emissive(), 1.0f);
}

// ── text_component ───────────────────────────────────────────────────────────

TEST_F(SceneClassesTest, TextComponentBoxDefaultsToZeroCenteredOnOrigin) {
  auto text = dynamic::instantiate<genie::text_component>("genie"_key, "TextComponent"_key);
  ASSERT_NE(text, nullptr);
  auto local = text->local_rect();
  EXPECT_FLOAT_EQ(local.min.x, 0.0f);
  EXPECT_FLOAT_EQ(local.min.y, 0.0f);
  EXPECT_FLOAT_EQ(local.max.x, 0.0f);
  EXPECT_FLOAT_EQ(local.max.y, 0.0f);
}

TEST_F(SceneClassesTest, TextComponentLocalRectIsCenteredOnOrigin) {
  auto text = dynamic::instantiate<genie::text_component>("genie"_key, "TextComponent"_key);
  (*text)["width"_key] = 20.0f;
  (*text)["height"_key] = 10.0f;

  auto local = text->local_rect();
  EXPECT_FLOAT_EQ(local.min.x, -10.0f);
  EXPECT_FLOAT_EQ(local.min.y, -5.0f);
  EXPECT_FLOAT_EQ(local.max.x, 10.0f);
  EXPECT_FLOAT_EQ(local.max.y, 5.0f);
}

TEST_F(SceneClassesTest, TextComponentTintDefaultsToOne) {
  auto text = dynamic::instantiate<genie::text_component>("genie"_key, "TextComponent"_key);
  ASSERT_NE(text, nullptr);
  genie::color4 tint = static_cast<genie::color4>(genie::color4_field_view((*text)["color"_key]));
  EXPECT_FLOAT_EQ(tint.r, 1.0f);
  EXPECT_FLOAT_EQ(tint.g, 1.0f);
  EXPECT_FLOAT_EQ(tint.b, 1.0f);
  EXPECT_FLOAT_EQ(tint.a, 1.0f);
  EXPECT_FLOAT_EQ(text->color().r, 1.0f);
  EXPECT_FLOAT_EQ(text->color().a, 1.0f);
}

TEST_F(SceneClassesTest, TextComponentTextAndColorCachedAccessorsSurviveWritesAfterFirstRead) {
  auto text = dynamic::instantiate<genie::text_component>("genie"_key, "TextComponent"_key);
  ASSERT_NE(text, nullptr);
  EXPECT_EQ(text->text(), ""); // Warm both cached field*s before writing through them.
  (void)text->color();

  (*text)["text"_key] = std::string{"Score: 42"};
  (*text)["color"_key] = std::vector<float>{0.1f, 0.2f, 0.3f, 0.4f};

  EXPECT_EQ(text->text(), "Score: 42");
  EXPECT_FLOAT_EQ(text->color().r, 0.1f);
  EXPECT_FLOAT_EQ(text->color().g, 0.2f);
  EXPECT_FLOAT_EQ(text->color().b, 0.3f);
  EXPECT_FLOAT_EQ(text->color().a, 0.4f);
}

TEST_F(SceneClassesTest, TextComponentClonePreservesConcreteType) {
  auto text = dynamic::instantiate<genie::text_component>("genie"_key, "TextComponent"_key);
  (*text)["text"_key] = std::string{"Score: 0"};

  dynamic_ptr cloned = text->clone_ptr();
  auto* cloned_text = dynamic_cast<genie::text_component*>(cloned.get());
  ASSERT_NE(cloned_text, nullptr);
  EXPECT_EQ((*cloned_text)["text"_key].as<std::string>(), "Score: 0");
}

TEST_F(SceneClassesTest, TextComponentStoresANameNotAPointer) {
  auto text = dynamic::instantiate<genie::text_component>("genie"_key, "TextComponent"_key);
  ASSERT_NE(text, nullptr);
  EXPECT_TRUE((*text)["font_name"_key].is<std::string>());
}

TEST_F(TextComponentTest, ResolvedFontIsNullWhenNameIsEmpty) {
  auto text = dynamic::instantiate<genie::text_component>("genie"_key, "TextComponent"_key);
  ASSERT_NE(text, nullptr);
  // Never calls asset_manager::find(): resolved_font() must short-circuit
  // on an empty name before touching manager.
  EXPECT_EQ(text->resolved_font(*manager), nullptr);
}

TEST_F(TextComponentTest, TwoComponentsWithTheSameNameShareTheResolvedFont) {
  auto font = manager->load("fonts/roboto.ttf", "FontAsset"_key);
  ASSERT_NE(font, nullptr);

  auto comp_a = dynamic::instantiate<genie::text_component>("genie"_key, "TextComponent"_key);
  auto comp_b = dynamic::instantiate<genie::text_component>("genie"_key, "TextComponent"_key);
  comp_a->set_font_name("fonts/roboto.ttf");
  comp_b->set_font_name("fonts/roboto.ttf");

  auto* resolved_a = comp_a->resolved_font(*manager);
  auto* resolved_b = comp_b->resolved_font(*manager);
  ASSERT_NE(resolved_a, nullptr);
  // Same asset_manager cache entry -- not two independent copies.
  EXPECT_EQ(resolved_a, resolved_b);
  EXPECT_EQ(resolved_a, font.get());
}

TEST_F(TextComponentTest, SetFontNameInvalidatesTheCache) {
  manager->load("fonts/a.ttf", "FontAsset"_key);
  auto second = manager->load("fonts/b.ttf", "FontAsset"_key);

  auto text = dynamic::instantiate<genie::text_component>("genie"_key, "TextComponent"_key);
  text->set_font_name("fonts/a.ttf");
  ASSERT_NE(text->resolved_font(*manager), nullptr);

  text->set_font_name("fonts/b.ttf");
  EXPECT_EQ(text->resolved_font(*manager), second.get());
}

// Drives set_font_name() purely through dynamic::call() -- the same generic
// path RMI and MCP use
// (spec/18_architecture_migration/PLAN.md step 7).
TEST_F(TextComponentTest, SetFontNameReachableViaGenericBisonDispatch) {
  manager->load("fonts/a.ttf", "FontAsset"_key);

  auto text = dynamic::instantiate<genie::text_component>("genie"_key, "TextComponent"_key);
  dynamic& text_dyn = *text;
  dynamic params;
  params["name"_key] = std::string{"fonts/a.ttf"};
  text_dyn.call("set_font_name"_key, params);

  EXPECT_EQ((*text)["font_name"_key].as<std::string>(), "fonts/a.ttf");
  EXPECT_NE(text->resolved_font(*manager), nullptr);
}

// ── light_component ──────────────────────────────────────────────────────────

TEST_F(SceneClassesTest, LightComponentDefaultsAreSensible) {
  auto light = dynamic::instantiate<genie::light_component>("genie"_key, "LightComponent"_key);
  ASSERT_NE(light, nullptr);
  EXPECT_EQ((*light)["light_type"_key].as<bison::key_t>().id, "Point"_key.id);
  EXPECT_EQ(light->light_type().id, "Point"_key.id);
  genie::color3 color = static_cast<genie::color3>(genie::color3_field_view((*light)["color"_key]));
  EXPECT_FLOAT_EQ(color.r, 1.0f);
  EXPECT_FLOAT_EQ(color.g, 1.0f);
  EXPECT_FLOAT_EQ(color.b, 1.0f);
  EXPECT_FLOAT_EQ(light->color().r, 1.0f);
  EXPECT_FLOAT_EQ((*light)["intensity"_key].as<float>(), 1.0f);
  EXPECT_FLOAT_EQ(light->intensity(), 1.0f);
  EXPECT_GT((*light)["range"_key].as<float>(), 0.0f);
  EXPECT_GT(light->range(), 0.0f);
}

TEST_F(SceneClassesTest, LightComponentSpotDefaultsToARoundLight) {
  auto light = dynamic::instantiate<genie::light_component>("genie"_key, "LightComponent"_key);
  ASSERT_NE(light, nullptr);
  EXPECT_FLOAT_EQ(light->inner_range(), 0.0f);
  EXPECT_FLOAT_EQ(light->outer_angle(), 360.0f);
  EXPECT_FLOAT_EQ(light->inner_angle(), 360.0f);
  EXPECT_FALSE(light->is_spot());
}

TEST_F(SceneClassesTest, LightComponentSpotInnerValuesNeverExceedTheOuterOnes) {
  auto light = dynamic::instantiate<genie::light_component>("genie"_key, "LightComponent"_key);
  ASSERT_NE(light, nullptr);
  (*light)["range"_key] = 100.0f;
  (*light)["inner_range"_key] = 250.0f;
  (*light)["outer_angle"_key] = 90.0f;
  (*light)["inner_angle"_key] = 120.0f;
  EXPECT_TRUE(light->is_spot());
  EXPECT_FLOAT_EQ(light->inner_range(), 100.0f);
  EXPECT_FLOAT_EQ(light->inner_angle(), 90.0f);
  (*light)["inner_range"_key] = -5.0f;
  EXPECT_FLOAT_EQ(light->inner_range(), 0.0f);
}

TEST_F(SceneClassesTest, LightComponentCachedAccessorsSurviveWritesAfterFirstRead) {
  auto light = dynamic::instantiate<genie::light_component>("genie"_key, "LightComponent"_key);
  ASSERT_NE(light, nullptr);
  // Warm every cached field* before writing through it.
  EXPECT_EQ(light->light_type().id, "Point"_key.id);
  (void)light->color();
  (void)light->intensity();
  (void)light->range();

  (*light)["light_type"_key] = "Directional"_key;
  (*light)["color"_key] = std::vector<float>{0.5f, 0.25f, 0.75f};
  (*light)["intensity"_key] = 3.0f;
  (*light)["range"_key] = 42.0f;

  EXPECT_EQ(light->light_type().id, "Directional"_key.id);
  EXPECT_FLOAT_EQ(light->color().r, 0.5f);
  EXPECT_FLOAT_EQ(light->color().g, 0.25f);
  EXPECT_FLOAT_EQ(light->color().b, 0.75f);
  EXPECT_FLOAT_EQ(light->intensity(), 3.0f);
  EXPECT_FLOAT_EQ(light->range(), 42.0f);
}

// ── shadow fields (spec/33_2d_shadows) ───────────────────────────────────────

TEST_F(SceneClassesTest, LightComponentShadowDefaults) {
  auto light = dynamic::instantiate<genie::light_component>("genie"_key, "LightComponent"_key);
  ASSERT_NE(light, nullptr);
  EXPECT_FALSE(light->casts_shadows());
  EXPECT_FLOAT_EQ(light->shadow_range(), 0.0f);
  EXPECT_FLOAT_EQ(light->shadow_max_length(), 128.0f);
  EXPECT_FLOAT_EQ(light->shadow_strength(), 1.0f);
  EXPECT_FLOAT_EQ(light->shadow_softness(), 0.0f);
}

TEST_F(SceneClassesTest, LightComponentShadowAccessorsSurviveWritesAndClone) {
  auto light = dynamic::instantiate<genie::light_component>("genie"_key, "LightComponent"_key);
  ASSERT_NE(light, nullptr);
  EXPECT_FALSE(light->casts_shadows()); // warm the caches
  (void)light->shadow_softness();
  (*light)["cast_shadows"_key] = true;
  (*light)["shadow_range"_key] = 90.0f;
  (*light)["shadow_max_length"_key] = 40.0f;
  (*light)["shadow_strength"_key] = 0.5f;
  (*light)["shadow_softness"_key] = 6.0f;
  EXPECT_TRUE(light->casts_shadows());
  EXPECT_FLOAT_EQ(light->shadow_range(), 90.0f);
  EXPECT_FLOAT_EQ(light->shadow_max_length(), 40.0f);
  EXPECT_FLOAT_EQ(light->shadow_strength(), 0.5f);
  EXPECT_FLOAT_EQ(light->shadow_softness(), 6.0f);

  auto clone = std::dynamic_pointer_cast<genie::light_component>(light->clone_ptr());
  ASSERT_NE(clone, nullptr);
  EXPECT_TRUE(clone->casts_shadows());
  EXPECT_FLOAT_EQ(clone->shadow_softness(), 6.0f);
}

TEST_F(SceneClassesTest, SpriteComponentShadowDefaults) {
  auto mesh = dynamic::instantiate<genie::sprite_component>("genie"_key, "SpriteComponent"_key);
  ASSERT_NE(mesh, nullptr);
  EXPECT_FALSE(mesh->casts_shadows());
  EXPECT_TRUE(mesh->receives_shadows());
  EXPECT_FALSE(mesh->flat_on_ground());
  EXPECT_FLOAT_EQ(mesh->shadow_card_height(), 0.0f); // zero-height mesh
}

TEST_F(SceneClassesTest, SpriteComponentShadowCardHeight) {
  auto mesh = dynamic::instantiate<genie::sprite_component>("genie"_key, "SpriteComponent"_key);
  ASSERT_NE(mesh, nullptr);
  (*mesh)["height"_key] = 40.0f;

  // Auto: mesh height above the pivot.
  (*mesh)["pivot"_key] = std::vector<float>{0.5f, 1.0f}; // feet
  EXPECT_FLOAT_EQ(mesh->shadow_card_height(), 40.0f);
  (*mesh)["pivot"_key] = std::vector<float>{0.5f, 0.5f}; // centre
  EXPECT_FLOAT_EQ(mesh->shadow_card_height(), 20.0f);
  (*mesh)["pivot"_key] = std::vector<float>{0.5f, 0.0f}; // top
  EXPECT_FLOAT_EQ(mesh->shadow_card_height(), 0.0f);

  // Explicit override wins over auto.
  (*mesh)["shadow_height"_key] = 64.0f;
  EXPECT_FLOAT_EQ(mesh->shadow_card_height(), 64.0f);

  // Flat surfaces have no card.
  (*mesh)["ground_orientation"_key] = "Flat"_key;
  EXPECT_TRUE(mesh->flat_on_ground());
  EXPECT_FLOAT_EQ(mesh->shadow_card_height(), 0.0f);
}

TEST_F(SceneClassesTest, SpriteComponentShadowFieldsClone) {
  auto mesh = dynamic::instantiate<genie::sprite_component>("genie"_key, "SpriteComponent"_key);
  ASSERT_NE(mesh, nullptr);
  (*mesh)["cast_shadows"_key] = true;
  (*mesh)["receive_shadows"_key] = false;
  auto clone = std::dynamic_pointer_cast<genie::sprite_component>(mesh->clone_ptr());
  ASSERT_NE(clone, nullptr);
  EXPECT_TRUE(clone->casts_shadows());
  EXPECT_FALSE(clone->receives_shadows());
}

TEST_F(SceneClassesTest, LightComponentClonePreservesConcreteType) {
  auto light = dynamic::instantiate<genie::light_component>("genie"_key, "LightComponent"_key);
  (*light)["intensity"_key] = 2.5f;

  dynamic_ptr cloned = light->clone_ptr();
  auto* cloned_light = dynamic_cast<genie::light_component*>(cloned.get());
  ASSERT_NE(cloned_light, nullptr);
  EXPECT_FLOAT_EQ((*cloned_light)["intensity"_key].as<float>(), 2.5f);
}

// ── rigidbody_component ──────────────────────────────────────────────────────

TEST_F(SceneClassesTest, RigidbodyComponentDefaultsMatchBox2DsOwnDefaults) {
  auto rb = dynamic::instantiate<genie::rigidbody_component>("genie"_key, "RigidbodyComponent"_key);
  ASSERT_NE(rb, nullptr);
  EXPECT_EQ((*rb)["body_type"_key].as<bison::key_t>().id, "Static"_key.id);
  EXPECT_EQ((*rb)["shape"_key].as<bison::key_t>().id, "Box"_key.id);
  EXPECT_FLOAT_EQ((*rb)["width"_key].as<float>(), 1.0f);
  EXPECT_FLOAT_EQ((*rb)["height"_key].as<float>(), 1.0f);
  EXPECT_FLOAT_EQ((*rb)["radius"_key].as<float>(), 0.5f);
  EXPECT_FLOAT_EQ((*rb)["density"_key].as<float>(), 1.0f);
  EXPECT_FLOAT_EQ((*rb)["friction"_key].as<float>(), 0.6f);
  EXPECT_FLOAT_EQ((*rb)["restitution"_key].as<float>(), 0.0f);
  EXPECT_FALSE((*rb)["fixed_rotation"_key].as<bool>());
  EXPECT_FLOAT_EQ((*rb)["gravity_scale"_key].as<float>(), 1.0f);
  EXPECT_EQ((*rb)["velocity_request_id"_key].as<std::int32_t>(), 0);
  EXPECT_EQ((*rb)["impulse_request_id"_key].as<std::int32_t>(), 0);
}

TEST_F(SceneClassesTest, RigidbodyComponentSetLinearVelocityWritesPendingFieldsAndBumpsRequestId) {
  auto rb = dynamic::instantiate<genie::rigidbody_component>("genie"_key, "RigidbodyComponent"_key);
  rb->set_linear_velocity(3.0f, -4.0f);
  genie::vec2 pending_velocity = static_cast<genie::vec2>(genie::vec2_field_view((*rb)["pending_velocity"_key]));
  EXPECT_FLOAT_EQ(pending_velocity.x, 3.0f);
  EXPECT_FLOAT_EQ(pending_velocity.y, -4.0f);
  EXPECT_EQ((*rb)["velocity_request_id"_key].as<std::int32_t>(), 1);
  EXPECT_EQ(rb->velocity_request_id(), 1);
  EXPECT_FLOAT_EQ(rb->pending_velocity().x, 3.0f);
  EXPECT_FLOAT_EQ(rb->pending_velocity().y, -4.0f);

  rb->set_linear_velocity(0.0f, 0.0f);
  EXPECT_EQ((*rb)["velocity_request_id"_key].as<std::int32_t>(), 2);
  EXPECT_EQ(rb->velocity_request_id(), 2);
}

TEST_F(SceneClassesTest, RigidbodyComponentApplyLinearImpulseWritesPendingFieldsAndBumpsRequestId) {
  auto rb = dynamic::instantiate<genie::rigidbody_component>("genie"_key, "RigidbodyComponent"_key);
  rb->apply_linear_impulse(1.0f, 2.0f);
  genie::vec2 pending_impulse = static_cast<genie::vec2>(genie::vec2_field_view((*rb)["pending_impulse"_key]));
  EXPECT_FLOAT_EQ(pending_impulse.x, 1.0f);
  EXPECT_FLOAT_EQ(pending_impulse.y, 2.0f);
  EXPECT_EQ((*rb)["impulse_request_id"_key].as<std::int32_t>(), 1);
  EXPECT_EQ(rb->impulse_request_id(), 1);
  EXPECT_FLOAT_EQ(rb->pending_impulse().x, 1.0f);
  EXPECT_FLOAT_EQ(rb->pending_impulse().y, 2.0f);
}

TEST_F(SceneClassesTest, RigidbodyComponentObserveVelocityWritesTheReadOnlyVelocityField) {
  auto rb = dynamic::instantiate<genie::rigidbody_component>("genie"_key, "RigidbodyComponent"_key);
  // Warm every cached scalar field* (mirrors physics_manager::resync_body()'s
  // own read order) before writing through a plain field, proving the cache
  // observes later writes rather than going stale.
  EXPECT_FLOAT_EQ(rb->density(), 1.0f);
  EXPECT_FLOAT_EQ(rb->friction(), 0.6f);
  EXPECT_FLOAT_EQ(rb->restitution(), 0.0f);
  EXPECT_FLOAT_EQ(rb->gravity_scale(), 1.0f);
  EXPECT_FLOAT_EQ(rb->linear_damping(), 0.0f);
  EXPECT_FLOAT_EQ(rb->angular_damping(), 0.0f);
  EXPECT_FALSE(rb->fixed_rotation());

  (*rb)["density"_key] = 2.0f;
  (*rb)["friction"_key] = 0.1f;
  (*rb)["restitution"_key] = 0.9f;
  (*rb)["gravity_scale"_key] = 0.0f;
  (*rb)["linear_damping"_key] = 0.5f;
  (*rb)["angular_damping"_key] = 0.25f;
  (*rb)["fixed_rotation"_key] = true;

  EXPECT_FLOAT_EQ(rb->density(), 2.0f);
  EXPECT_FLOAT_EQ(rb->friction(), 0.1f);
  EXPECT_FLOAT_EQ(rb->restitution(), 0.9f);
  EXPECT_FLOAT_EQ(rb->gravity_scale(), 0.0f);
  EXPECT_FLOAT_EQ(rb->linear_damping(), 0.5f);
  EXPECT_FLOAT_EQ(rb->angular_damping(), 0.25f);
  EXPECT_TRUE(rb->fixed_rotation());

  rb->observe_velocity(5.0f, -6.0f);
  genie::vec2 velocity = static_cast<genie::vec2>(genie::vec2_field_view((*rb)["velocity"_key]));
  EXPECT_FLOAT_EQ(velocity.x, 5.0f);
  EXPECT_FLOAT_EQ(velocity.y, -6.0f);
}

TEST_F(SceneClassesTest, RigidbodyComponentClonePreservesConcreteType) {
  auto rb = dynamic::instantiate<genie::rigidbody_component>("genie"_key, "RigidbodyComponent"_key);
  (*rb)["body_type"_key] = "Dynamic"_key;
  (*rb)["density"_key] = 2.5f;

  dynamic_ptr cloned = rb->clone_ptr();
  auto* cloned_rb = dynamic_cast<genie::rigidbody_component*>(cloned.get());
  ASSERT_NE(cloned_rb, nullptr);
  EXPECT_EQ((*cloned_rb)["body_type"_key].as<bison::key_t>().id, "Dynamic"_key.id);
  EXPECT_FLOAT_EQ((*cloned_rb)["density"_key].as<float>(), 2.5f);
}

// ── trigger_component ────────────────────────────────────────────────────────

TEST_F(SceneClassesTest, TriggerComponentDefaults) {
  auto tr = dynamic::instantiate<genie::trigger_component>("genie"_key, "TriggerComponent"_key);
  ASSERT_NE(tr, nullptr);
  EXPECT_EQ((*tr)["shape"_key].as<bison::key_t>().id, "Box"_key.id);
  EXPECT_FLOAT_EQ((*tr)["width"_key].as<float>(), 1.0f);
  EXPECT_FLOAT_EQ((*tr)["height"_key].as<float>(), 1.0f);
  EXPECT_FLOAT_EQ((*tr)["radius"_key].as<float>(), 0.5f);
}

TEST_F(SceneClassesTest, TriggerComponentClonePreservesConcreteType) {
  auto tr = dynamic::instantiate<genie::trigger_component>("genie"_key, "TriggerComponent"_key);
  (*tr)["shape"_key] = "Circle"_key;
  (*tr)["radius"_key] = 3.5f;

  dynamic_ptr cloned = tr->clone_ptr();
  auto* cloned_tr = dynamic_cast<genie::trigger_component*>(cloned.get());
  ASSERT_NE(cloned_tr, nullptr);
  EXPECT_EQ((*cloned_tr)["shape"_key].as<bison::key_t>().id, "Circle"_key.id);
  EXPECT_FLOAT_EQ((*cloned_tr)["radius"_key].as<float>(), 3.5f);
}

// ── nav_blocking_component ───────────────────────────────────────────────────

TEST_F(SceneClassesTest, NavBlockingComponentDefaults) {
  auto nb = dynamic::instantiate<genie::nav_blocking_component>("genie"_key, "NavBlockingComponent"_key);
  ASSERT_NE(nb, nullptr);
  EXPECT_EQ((*nb)["shape"_key].as<bison::key_t>().id, "Box"_key.id);
  EXPECT_FLOAT_EQ((*nb)["width"_key].as<float>(), 1.0f);
  EXPECT_FLOAT_EQ((*nb)["height"_key].as<float>(), 1.0f);
  EXPECT_FLOAT_EQ((*nb)["radius"_key].as<float>(), 0.5f);
  EXPECT_TRUE((*nb)["blocking"_key].as<bool>());
}

TEST_F(SceneClassesTest, NavBlockingComponentBlockingFlagIsAPlainWritableField) {
  auto nb = dynamic::instantiate<genie::nav_blocking_component>("genie"_key, "NavBlockingComponent"_key);
  EXPECT_TRUE(nb->blocking()); // Warm the cached field* before writing through it.
  (*nb)["blocking"_key] = false;
  EXPECT_FALSE((*nb)["blocking"_key].as<bool>());
  EXPECT_FALSE(nb->blocking());
}

TEST_F(SceneClassesTest, NavBlockingComponentClonePreservesConcreteType) {
  auto nb = dynamic::instantiate<genie::nav_blocking_component>("genie"_key, "NavBlockingComponent"_key);
  (*nb)["shape"_key] = "Circle"_key;
  (*nb)["blocking"_key] = false;

  dynamic_ptr cloned = nb->clone_ptr();
  auto* cloned_nb = dynamic_cast<genie::nav_blocking_component*>(cloned.get());
  ASSERT_NE(cloned_nb, nullptr);
  EXPECT_EQ((*cloned_nb)["shape"_key].as<bison::key_t>().id, "Circle"_key.id);
  EXPECT_FALSE((*cloned_nb)["blocking"_key].as<bool>());
}

// ── nav_terrain_component ────────────────────────────────────────────────────

TEST_F(SceneClassesTest, NavTerrainComponentDefaults) {
  auto nt = dynamic::instantiate<genie::nav_terrain_component>("genie"_key, "NavTerrainComponent"_key);
  ASSERT_NE(nt, nullptr);
  EXPECT_EQ((*nt)["shape"_key].as<bison::key_t>().id, "Box"_key.id);
  EXPECT_FLOAT_EQ((*nt)["width"_key].as<float>(), 1.0f);
  EXPECT_FLOAT_EQ((*nt)["height"_key].as<float>(), 1.0f);
  EXPECT_FLOAT_EQ((*nt)["radius"_key].as<float>(), 0.5f);
  EXPECT_FLOAT_EQ((*nt)["cost_multiplier"_key].as<float>(), 1.0f);
}

TEST_F(SceneClassesTest, NavTerrainComponentClonePreservesConcreteType) {
  auto nt = dynamic::instantiate<genie::nav_terrain_component>("genie"_key, "NavTerrainComponent"_key);
  (*nt)["cost_multiplier"_key] = 2.0f;

  dynamic_ptr cloned = nt->clone_ptr();
  auto* cloned_nt = dynamic_cast<genie::nav_terrain_component*>(cloned.get());
  ASSERT_NE(cloned_nt, nullptr);
  EXPECT_FLOAT_EQ((*cloned_nt)["cost_multiplier"_key].as<float>(), 2.0f);
}

// ── scene nav_* config fields ────────────────────────────────────────────────

TEST_F(SceneClassesTest, SceneNavFieldsHaveSensibleDefaults) {
  auto s = dynamic::instantiate<genie::scene>("genie"_key, "Scene"_key);
  ASSERT_NE(s, nullptr);
  EXPECT_FLOAT_EQ((*s)["nav_grid_cell_size"_key].as<float>(), 32.0f);
  // Navigation follows the physics plane (spec/56_scene_grid 3.6).
  EXPECT_EQ(s->findField("nav_mode"_key), nullptr);
  EXPECT_EQ(s->findField("space"_key), nullptr);
  EXPECT_FLOAT_EQ((*s)["nav_jump_height"_key].as<float>(), 0.0f);
  EXPECT_FLOAT_EQ((*s)["nav_jump_distance"_key].as<float>(), 0.0f);
  EXPECT_FLOAT_EQ((*s)["nav_agent_radius"_key].as<float>(), 0.0f);
  EXPECT_FLOAT_EQ((*s)["nav_bounds_margin"_key].as<float>(), 64.0f);
}

// ── object tree / world_transform ────────────────────────────────────────────

TEST_F(SceneClassesTest, ChildWorldTransformComposesParentAndChildPose) {
  auto scene = dynamic::instantiate<genie::scene>("genie"_key, "Scene"_key);
  auto game_layer = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
  auto parent = dynamic::instantiate<genie::object>("genie"_key, "Object"_key);
  auto child = dynamic::instantiate<genie::object>("genie"_key, "Object"_key);

  auto parent_pose = dynamic::instantiate<genie::pose_component>("genie"_key, "PoseComponent"_key);
  parent_pose->set_position(10.0f, 5.0f);
  parent->set_component("PoseComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(parent_pose)});

  auto child_pose = dynamic::instantiate<genie::pose_component>("genie"_key, "PoseComponent"_key);
  child_pose->set_position(1.0f, 2.0f);
  child->set_component("PoseComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(child_pose)});

  parent->add_child("child"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(child)});
  game_layer->add_object("parent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(parent)});
  scene->add_layer("game"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(game_layer)});

  genie::link_parents(*parent);

  auto expected = genie::transform2d::compose(parent_pose->local_transform(), child_pose->local_transform());
  auto actual = child->world_transform();
  EXPECT_FLOAT_EQ(actual.tx, expected.tx);
  EXPECT_FLOAT_EQ(actual.ty, expected.ty);
  EXPECT_FLOAT_EQ(actual.m00, expected.m00);
  EXPECT_FLOAT_EQ(actual.m11, expected.m11);
}

TEST_F(SceneClassesTest, FaceTurnsToTheNearestDirection) {
  auto pose = dynamic::instantiate<genie::pose_component>("genie"_key, "PoseComponent"_key);
  EXPECT_EQ(pose->facing(), genie::facing::south);
  pose->face(3.0f, 0.5f);
  EXPECT_EQ(pose->facing(), genie::facing::east);
  EXPECT_EQ((*pose)["facing"_key].as<bdg::bison::key_t>(), "East"_key);
  pose->face(0.0f, 0.0f); // stopped: keeps looking there
  EXPECT_EQ(pose->facing(), genie::facing::east);

  dynamic params;
  params["x"_key] = -1.0f;
  params["y"_key] = -1.0f;
  pose->call("face"_key, params);
  EXPECT_EQ(pose->facing(), genie::facing::north_west);
  (*pose)["facing"_key] = "SouthWest"_key; // a raw write
  EXPECT_EQ(pose->facing(), genie::facing::south_west);
  for (int i = 0; i < genie::kDirectionSlots; ++i) {
    pose->set_facing(static_cast<genie::facing>(i));
    EXPECT_EQ(pose->facing(), static_cast<genie::facing>(i));
  }
  EXPECT_EQ((*pose)["facing"_key].as<bdg::bison::key_t>(), "SouthSouthWest"_key);
}

TEST_F(SceneClassesTest, WorldFacingAddsUpTheParents) {
  auto parent = genie::object::create("Horse");
  auto child = genie::object::create("Rider");
  auto grandchild = genie::object::create("Lamp"); // no pose of its own
  auto parent_pose = dynamic::instantiate<genie::pose_component>("genie"_key, "PoseComponent"_key);
  auto child_pose = dynamic::instantiate<genie::pose_component>("genie"_key, "PoseComponent"_key);
  parent->set_component("PoseComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(parent_pose)});
  child->set_component("PoseComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(child_pose)});
  child->add_child("Lamp"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(grandchild)});
  parent->add_child("Rider"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(child)});
  genie::link_parents(*parent);

  parent_pose->set_facing(genie::facing::east);
  EXPECT_EQ(child->world_facing(), genie::facing::east);
  child_pose->set_facing(genie::facing::north); // looks backwards
  EXPECT_EQ(child->world_facing(), genie::facing::west);
  EXPECT_EQ(grandchild->world_facing(), genie::facing::west);
  EXPECT_EQ(parent->world_facing(), genie::facing::east);
}

TEST_F(SceneClassesTest, AddChildToALinkedObjectLinksTheChild) {
  // No explicit link_parents(): add_child() must link the child itself, so
  // a caller that can't run link_parents() (an RMI client) still gets a
  // correct world transform.
  auto game_layer =
      dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
  auto parent = dynamic::instantiate<genie::object>("genie"_key, "Object"_key);
  auto parent_pose = dynamic::instantiate<genie::pose_component>(
      "genie"_key, "PoseComponent"_key);
  parent_pose->set_position(10.0f, 5.0f);
  parent->set_component(
      "PoseComponent"_key,
      dynamic_ptr{std::static_pointer_cast<dynamic>(parent_pose)});
  game_layer->add_object(
      "parent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(parent)});

  auto child = dynamic::instantiate<genie::object>("genie"_key, "Object"_key);
  auto child_pose = dynamic::instantiate<genie::pose_component>(
      "genie"_key, "PoseComponent"_key);
  child_pose->set_position(1.0f, 2.0f);
  child->set_component(
      "PoseComponent"_key,
      dynamic_ptr{std::static_pointer_cast<dynamic>(child_pose)});
  parent->add_child(
      "child"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(child)});

  auto actual = child->world_transform();
  EXPECT_FLOAT_EQ(actual.tx, 11.0f);
  EXPECT_FLOAT_EQ(actual.ty, 7.0f);
}

TEST_F(SceneClassesTest, RootObjectWorldTransformIsItsOwnLocalTransform) {
  auto root = dynamic::instantiate<genie::object>("genie"_key, "Object"_key);
  auto pose = dynamic::instantiate<genie::pose_component>("genie"_key, "PoseComponent"_key);
  pose->set_position(7.0f, 0.0f);
  root->set_component("PoseComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(pose)});

  auto world = root->world_transform();
  EXPECT_FLOAT_EQ(world.tx, 7.0f);
}

TEST_F(SceneClassesTest, FindComponentCachedComponentsFieldSurvivesAttachAfterFirstLookup) {
  auto obj = dynamic::instantiate<genie::object>("genie"_key, "Object"_key);
  // Warm object::find_component()'s cached "components" field* on an object
  // with no components attached yet, before attaching one -- proves the
  // cache observes the later structural write rather than going stale
  // (component.hpp's "Hot field pointer cache" section).
  EXPECT_EQ(obj->find_component("PoseComponent"_key), nullptr);

  auto pose = dynamic::instantiate<genie::pose_component>("genie"_key, "PoseComponent"_key);
  pose->set_position(3.0f, 4.0f);
  auto* pose_raw = pose.get();
  obj->set_component("PoseComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(pose)});

  auto* found = obj->find_component("PoseComponent"_key);
  ASSERT_NE(found, nullptr);
  EXPECT_EQ(found, static_cast<genie::component*>(pose_raw));
  EXPECT_EQ(obj->find_component("LightComponent"_key), nullptr);

  obj->remove_component("PoseComponent"_key);
  EXPECT_EQ(obj->find_component("PoseComponent"_key), nullptr);
}

// ── transform memos (spec/59_main_loop_performance section 3.3) ─────────────

namespace {

void expect_transform_eq(const genie::transform2d& a, const genie::transform2d& b) {
  EXPECT_FLOAT_EQ(a.m00, b.m00);
  EXPECT_FLOAT_EQ(a.m01, b.m01);
  EXPECT_FLOAT_EQ(a.m10, b.m10);
  EXPECT_FLOAT_EQ(a.m11, b.m11);
  EXPECT_FLOAT_EQ(a.tx, b.tx);
  EXPECT_FLOAT_EQ(a.ty, b.ty);
}

std::shared_ptr<genie::pose_component> make_pose(float x, float y) {
  auto pose = dynamic::instantiate<genie::pose_component>("genie"_key, "PoseComponent"_key);
  pose->set_position(x, y);
  return pose;
}

} // namespace

TEST_F(SceneClassesTest, EveryPoseWritePathChangesTheLocalTransformAtOnce) {
  auto pose = make_pose(1.0f, 2.0f);
  expect_transform_eq(pose->local_transform(), genie::transform2d::from_trs({1.0f, 2.0f}, 0.0f, {1.0f, 1.0f}));

  pose->set_rotation(0.5f);
  expect_transform_eq(pose->local_transform(), genie::transform2d::from_trs({1.0f, 2.0f}, 0.5f, {1.0f, 1.0f}));

  pose->set_scale(2.0f, 3.0f);
  expect_transform_eq(pose->local_transform(), genie::transform2d::from_trs({1.0f, 2.0f}, 0.5f, {2.0f, 3.0f}));

  // Raw field writes, as deserialization, the editor and RMI make them.
  (*pose)["rotation"_key] = 1.25f;
  expect_transform_eq(pose->local_transform(), genie::transform2d::from_trs({1.0f, 2.0f}, 1.25f, {2.0f, 3.0f}));
  (*pose)["scale"_key] = std::vector<float>{0.5f, 4.0f};
  expect_transform_eq(pose->local_transform(), genie::transform2d::from_trs({1.0f, 2.0f}, 1.25f, {0.5f, 4.0f}));
  (*pose)["position"_key] = std::vector<float>{-3.0f, 7.0f, 1.0f};
  expect_transform_eq(pose->local_transform(), genie::transform2d::from_trs({-3.0f, 7.0f}, 1.25f, {0.5f, 4.0f}));

  // Back to values seen before: still rebuilt, not a stale memo.
  (*pose)["rotation"_key] = 0.5f;
  (*pose)["scale"_key] = std::vector<float>{2.0f, 3.0f};
  expect_transform_eq(pose->local_transform(), genie::transform2d::from_trs({-3.0f, 7.0f}, 0.5f, {2.0f, 3.0f}));
}

TEST_F(SceneClassesTest, PoseLookupSeesEveryChangeToTheComponents) {
  auto obj = dynamic::instantiate<genie::object>("genie"_key, "Object"_key);
  EXPECT_EQ(obj->pose(), nullptr);
  EXPECT_FLOAT_EQ(obj->world_transform().tx, 0.0f);

  auto first = make_pose(1.0f, 0.0f);
  obj->set_component("PoseComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(first)});
  EXPECT_EQ(obj->pose(), first.get());
  EXPECT_FLOAT_EQ(obj->world_transform().tx, 1.0f);

  auto second = make_pose(2.0f, 0.0f);
  obj->set_component("PoseComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(second)});
  EXPECT_EQ(obj->pose(), second.get());
  EXPECT_FLOAT_EQ(obj->world_transform().tx, 2.0f);

  obj->remove_component("PoseComponent"_key);
  EXPECT_EQ(obj->pose(), nullptr);
  EXPECT_FLOAT_EQ(obj->world_transform().tx, 0.0f);

  // An entry written in place into the collection, bypassing the setter.
  obj->set_component("PoseComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(first)});
  EXPECT_FLOAT_EQ(obj->world_transform().tx, 1.0f);
  auto third = make_pose(3.0f, 0.0f);
  (*(*obj)["components"_key].as<dynamic_ptr>())["PoseComponent"_key] = dynamic_ptr{std::static_pointer_cast<dynamic>(third)};
  obj->components_changed(); // such a write is not seen by itself (spec/66 CPU-5)
  EXPECT_EQ(obj->pose(), third.get());
  EXPECT_FLOAT_EQ(obj->world_transform().tx, 3.0f);

  // A whole new collection written over the field.
  auto fourth = make_pose(4.0f, 0.0f);
  dynamic_ptr comps{bison::key_t{0U}, {}};
  comps["PoseComponent"_key] = dynamic_ptr{std::static_pointer_cast<dynamic>(fourth)};
  (*obj)["components"_key] = comps;
  EXPECT_EQ(obj->pose(), fourth.get());
  EXPECT_FLOAT_EQ(obj->draw_transform().tx, 4.0f);
}

TEST_F(SceneClassesTest, ParentLookupSeesRelinksAndUnlinks) {
  auto a = dynamic::instantiate<genie::object>("genie"_key, "Object"_key);
  auto b = dynamic::instantiate<genie::object>("genie"_key, "Object"_key);
  auto child = dynamic::instantiate<genie::object>("genie"_key, "Object"_key);
  a->set_component("PoseComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(make_pose(10.0f, 0.0f))});
  b->set_component("PoseComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(make_pose(20.0f, 0.0f))});
  child->set_component("PoseComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(make_pose(1.0f, 0.0f))});

  a->add_child("c"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(child)});
  EXPECT_EQ(child->linked_parent(), a.get());
  EXPECT_FLOAT_EQ(child->world_transform().tx, 11.0f);

  b->add_child("c"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(child)});
  EXPECT_EQ(child->linked_parent(), b.get());
  EXPECT_FLOAT_EQ(child->world_transform().tx, 21.0f);

  child->setUserdata(nullptr);
  EXPECT_EQ(child->linked_parent(), nullptr);
  EXPECT_FLOAT_EQ(child->world_transform().tx, 1.0f);
}

TEST_F(SceneClassesTest, TextureFilterIsAFieldOfLayersAndOfWhatDrawsImages) {
  const auto check = [](auto& component) {
    EXPECT_FALSE(component.filter());
    component["texture_filter"_key] = "PixelArt"_key;
    EXPECT_EQ(component.filter(), genie::texture_filter::PixelArt);
    component["texture_filter"_key] = "Linear"_key;
    EXPECT_EQ(component.filter(), genie::texture_filter::Linear);
    component["texture_filter"_key] = "Inherit"_key;
    EXPECT_FALSE(component.filter());
  };
  check(*dynamic::instantiate<genie::sprite_component>("genie"_key, "SpriteComponent"_key));
  check(*dynamic::instantiate<genie::tilemap_component>("genie"_key, "TilemapComponent"_key));
  check(*dynamic::instantiate<genie::particle_emitter_component>("genie"_key, "ParticleEmitterComponent"_key));

  auto layer = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
  EXPECT_FALSE(layer->filter());
  (*layer)["texture_filter"_key] = "Nearest"_key;
  EXPECT_EQ(layer->filter(), genie::texture_filter::Nearest);
}

// ── layer / scene ─────────────────────────────────────────────────────────────

TEST_F(SceneClassesTest, LayerVisibleCachedAccessorSurvivesAWriteAfterFirstRead) {
  auto game_layer = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
  ASSERT_NE(game_layer, nullptr);
  EXPECT_TRUE(game_layer->visible()); // Warm the cached field* before writing through it.
  (*game_layer)["visible"_key] = false;
  EXPECT_FALSE((*game_layer)["visible"_key].as<bool>());
  EXPECT_FALSE(game_layer->visible());
}

TEST_F(SceneClassesTest, LayerObjectsFieldHasNoOrderingOfItsOwn) {
  // Only layers within a scene are depth-sorted (via "order"); objects
  // within one layer have no explicit render-order field per
  // spec/04_scene_graph/DESIGN.md's "Core types" section -- confirmed here by
  // simply asserting layer has no "order"-driven ordering helper for its own
  // "objects" collection (scene::for_each_layer_ordered() is the only
  // ordered-iteration entry point in this step).
  auto game_layer = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
  auto a = dynamic::instantiate<genie::object>("genie"_key, "Object"_key);
  auto b = dynamic::instantiate<genie::object>("genie"_key, "Object"_key);
  game_layer->add_object("a"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(a)});
  game_layer->add_object("b"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(b)});

  auto* objects = (*game_layer)["objects"_key].as<dynamic_ptr>().get();
  ASSERT_NE(objects, nullptr);
  size_t count = 0;
  objects->forEachChild<genie::object>([&](bison::key_t, genie::object&) { ++count; });
  EXPECT_EQ(count, 2u);
}

TEST_F(SceneClassesTest, LayerForEachDescendantVisitsWholeSubtreeRegardlessOfSpriteComponent) {
  // Proves for_each_descendant() isn't mesh-cell-gated: light_component
  // objects (with no sprite_component at all) still get visited, since
  // they're never inserted into the quad-tree culling index.
  auto game_layer = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
  auto parent = dynamic::instantiate<genie::object>("genie"_key, "Object"_key);
  auto child = dynamic::instantiate<genie::object>("genie"_key, "Object"_key);

  auto light = dynamic::instantiate<genie::light_component>("genie"_key, "LightComponent"_key);
  child->set_component("LightComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(light)});

  parent->add_child("child"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(child)});
  game_layer->add_object("parent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(parent)});

  std::vector<genie::object*> visited;
  game_layer->for_each_descendant([&](genie::object& obj) { visited.push_back(&obj); });

  EXPECT_EQ(visited.size(), 2u);
}

TEST_F(SceneClassesTest, ScenesLayersRenderBackToFrontByOrder) {
  auto s = dynamic::instantiate<genie::scene>("genie"_key, "Scene"_key);
  auto back = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
  auto front = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
  (*back)["order"_key] = int32_t{0};
  (*front)["order"_key] = int32_t{10};

  // Add out of order to confirm sorting, not insertion order, decides the
  // iteration sequence.
  s->add_layer("front"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(front)});
  s->add_layer("back"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(back)});

  std::vector<bison::key_t> visited;
  s->for_each_layer_ordered([&](bison::key_t k, genie::layer&) { visited.push_back(k); });

  ASSERT_EQ(visited.size(), 2u);
  EXPECT_EQ(visited[0].id, "back"_key.id);
  EXPECT_EQ(visited[1].id, "front"_key.id);
}

TEST_F(SceneClassesTest, ClonePreservesConcreteTypesAtEveryLevel) {
  auto s = dynamic::instantiate<genie::scene>("genie"_key, "Scene"_key);
  auto game_layer = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
  auto obj = dynamic::instantiate<genie::object>("genie"_key, "Object"_key);
  auto pose = dynamic::instantiate<genie::pose_component>("genie"_key, "PoseComponent"_key);

  obj->set_component("PoseComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(pose)});
  game_layer->add_object("obj"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});
  s->add_layer("layer"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(game_layer)});

  dynamic_ptr cloned = s->clone_ptr();
  auto* cloned_scene = dynamic_cast<genie::scene*>(cloned.get());
  ASSERT_NE(cloned_scene, nullptr);

  auto* layers = (*cloned_scene)["layers"_key].as<dynamic_ptr>().get();
  ASSERT_NE(layers, nullptr);
  auto* cloned_layer = dynamic_cast<genie::layer*>(layers->findField<dynamic_ptr>("layer"_key)->get());
  ASSERT_NE(cloned_layer, nullptr);

  auto* objects = (*cloned_layer)["objects"_key].as<dynamic_ptr>().get();
  ASSERT_NE(objects, nullptr);
  auto* cloned_obj = dynamic_cast<genie::object*>(objects->findField<dynamic_ptr>("obj"_key)->get());
  ASSERT_NE(cloned_obj, nullptr);

  auto* cloned_pose = dynamic_cast<genie::pose_component*>(cloned_obj->find_component("PoseComponent"_key));
  EXPECT_NE(cloned_pose, nullptr);
}

// ── object identity / addressing ─────────────────────────────────────────────

TEST_F(SceneClassesTest, CreateAssignsAUniqueNonZeroId) {
  auto a = genie::object::create("A");
  auto b = genie::object::create("B");
  ASSERT_NE(a, nullptr);
  ASSERT_NE(b, nullptr);
  auto id_a = (*a)["id"_key].as<bison::key_t>();
  auto id_b = (*b)["id"_key].as<bison::key_t>();
  EXPECT_NE(id_a.id, 0u);
  EXPECT_NE(id_b.id, 0u);
  EXPECT_NE(id_a.id, id_b.id);
  EXPECT_EQ((*a)["name"_key].as<std::string>(), "A");
  EXPECT_EQ(a->id(), id_a);
  EXPECT_EQ(b->id(), id_b);
}

TEST_F(SceneClassesTest, ObjectIdCachedAccessorSurvivesAWriteAfterFirstRead) {
  auto obj = genie::object::create("Solo");
  ASSERT_NE(obj, nullptr);

  // Warm object::id()'s cached field* before overwriting "id" through the
  // plain field -- proves the cache stores the field*, not the value read
  // the first time (component.hpp's "Hot field pointer cache").
  bison::key_t original = obj->id();
  EXPECT_NE(original.id, 0u);

  bison::key_t replacement{original.id + 1};
  (*obj)["id"_key] = replacement;
  EXPECT_EQ(obj->id(), replacement);
}

// ── scene object index (find_object) ─────────────────────────────────────────

TEST_F(SceneClassesTest, FindObjectResolvesAnIndexedObjectById) {
  auto s = dynamic::instantiate<genie::scene>("genie"_key, "Scene"_key);
  auto game_layer = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
  auto obj = genie::object::create("Solo");
  genie::object* obj_ptr = obj.get();
  auto id = (*obj)["id"_key].as<bison::key_t>();

  game_layer->add_object("obj"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});
  s->add_layer("L"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(game_layer)});

  s->reindex_objects();
  EXPECT_EQ(s->find_object(id), obj_ptr);
}

TEST_F(SceneClassesTest, FindObjectReturnsNullForAnUnknownId) {
  auto s = dynamic::instantiate<genie::scene>("genie"_key, "Scene"_key);
  s->reindex_objects();
  EXPECT_EQ(s->find_object(bison::key_t{12345u}), nullptr);
}

TEST_F(SceneClassesTest, FindObjectSurvivesReparentAfterReindexing) {
  // The whole point of id-based addressing (vs. a positional "children"-chain
  // path): a reference keeps resolving after the object moves to a
  // different parent.
  auto s = dynamic::instantiate<genie::scene>("genie"_key, "Scene"_key);
  auto game_layer = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
  auto parent_a = genie::object::create("ParentA");
  auto parent_b = genie::object::create("ParentB");
  auto child = genie::object::create("Child");
  genie::object* child_ptr = child.get();
  auto child_id = (*child)["id"_key].as<bison::key_t>();

  parent_a->add_child("child"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(child)});
  game_layer->add_object("a"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(parent_a)});
  game_layer->add_object("b"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(parent_b)});
  s->add_layer("L"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(game_layer)});

  s->reindex_objects();
  ASSERT_EQ(s->find_object(child_id), child_ptr);

  // Move "child" from parent_a to parent_b. parent_a/parent_b are the same
  // live objects reachable through the scene (add_object()/add_child() store
  // the dynamic_ptr directly, never a clone), so mutating through these
  // local handles is equivalent to mutating through the scene tree.
  dynamic_ptr moved = genie::remove_collection_entry(*parent_a, "children"_key, "child"_key);
  ASSERT_NE(moved, nullptr);
  parent_b->add_child("child"_key, moved);

  s->reindex_objects();
  EXPECT_EQ(s->find_object(child_id), child_ptr);
  EXPECT_EQ((*s->find_object(child_id))["name"_key].as<std::string>(), "Child");
}

TEST_F(SceneClassesTest, ReindexDropsARemovedObjectFromTheIndex) {
  auto s = dynamic::instantiate<genie::scene>("genie"_key, "Scene"_key);
  auto game_layer = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
  auto obj = genie::object::create("Solo");
  auto id = (*obj)["id"_key].as<bison::key_t>();

  game_layer->add_object("obj"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});
  s->add_layer("L"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(game_layer)});

  s->reindex_objects();
  ASSERT_NE(s->find_object(id), nullptr);

  genie::remove_collection_entry(*game_layer, "objects"_key, "obj"_key);
  s->reindex_objects();
  EXPECT_EQ(s->find_object(id), nullptr);
}

TEST_F(SceneClassesTest, LoadReindexesSoAFreshlyLoadedSceneIsImmediatelyQueryable) {
  static std::atomic<uint32_t> next_id{1};
  auto sync_sess = std::make_shared<wish::sync_context>(
      std::in_place, std::make_unique<wish::context>(bison::key_t{next_id.fetch_add(1)}));
  auto resource_dir = wish::context_wlock{*sync_sess}->resource_dir;

  auto s = dynamic::instantiate<genie::scene>("genie"_key, "Scene"_key);
  auto game_layer = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
  auto obj = genie::object::create("Solo");
  auto id = (*obj)["id"_key].as<bison::key_t>();
  game_layer->add_object("obj"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});
  s->add_layer("L"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(game_layer)});
  s->save("scene.bin", resource_dir);

  auto loaded = genie::scene::load("scene.bin", resource_dir);
  ASSERT_NE(loaded, nullptr);
  auto* found = loaded->find_object(id);
  ASSERT_NE(found, nullptr);
  EXPECT_EQ((*found)["name"_key].as<std::string>(), "Solo");
}

// ── generic bison-dispatch smoke test ──────────────────────────────────────
// (spec/18_architecture_migration/PLAN.md step 7)
//
// Drives object::set_component()/find_component()/add_child()/
// world_transform(), layer::add_object()/query()/remove_subtree(), and
// scene::add_layer()/reindex_objects()/find_object() purely through
// dynamic::call() -- the same generic path RMI and MCP use -- rather than
// each type's own typed C++ API.
TEST_F(SceneClassesTest, CoreSceneGraphCapabilitiesReachableViaGenericBisonDispatch) {
  auto sc = dynamic::instantiate<genie::scene>("genie"_key, "Scene"_key);
  auto lyr = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);

  dynamic& sc_dyn = *sc;
  dynamic add_layer_params;
  add_layer_params["name"_key] = "L"_key;
  add_layer_params["layer"_key] = std::static_pointer_cast<dynamic>(lyr);
  sc_dyn.call("add_layer"_key, add_layer_params);

  auto parent = genie::object::create("Parent");
  auto pose = dynamic::instantiate<genie::pose_component>("genie"_key, "PoseComponent"_key);
  pose->set_position(10.0f, 5.0f);

  dynamic& parent_dyn = *parent;
  dynamic set_component_params;
  set_component_params["class"_key] = "PoseComponent"_key;
  set_component_params["component"_key] = std::static_pointer_cast<dynamic>(pose);
  parent_dyn.call("set_component"_key, set_component_params);

  dynamic find_component_params;
  find_component_params["class"_key] = "PoseComponent"_key;
  dynamic found_component = parent_dyn.call("find_component"_key, find_component_params);
  ASSERT_NE(found_component.findField<dynamic_ptr>("component"_key), nullptr);

  auto child = genie::object::create("Child");
  dynamic add_child_params;
  add_child_params["name"_key] = "child"_key;
  add_child_params["child"_key] = std::static_pointer_cast<dynamic>(child);
  parent_dyn.call("add_child"_key, add_child_params);

  dynamic& lyr_dyn = *lyr;
  dynamic add_object_params;
  add_object_params["name"_key] = "parent"_key;
  add_object_params["object"_key] = std::static_pointer_cast<dynamic>(parent);
  lyr_dyn.call("add_object"_key, add_object_params);

  genie::link_parents(*parent);

  dynamic world_transform_result = parent_dyn.call("world_transform"_key, dynamic{});
  EXPECT_FLOAT_EQ(world_transform_result.get_as<float>("tx"_key, 0.0f), 10.0f);
  EXPECT_FLOAT_EQ(world_transform_result.get_as<float>("ty"_key, 0.0f), 5.0f);

  dynamic query_params;
  query_params["min_x"_key] = -1'000'000.0f;
  query_params["min_y"_key] = -1'000'000.0f;
  query_params["max_x"_key] = 1'000'000.0f;
  query_params["max_y"_key] = 1'000'000.0f;
  dynamic query_result = lyr_dyn.call("query"_key, query_params);
  (void)query_result; // No sprite_component attached, so this legitimately finds nothing --
                       // this call's purpose is proving it's reachable and doesn't throw.

  sc_dyn.call("reindex_objects"_key, dynamic{});
  dynamic find_object_params;
  find_object_params["id"_key] = parent->get_as<bison::key_t>("id"_key, bison::key_t{0U});
  dynamic find_object_result = sc_dyn.call("find_object"_key, find_object_params);
  auto* found_object = find_object_result.findField<dynamic_ptr>("object"_key);
  ASSERT_NE(found_object, nullptr);
  EXPECT_EQ((*found_object)->get_as<std::string>("name"_key, ""), "Parent");

  dynamic remove_subtree_params;
  remove_subtree_params["object"_key] = std::static_pointer_cast<dynamic>(parent);
  lyr_dyn.call("remove_subtree"_key, remove_subtree_params);
}


// ── camera_component::snap_to_pixels (spec/26_genie_app_and_demos G5) ──────

TEST(CameraPixelSnap, ZoomRoundsDownToAnIntegerOfAtLeastOne) {
  using cam = genie::camera_component;
  EXPECT_FLOAT_EQ(cam::snap_to_pixels({0, 0}, 3.7f, 640, 360).zoom, 3.0f);
  EXPECT_FLOAT_EQ(cam::snap_to_pixels({0, 0}, 2.0f, 640, 360).zoom, 2.0f);
  EXPECT_FLOAT_EQ(cam::snap_to_pixels({0, 0}, 0.4f, 640, 360).zoom, 1.0f);
  // A padded 712 px panel over 360 units is still 2x, not 1x.
  EXPECT_FLOAT_EQ(cam::snap_to_pixels({0, 0}, 712.0f / 360.0f, 640, 712).zoom, 2.0f);
}

TEST(CameraPixelSnap, IntegerWorldCoordinatesLandOnIntegerScreenPixels) {
  using cam = genie::camera_component;
  for (float w : {640.0f, 641.0f}) {
    for (float h : {360.0f, 361.0f}) {
      auto v = cam::snap_to_pixels({10.37f, -4.81f}, 3.0f, w, h);
      for (float world : {-5.0f, 0.0f, 12.0f}) {
        float sx = (world - v.position.x) * v.zoom + w * 0.5f;
        float sy = (world - v.position.y) * v.zoom + h * 0.5f;
        EXPECT_NEAR(sx, std::round(sx), 1e-3f) << "w=" << w;
        EXPECT_NEAR(sy, std::round(sy), 1e-3f) << "h=" << h;
      }
      // Moves by less than one screen pixel.
      EXPECT_LE(std::abs(v.position.x - 10.37f) * v.zoom, 0.5f + 1e-4f);
      EXPECT_LE(std::abs(v.position.y + 4.81f) * v.zoom, 0.5f + 1e-4f);
    }
  }
}

TEST(CameraPixelSnap, ReferenceViewFramesTheSameWorldAtEverySize) {
  using cam = genie::camera_component;
  constexpr float size = 180.0f; // orthographic_size: 2x on a 720 px screen
  for (float h : {303.0f, 454.0f, 720.0f, 747.0f, 1120.0f}) {
    const auto v = cam::snap_to_reference({10.37f, -4.81f}, h / (2.0f * size), h, 1280.0f, 720.0f);
    EXPECT_FLOAT_EQ(h / v.zoom, 360.0f) << "h=" << h; // visible world height
  }
  // At the reference size it is snap_to_pixels().
  const auto at = cam::snap_to_reference({10.37f, -4.81f}, 2.0f, 720.0f, 1280.0f, 720.0f);
  const auto plain = cam::snap_to_pixels({10.37f, -4.81f}, 2.0f, 1280.0f, 720.0f);
  EXPECT_FLOAT_EQ(at.zoom, plain.zoom);
  EXPECT_FLOAT_EQ(at.position.x, plain.position.x);
  EXPECT_FLOAT_EQ(at.position.y, plain.position.y);
}

TEST(CameraPixelSnap, TurnedViewsPutDiamondCornersOnWholePixels) {
  using cam = genie::camera_component;
  auto sc = dynamic::instantiate<genie::scene>("genie"_key, "Scene"_key);
  (*sc)["isometric_cell_width"_key] = int32_t{100};
  const float cell = sc->cell_size();
  for (const float zoom : {1.0f, 3.0f})
    for (const float h : {360.0f, 361.0f})
      for (int i = 0; i < 4; ++i) {
        genie::view_2d view;
        view.pitch = genie::view_pitch::isometric;
        view.heading = genie::heading_for(static_cast<genie::view_heading>(i), view.pitch);
        view.lift = -7.3f;
        view.size = {641.0f, h};
        const genie::vec2 at{13.0f - 31.7f * i, 50.0f};
        const auto v = cam::snap_to_pixels(at, zoom, view.size.x, view.size.y, view);
        view.camera = v.position;
        view.zoom = v.zoom;
        EXPECT_FLOAT_EQ(v.height, 7.3f);
        for (const genie::vec2 corner : {genie::vec2{0, 0}, genie::vec2{1, 0}, genie::vec2{-3, 2}}) {
          const genie::vec2 s = view.to_screen(corner * cell);
          EXPECT_NEAR(s.x, std::round(s.x), 2e-3f) << i;
          EXPECT_NEAR(s.y, std::round(s.y), 2e-3f) << i;
        }
        // The screen moves by half a pixel at most along each axis.
        const genie::vec2 moved = view.turn_vector(v.position - at) * zoom;
        EXPECT_LE(std::abs(moved.x), 0.501f);
        EXPECT_LE(std::abs(moved.y) * view.ground_squash(), 0.501f);
      }
}

TEST(CameraPixelSnap, SideViewSnapsTheCamerasHeight) {
  genie::view_2d view;
  view.pitch = genie::view_pitch::side;
  view.lift = -10.4f;
  const auto v = genie::camera_component::snap_to_pixels({3.3f, 5.5f}, 2.0f, 640, 361, view);
  EXPECT_FLOAT_EQ(v.position.x, 3.5f);
  EXPECT_FLOAT_EQ(v.position.y, 5.5f); // the depth row is kept
  EXPECT_NEAR(v.height * 2.0f + 180.5f, std::round(v.height * 2.0f + 180.5f), 1e-3f);
  EXPECT_NEAR(v.height, 10.4f, 0.26f);
}

TEST(SceneFields, IsometricCellWidthSetsTheCell) {
  auto sc = dynamic::instantiate<genie::scene>("genie"_key, "Scene"_key);
  (*sc)["cell_size"_key] = 20.0f;
  EXPECT_FLOAT_EQ(sc->cell_size(), 20.0f);
  (*sc)["isometric_cell_width"_key] = int32_t{128};
  EXPECT_NEAR(sc->cell_size(), 90.5097f, 1e-3f);
  (*sc)["isometric_cell_width"_key] = int32_t{127}; // to a multiple of 4
  EXPECT_EQ(sc->isometric_cell_width(), 128);
  (*sc)["isometric_cell_width"_key] = int32_t{1};
  EXPECT_EQ(sc->isometric_cell_width(), 4);
  (*sc)["isometric_cell_width"_key] = int32_t{-5};
  EXPECT_FLOAT_EQ(sc->cell_size(), 20.0f);
}

TEST(LightComponent, FloorPivotSetsFloorPointAndHeight) {
  genie::register_light_component();
  auto light = dynamic::instantiate<genie::light_component>("genie"_key, "LightComponent"_key);
  genie::transform2d world;
  world.tx = 10.0f;
  world.ty = 20.0f;
  // The default: a light 40 units above its floor point.
  auto p = light->placement(world);
  EXPECT_FLOAT_EQ(p.floor.y, 60.0f);
  EXPECT_FLOAT_EQ(p.height, 40.0f);

  (*light)["floor_pivot"_key] = std::vector<float>{5.0f, 12.0f};
  p = light->placement(world);
  EXPECT_FLOAT_EQ(p.floor.x, 15.0f);
  EXPECT_FLOAT_EQ(p.floor.y, 32.0f);
  EXPECT_FLOAT_EQ(p.height, 12.0f);
}

// ── camera_component::perspective (spec/49_fake_perspective) ───────────────

TEST(CameraPerspective, DefaultsToOrthographicAndClampsToTheSupportedRange) {
  using bdg::bison::dynamic;
  genie::camera_component cam{dynamic{}};
  EXPECT_FLOAT_EQ(cam.perspective(), 0.0f);
  cam["perspective"_key] = 0.3f;
  EXPECT_FLOAT_EQ(cam.perspective(), 0.3f);
  cam["perspective"_key] = 5.0f;
  EXPECT_FLOAT_EQ(cam.perspective(), 0.9f);
  cam["perspective"_key] = -1.0f;
  EXPECT_FLOAT_EQ(cam.perspective(), 0.0f);
}
