// MIT License © 2026 Binary Dice Games
#include <gtest/gtest.h>

#include "src/math/field_vector_view.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/material_component.hpp"
#include "src/scene/mesh_component.hpp"
#include "src/scene/object.hpp"
#include "src/scene/pose_component.hpp"
#include "src/scene/scene.hpp"
#include "src/server/genie_registry.hpp"

#include <context/context.hpp>

#include <atomic>
#include <vector>
#include <thread>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>

using namespace bdg::bison;

namespace genie = bdg::genie;
namespace wish = bdg::wish;
namespace bison = bdg::bison;

namespace {

// A throwaway Object subclass, registered only so a test below can exercise
// dynamic::deserialize_instance() against a new, previously-unexercised
// Object descendant -- every other test in this file only round-trips
// component descendants (pose_component, mesh_component, ...) nested
// inside a plain "Object", never a concrete object subclass itself (see
// object.hpp's "Subclassing for scripting/extension" doc comment). Safe to
// call more than once (dynamic::addClass() returns false, not throwing, on
// a duplicate registration -- see register_asset()'s own doc comment).
class test_gadget_object : public genie::object {
 public:
  explicit test_gadget_object(dynamic&& base) : object(std::move(base)) {}

  // Multi-level cloneable_dynamic override, same as texture_asset's own
  // (object's own mixin only covers `object` itself) -- not exercised by
  // the round-trip test below, but part of the documented subclassing
  // pattern this test class otherwise follows.
  dynamic_ptr clone_ptr() const override {
    dynamic_ptr result{std::make_shared<test_gadget_object>(dynamic{})};
    clone_into(*result);
    return result;
  }
};

void register_test_gadget_object() {
  auto proto = dynamic_ptr{"TestGadgetObject"_rkey, {}};
  proto->addField("charge"_rkey, field{int32_t{0}, attr<DisplayName>("Charge")});
  (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("Test Gadget"));
  dynamic::addClass("genie"_key, std::move(proto), "Object"_key,
                     dynamic::make_factory<test_gadget_object>("genie"_key, "TestGadgetObject"_key));
}

// One session's worth of state, providing a real sandboxed resource_dir --
// mirrors src/assets/tests/test_asset_manager.cpp's asset_manager_fixture.
struct SceneSerializationTest : public ::testing::Test {
  wish::sync_context_ptr sync_sess;
  std::filesystem::path resource_dir;

  void SetUp() override {
    genie::register_engine_classes();

    static std::atomic<uint32_t> next_id{1};
    sync_sess = std::make_shared<wish::sync_context>(
        std::in_place, std::make_unique<wish::context>(bison::key_t{next_id.fetch_add(1)}));
    resource_dir = wish::context_wlock{*sync_sess}->resource_dir;
  }

  // Builds a scene with one layer containing a two-level object tree:
  // a parent object (pose_component + mesh_component + material_component)
  // and one child object (pose_component only).
  genie::scene_ptr build_test_scene() {
    auto s = dynamic::instantiate<genie::scene>("genie"_key, "Scene"_key);
    auto game_layer = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);

    auto parent = dynamic::instantiate<genie::object>("genie"_key, "Object"_key);
    auto parent_pose = dynamic::instantiate<genie::pose_component>("genie"_key, "PoseComponent"_key);
    parent_pose->set_position(10.0f, 5.0f);
    (*parent_pose)["rotation"_key] = 0.25f;
    parent->set_component("PoseComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(parent_pose)});

    auto mesh = dynamic::instantiate<genie::mesh_component>("genie"_key, "MeshComponent"_key);
    (*mesh)["grid_cols"_key] = int32_t{2};
    (*mesh)["grid_rows"_key] = int32_t{3};
    (*mesh)["width"_key] = 64.0f;
    (*mesh)["height"_key] = 32.0f;
    parent->set_component("MeshComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(mesh)});

    auto material = dynamic::instantiate<genie::material_component>("genie"_key, "MaterialComponent"_key);
    material->set_material_name("materials/hero.mat");
    parent->set_component("MaterialComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(material)});

    auto child = dynamic::instantiate<genie::object>("genie"_key, "Object"_key);
    auto child_pose = dynamic::instantiate<genie::pose_component>("genie"_key, "PoseComponent"_key);
    child_pose->set_position(1.0f, 2.0f);
    child->set_component("PoseComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(child_pose)});

    parent->add_child("child"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(child)});
    game_layer->add_object("parent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(parent)});
    s->add_layer("game"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(game_layer)});

    genie::link_parents(*parent);
    return s;
  }
};

} // namespace

TEST_F(SceneSerializationTest, RoundTripPreservesConcreteTypesAtEveryLevel) {
  auto s = build_test_scene();
  s->save("test.scene", resource_dir);

  auto loaded = genie::scene::load("test.scene", resource_dir);
  ASSERT_NE(loaded, nullptr);

  auto* layers = loaded->findField<dynamic_ptr>("layers"_key);
  ASSERT_NE(layers, nullptr);
  ASSERT_NE(*layers, nullptr);
  auto* game_layer_field = (*layers)->findField<dynamic_ptr>("game"_key);
  ASSERT_NE(game_layer_field, nullptr);
  auto* loaded_layer = dynamic_cast<genie::layer*>(game_layer_field->get());
  ASSERT_NE(loaded_layer, nullptr);

  auto* objects = (*loaded_layer)["objects"_key].as<dynamic_ptr>().get();
  ASSERT_NE(objects, nullptr);
  auto* parent_field = objects->findField<dynamic_ptr>("parent"_key);
  ASSERT_NE(parent_field, nullptr);
  auto* loaded_parent = dynamic_cast<genie::object*>(parent_field->get());
  ASSERT_NE(loaded_parent, nullptr);

  auto* loaded_pose = dynamic_cast<genie::pose_component*>(loaded_parent->find_component("PoseComponent"_key));
  ASSERT_NE(loaded_pose, nullptr);
  auto* loaded_mesh = dynamic_cast<genie::mesh_component*>(loaded_parent->find_component("MeshComponent"_key));
  ASSERT_NE(loaded_mesh, nullptr);
  auto* loaded_material =
      dynamic_cast<genie::material_component*>(loaded_parent->find_component("MaterialComponent"_key));
  ASSERT_NE(loaded_material, nullptr);

  auto* children = (*loaded_parent)["children"_key].as<dynamic_ptr>().get();
  ASSERT_NE(children, nullptr);
  auto* child_field = children->findField<dynamic_ptr>("child"_key);
  ASSERT_NE(child_field, nullptr);
  auto* loaded_child = dynamic_cast<genie::object*>(child_field->get());
  ASSERT_NE(loaded_child, nullptr);
  EXPECT_NE(dynamic_cast<genie::pose_component*>(loaded_child->find_component("PoseComponent"_key)), nullptr);
}

TEST_F(SceneSerializationTest, RoundTripPreservesFieldValues) {
  auto s = build_test_scene();
  s->save("test.scene", resource_dir);
  auto loaded = genie::scene::load("test.scene", resource_dir);
  ASSERT_NE(loaded, nullptr);

  auto* layers = (*loaded)["layers"_key].as<dynamic_ptr>().get();
  auto* loaded_layer = dynamic_cast<genie::layer*>(layers->findField<dynamic_ptr>("game"_key)->get());
  auto* objects = (*loaded_layer)["objects"_key].as<dynamic_ptr>().get();
  auto* loaded_parent = dynamic_cast<genie::object*>(objects->findField<dynamic_ptr>("parent"_key)->get());

  auto* pose = dynamic_cast<genie::pose_component*>(loaded_parent->find_component("PoseComponent"_key));
  genie::vec2 position = static_cast<genie::vec2>(genie::vec2_field_view((*pose)["position"_key]));
  EXPECT_FLOAT_EQ(position.x, 10.0f);
  EXPECT_FLOAT_EQ(position.y, 5.0f);
  EXPECT_FLOAT_EQ((*pose)["rotation"_key].as<float>(), 0.25f);

  auto* mesh = dynamic_cast<genie::mesh_component*>(loaded_parent->find_component("MeshComponent"_key));
  EXPECT_EQ((*mesh)["grid_cols"_key].as<int32_t>(), 2);
  EXPECT_EQ((*mesh)["grid_rows"_key].as<int32_t>(), 3);
  EXPECT_FLOAT_EQ((*mesh)["width"_key].as<float>(), 64.0f);
  EXPECT_FLOAT_EQ((*mesh)["height"_key].as<float>(), 32.0f);

  auto* material = dynamic_cast<genie::material_component*>(loaded_parent->find_component("MaterialComponent"_key));
  EXPECT_EQ((*material)["material_name"_key].as<std::string>(), "materials/hero.mat");
}

TEST_F(SceneSerializationTest, RoundTripPreservesNavConfigFields) {
  auto s = build_test_scene();
  (*s)["nav_grid_cell_size"_key] = 16.0f;
  (*s)["nav_mode"_key] = "Sideview"_key;
  (*s)["nav_jump_height"_key] = 3.5f;
  (*s)["nav_jump_distance"_key] = 5.0f;
  (*s)["nav_agent_radius"_key] = 2.0f;
  (*s)["nav_bounds_margin"_key] = 100.0f;
  s->save("test.scene", resource_dir);

  auto loaded = genie::scene::load("test.scene", resource_dir);
  ASSERT_NE(loaded, nullptr);
  EXPECT_FLOAT_EQ((*loaded)["nav_grid_cell_size"_key].as<float>(), 16.0f);
  EXPECT_EQ((*loaded)["nav_mode"_key].as<bison::key_t>().id, "Sideview"_key.id);
  EXPECT_FLOAT_EQ((*loaded)["nav_jump_height"_key].as<float>(), 3.5f);
  EXPECT_FLOAT_EQ((*loaded)["nav_jump_distance"_key].as<float>(), 5.0f);
  EXPECT_FLOAT_EQ((*loaded)["nav_agent_radius"_key].as<float>(), 2.0f);
  EXPECT_FLOAT_EQ((*loaded)["nav_bounds_margin"_key].as<float>(), 100.0f);
}

TEST_F(SceneSerializationTest, WorldTransformMatchesPreSaveValueAfterLoad) {
  auto s = build_test_scene();

  auto* layers = (*s)["layers"_key].as<dynamic_ptr>().get();
  auto* pre_layer = dynamic_cast<genie::layer*>(layers->findField<dynamic_ptr>("game"_key)->get());
  auto* pre_objects = (*pre_layer)["objects"_key].as<dynamic_ptr>().get();
  auto* pre_parent = dynamic_cast<genie::object*>(pre_objects->findField<dynamic_ptr>("parent"_key)->get());
  auto* pre_children = (*pre_parent)["children"_key].as<dynamic_ptr>().get();
  auto* pre_child = dynamic_cast<genie::object*>(pre_children->findField<dynamic_ptr>("child"_key)->get());
  auto expected = pre_child->world_transform();

  s->save("test.scene", resource_dir);
  auto loaded = genie::scene::load("test.scene", resource_dir);

  auto* layers2 = (*loaded)["layers"_key].as<dynamic_ptr>().get();
  auto* loaded_layer = dynamic_cast<genie::layer*>(layers2->findField<dynamic_ptr>("game"_key)->get());
  auto* objects2 = (*loaded_layer)["objects"_key].as<dynamic_ptr>().get();
  auto* loaded_parent = dynamic_cast<genie::object*>(objects2->findField<dynamic_ptr>("parent"_key)->get());
  auto* children2 = (*loaded_parent)["children"_key].as<dynamic_ptr>().get();
  auto* loaded_child = dynamic_cast<genie::object*>(children2->findField<dynamic_ptr>("child"_key)->get());

  // link_parents() must have run post-load for this to work without an
  // explicit caller-side call.
  auto actual = loaded_child->world_transform();
  EXPECT_FLOAT_EQ(actual.tx, expected.tx);
  EXPECT_FLOAT_EQ(actual.ty, expected.ty);
  EXPECT_FLOAT_EQ(actual.m00, expected.m00);
  EXPECT_FLOAT_EQ(actual.m11, expected.m11);
}

TEST_F(SceneSerializationTest, LoadingCorruptedFileThrows) {
  auto s = build_test_scene();
  s->save("test.scene", resource_dir);

  // Truncate the file so a deserializer read runs past EOF.
  auto full_path = resource_dir / "test.scene";
  auto size = std::filesystem::file_size(full_path);
  std::filesystem::resize_file(full_path, size / 4);

  EXPECT_THROW(genie::scene::load("test.scene", resource_dir), std::runtime_error);
}

TEST_F(SceneSerializationTest, LoadingMissingFileThrows) {
  EXPECT_THROW(genie::scene::load("does_not_exist.scene", resource_dir), std::runtime_error);
}

TEST_F(SceneSerializationTest, SavePathOutsideSandboxIsRejected) {
  auto s = build_test_scene();
  EXPECT_THROW(s->save("../escape.scene", resource_dir), std::runtime_error);
}

TEST_F(SceneSerializationTest, LoadPathOutsideSandboxIsRejected) {
  EXPECT_THROW(genie::scene::load("../escape.scene", resource_dir), std::runtime_error);
}

TEST_F(SceneSerializationTest, ObjectSubclassRoundTripsWithConcreteTypeAndFields) {
  register_test_gadget_object();

  auto s = dynamic::instantiate<genie::scene>("genie"_key, "Scene"_key);
  auto lyr = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);

  auto gadget = dynamic::create_instance("genie"_key, "TestGadgetObject"_key);
  ASSERT_NE(dynamic_cast<genie::object*>(gadget.get()), nullptr);
  (*gadget)["name"_key] = std::string{"Gadget"};
  (*gadget)["charge"_key] = int32_t{42};

  lyr->add_object("gadget"_key, gadget);
  s->add_layer("game"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(lyr)});
  s->save("test_subclass.scene", resource_dir);

  auto loaded = genie::scene::load("test_subclass.scene", resource_dir);
  ASSERT_NE(loaded, nullptr);

  auto* layers = loaded->findField<dynamic_ptr>("layers"_key);
  ASSERT_NE(layers, nullptr);
  auto* game_layer_field = (*layers)->findField<dynamic_ptr>("game"_key);
  ASSERT_NE(game_layer_field, nullptr);
  auto* loaded_layer = dynamic_cast<genie::layer*>(game_layer_field->get());
  ASSERT_NE(loaded_layer, nullptr);

  auto* objects = (*loaded_layer)["objects"_key].as<dynamic_ptr>().get();
  ASSERT_NE(objects, nullptr);
  auto* gadget_field = objects->findField<dynamic_ptr>("gadget"_key);
  ASSERT_NE(gadget_field, nullptr);

  // The key assertion: deserialize_instance() must reconstruct the
  // registered subclass by its factory, not a plain object/dynamic.
  auto* loaded_gadget = dynamic_cast<test_gadget_object*>(gadget_field->get());
  ASSERT_NE(loaded_gadget, nullptr);
  EXPECT_EQ(loaded_gadget->get_as<std::string>("name"_key, std::string{}), "Gadget");
  EXPECT_EQ((*loaded_gadget)["charge"_key].as<int32_t>(), 42);
}

// ── Layer names (spec/26_genie_app_and_demos) ────────────────────────────────

TEST(SceneSerializationLayerNames, LoadRegistersTheSavedLayerName) {
  genie::register_engine_classes();
  // A key never registered by name in this process (key_t{} hashes only).
  const std::string readable = "LayerNameRoundTrip_7f3a";
  const bdg::bison::key_t layer_key{readable};
  ASSERT_FALSE(bdg::bison::lookup_registered_key_name(layer_key.id).has_value());

  auto sc = dynamic::instantiate<genie::scene>("genie"_key, "Scene"_key);
  auto lyr = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
  (*lyr)["name"_key] = readable;
  sc->add_layer(layer_key, dynamic_ptr{std::static_pointer_cast<dynamic>(lyr)});
  auto dir = std::filesystem::temp_directory_path() / "genie_layer_name_round_trip";
  std::filesystem::create_directories(dir);
  sc->save("s.scene", dir);
  auto loaded = genie::scene::load("s.scene", dir);
  std::filesystem::remove_all(dir);
  ASSERT_NE(loaded, nullptr);
  EXPECT_EQ(bdg::bison::lookup_registered_key_name(layer_key.id).value_or(""), readable);
}

TEST(SceneSerializationLayerNames, AddLayerRecordsARegisteredKeyName) {
  genie::register_engine_classes();
  bdg::bison::register_key_name(bdg::bison::hash("Foreground_c2d1"), "Foreground_c2d1");
  auto sc = dynamic::instantiate<genie::scene>("genie"_key, "Scene"_key);
  auto lyr = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
  sc->add_layer(bdg::bison::key_t{"Foreground_c2d1"}, dynamic_ptr{std::static_pointer_cast<dynamic>(lyr)});
  EXPECT_EQ(lyr->get_as<std::string>("name"_key, ""), "Foreground_c2d1");
}

// ── Mesh pivot (spec/27_sprite_sorting step 3) ──────────────────────────────

namespace {

genie::mesh_component* loaded_parent_mesh(const genie::scene_ptr& loaded) {
  auto* layers = (*loaded)["layers"_key].as<dynamic_ptr>().get();
  auto* loaded_layer = dynamic_cast<genie::layer*>(layers->findField<dynamic_ptr>("game"_key)->get());
  auto* objects = (*loaded_layer)["objects"_key].as<dynamic_ptr>().get();
  auto* parent = dynamic_cast<genie::object*>(objects->findField<dynamic_ptr>("parent"_key)->get());
  return dynamic_cast<genie::mesh_component*>(parent->find_component("MeshComponent"_key));
}

} // namespace

TEST_F(SceneSerializationTest, MeshPivotFieldsRoundTrip) {
  auto s = build_test_scene();
  auto* layers = (*s)["layers"_key].as<dynamic_ptr>().get();
  auto* game_layer = dynamic_cast<genie::layer*>(layers->findField<dynamic_ptr>("game"_key)->get());
  auto* parent = dynamic_cast<genie::object*>(
      (*game_layer)["objects"_key].as<dynamic_ptr>()->findField<dynamic_ptr>("parent"_key)->get());
  auto* mesh = dynamic_cast<genie::mesh_component*>(parent->find_component("MeshComponent"_key));
  (*mesh)["pivot"_key] = std::vector<float>{0.5f, 0.875f};
  (*mesh)["pivot_source"_key] = "Image"_key;
  s->save("test.scene", resource_dir);

  auto loaded = genie::scene::load("test.scene", resource_dir);
  ASSERT_NE(loaded, nullptr);
  auto* loaded_mesh = loaded_parent_mesh(loaded);
  ASSERT_NE(loaded_mesh, nullptr);
  EXPECT_FLOAT_EQ(loaded_mesh->field_pivot().x, 0.5f);
  EXPECT_FLOAT_EQ(loaded_mesh->field_pivot().y, 0.875f);
  EXPECT_TRUE(loaded_mesh->uses_image_pivot());
}

TEST_F(SceneSerializationTest, MeshSurfaceFieldsRoundTrip) {
  auto s = build_test_scene();
  auto* layers = (*s)["layers"_key].as<dynamic_ptr>().get();
  auto* game_layer = dynamic_cast<genie::layer*>(layers->findField<dynamic_ptr>("game"_key)->get());
  auto* parent = dynamic_cast<genie::object*>(
      (*game_layer)["objects"_key].as<dynamic_ptr>()->findField<dynamic_ptr>("parent"_key)->get());
  auto* mesh = dynamic_cast<genie::mesh_component*>(parent->find_component("MeshComponent"_key));
  mesh->set_image("textures/a.atlas#hero");
  (*mesh)["emissive"_key] = 0.25f;
  (*mesh)["shader_name"_key] = std::string{"shaders/toon.shader"};
  dynamic_ptr params{std::make_shared<dynamic>()};
  (*params)["rim"_key] = std::vector<float>{7.5f};
  (*mesh)["shader_params"_key] = params;
  dynamic_ptr textures{std::make_shared<dynamic>()};
  (*textures)["mask"_key] = std::string{"textures/mask.png"};
  (*mesh)["shader_textures"_key] = textures;
  s->save("test.scene", resource_dir);

  auto loaded = genie::scene::load("test.scene", resource_dir);
  ASSERT_NE(loaded, nullptr);
  auto* loaded_mesh = loaded_parent_mesh(loaded);
  ASSERT_NE(loaded_mesh, nullptr);
  EXPECT_EQ(loaded_mesh->image(), "textures/a.atlas#hero");
  EXPECT_FLOAT_EQ(loaded_mesh->emissive(), 0.25f);
  EXPECT_EQ(loaded_mesh->shader_name(), "shaders/toon.shader");
  auto loaded_params = (*loaded_mesh)["shader_params"_key].as<dynamic_ptr>();
  ASSERT_NE(loaded_params, nullptr);
  EXPECT_EQ(loaded_params->get_as<std::vector<float>>("rim"_key), (std::vector<float>{7.5f}));
  auto loaded_textures = (*loaded_mesh)["shader_textures"_key].as<dynamic_ptr>();
  ASSERT_NE(loaded_textures, nullptr);
  EXPECT_EQ(loaded_textures->get_as<std::string>("mask"_key), "textures/mask.png");
}

TEST_F(SceneSerializationTest, LegacyMeshLoadsCentred) {
  auto s = build_test_scene(); // sets no pivot fields
  s->save("test.scene", resource_dir);
  auto loaded = genie::scene::load("test.scene", resource_dir);
  ASSERT_NE(loaded, nullptr);
  auto* loaded_mesh = loaded_parent_mesh(loaded);
  ASSERT_NE(loaded_mesh, nullptr);
  EXPECT_FLOAT_EQ(loaded_mesh->pivot().x, 0.5f);
  EXPECT_FLOAT_EQ(loaded_mesh->pivot().y, 0.5f);
  EXPECT_FALSE(loaded_mesh->uses_image_pivot());
  genie::rect r = loaded_mesh->local_cell_rect(0); // 64x32 mesh, 2x3 grid
  EXPECT_FLOAT_EQ(r.min.x, -32.0f);
  EXPECT_FLOAT_EQ(r.min.y, -16.0f);
}

// ── Sort fields (spec/27_sprite_sorting step 5) ─────────────────────────────

TEST_F(SceneSerializationTest, SortFieldsRoundTrip) {
  auto s = build_test_scene();
  auto* layers = (*s)["layers"_key].as<dynamic_ptr>().get();
  auto* game_layer = dynamic_cast<genie::layer*>(layers->findField<dynamic_ptr>("game"_key)->get());
  (*game_layer)["sort_mode"_key] = "Axis"_key;
  (*game_layer)["sort_axis"_key] = std::vector<float>{1.0f, 1.0f};
  auto* parent = dynamic_cast<genie::object*>(
      (*game_layer)["objects"_key].as<dynamic_ptr>()->findField<dynamic_ptr>("parent"_key)->get());
  auto* pose = dynamic_cast<genie::pose_component*>(parent->find_component("PoseComponent"_key));
  (*pose)["sort_order"_key] = int32_t{3};
  (*pose)["sort_offset"_key] = std::vector<float>{0.0f, 12.0f};
  s->save("test.scene", resource_dir);

  auto loaded = genie::scene::load("test.scene", resource_dir);
  ASSERT_NE(loaded, nullptr);
  auto* loaded_layers = (*loaded)["layers"_key].as<dynamic_ptr>().get();
  auto* loaded_layer = dynamic_cast<genie::layer*>(loaded_layers->findField<dynamic_ptr>("game"_key)->get());
  EXPECT_EQ(loaded_layer->sort_mode_key().id, "Axis"_key.id);
  EXPECT_NEAR(loaded_layer->sort_axis().x, 0.70710678f, 1e-5f);
  auto* loaded_parent = dynamic_cast<genie::object*>(
      (*loaded_layer)["objects"_key].as<dynamic_ptr>()->findField<dynamic_ptr>("parent"_key)->get());
  auto* loaded_pose = dynamic_cast<genie::pose_component*>(loaded_parent->find_component("PoseComponent"_key));
  EXPECT_EQ(loaded_pose->sort_order(), 3);
  EXPECT_FLOAT_EQ(loaded_pose->sort_offset().y, 12.0f);
}

TEST_F(SceneSerializationTest, LegacyLayerLoadsInDepthMode) {
  auto s = build_test_scene(); // sets no sort fields
  s->save("test.scene", resource_dir);
  auto loaded = genie::scene::load("test.scene", resource_dir);
  ASSERT_NE(loaded, nullptr);
  auto* loaded_layers = (*loaded)["layers"_key].as<dynamic_ptr>().get();
  auto* loaded_layer = dynamic_cast<genie::layer*>(loaded_layers->findField<dynamic_ptr>("game"_key)->get());
  EXPECT_EQ(loaded_layer->sort_mode_key().id, "Depth"_key.id);
  EXPECT_FLOAT_EQ(loaded_layer->sort_axis().y, 1.0f);
}

// ── Concurrent loading (spec/35_async_loading step 1) ────────────────────────

// Workers build scenes while another thread instantiates and walks its own, as
// the asynchronous loader does beside the render thread.
TEST_F(SceneSerializationTest, ScenesLoadConcurrentlyWithOtherSceneWork) {
  build_test_scene()->save("concurrent.scene", resource_dir);

  std::atomic<int> failures{0};
  std::atomic<bool> stop{false};
  std::thread render([&] {
    while (!stop.load()) {
      auto s = build_test_scene();
      s->reindex_objects();
    }
  });
  std::vector<std::thread> workers;
  for (int w = 0; w < 4; ++w) {
    workers.emplace_back([&] {
      for (int i = 0; i < 50; ++i) {
        try {
          if (!genie::scene::load("concurrent.scene", resource_dir))
            ++failures;
        } catch (const std::exception&) {
          ++failures;
        }
      }
    });
  }
  for (auto& t : workers)
    t.join();
  stop.store(true);
  render.join();
  EXPECT_EQ(failures.load(), 0);
}
