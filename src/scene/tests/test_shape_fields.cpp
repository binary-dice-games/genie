// MIT License © 2026 Binary Dice Games
// The shape of a component: fields, cache, script methods
// (spec/74_shapes/DESIGN.md sections 3.2 and 3.3).
#include <gtest/gtest.h>

#include "src/editor/editor_icons.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/nav_blocking_component.hpp"
#include "src/scene/nav_terrain_component.hpp"
#include "src/scene/object.hpp"
#include "src/scene/pose_component.hpp"
#include "src/scene/rigidbody_component.hpp"
#include "src/scene/scene.hpp"
#include "src/scene/shape_fields.hpp"
#include "src/scene/trigger_component.hpp"
#include "src/server/genie_registry.hpp"

#include <memory>
#include <string>
#include <vector>

using namespace bdg::bison;

namespace genie = bdg::genie;

using genie::shape_kind;
using genie::vec2;
using genie::vec3;

namespace {

/// A component of an extension: everything by registration alone.
class test_shaped : public genie::shaped_component {
 public:
  explicit test_shaped(dynamic&& base) : shaped_component(std::move(base)) {}
  dynamic_ptr clone_ptr() const override {
    dynamic_ptr out{std::make_shared<test_shaped>(dynamic{})};
    clone_into(*out);
    return out;
  }
};

template <class T>
dynamic_ptr as_dynamic(const std::shared_ptr<T>& p) {
  return dynamic_ptr{std::static_pointer_cast<dynamic>(p)};
}

class ShapeFieldsTest : public ::testing::Test {
 protected:
  void SetUp() override {
    genie::register_engine_classes();
    static const bool registered = [] {
      auto proto = dynamic_ptr{"TestShapedComponent"_rkey, {}};
      genie::register_shape_fields(*proto,
          {.kinds = {shape_kind::point, shape_kind::box, shape_kind::circle, shape_kind::line, shape_kind::polygon,
               shape_kind::spline},
              .extra = {"Global"},
              .default_shape = "Line",
              .points = {{0, 0}, {10, 0}}});
      dynamic::addClass("genie"_key, std::move(proto), "Component"_key,
          dynamic::make_factory<test_shaped>("genie"_key, "TestShapedComponent"_key));
      return true;
    }();
    (void)registered;
    scene_ = dynamic::instantiate<genie::scene>("genie"_key, "Scene"_key);
    layer_ = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
    scene_->add_layer("L"_key, as_dynamic(layer_));
  }

  template <class Comp = test_shaped>
  std::shared_ptr<Comp> add(const char* klass, vec3 at, genie::object* parent = nullptr) {
    object_ = genie::object::create("O");
    pose_ = dynamic::instantiate<genie::pose_component>("genie"_key, "PoseComponent"_key);
    pose_->set_position(at.x, at.y, at.z);
    object_->set_component("PoseComponent"_key, as_dynamic(pose_));
    auto comp = dynamic::instantiate<Comp>("genie"_key, bdg::bison::key_t{klass});
    object_->set_component(bdg::bison::key_t{klass}, as_dynamic(comp));
    const bdg::bison::key_t name{"O" + std::to_string(count_++)};
    if (parent)
      parent->add_child(name, as_dynamic(object_));
    else
      layer_->add_object(name, as_dynamic(object_));
    return comp;
  }

  static dynamic args(std::initializer_list<std::pair<const char*, float>> values) {
    dynamic d;
    for (const auto& [name, value] : values)
      d[bdg::bison::key_t{name}] = value;
    return d;
  }
  static dynamic at(vec3 p) {
    dynamic d;
    d["position"_key] = std::vector<float>{p.x, p.y, p.z};
    return d;
  }
  static bool contains(dynamic& c, vec3 p) { return c.call("shape_contains"_key, at(p)).as<bool>("value"_key); }
  static vec3 as_vec3(const dynamic& r) {
    const auto& v = r.as<std::vector<float>>("value"_key);
    return v.size() == 3 ? vec3{v[0], v[1], v[2]} : vec3{NAN, NAN, NAN};
  }
  static vec3 closest(dynamic& c, vec3 p) { return as_vec3(c.call("shape_closest"_key, at(p))); }

  static void expect_near(vec3 a, vec3 b) { EXPECT_LT((a - b).length(), 1e-3f) << a.x << "," << a.y << "," << a.z; }

  std::shared_ptr<genie::scene> scene_;
  std::shared_ptr<genie::layer> layer_;
  std::shared_ptr<genie::object> object_;
  std::shared_ptr<genie::pose_component> pose_;
  int count_ = 0;
};

std::vector<std::string> names_of(const dynamic& proto) {
  std::vector<std::string> out;
  for (const auto& [name, value] : proto.findField("shape"_key)->findAttribute<Enum>()->entries())
    out.push_back(name);
  return out;
}

} // namespace

// ── Registration ──────────────────────────────────────────────────────────────

TEST_F(ShapeFieldsTest, ExistingComponentsKeepTheirFieldsAndDefaults) {
  for (const char* klass : {"TriggerComponent", "RigidbodyComponent", "NavBlockingComponent", "NavTerrainComponent"}) {
    const auto proto = genie::find_class_prototype("genie"_key, bdg::bison::key_t{klass});
    ASSERT_TRUE(proto) << klass;
    EXPECT_EQ(proto->as<bdg::bison::key_t>("shape"_key), "Box"_key) << klass;
    EXPECT_EQ(proto->as<std::vector<float>>("offset"_key), (std::vector<float>{0, 0})) << klass;
    EXPECT_FLOAT_EQ(proto->as<float>("width"_key), 1.0f) << klass;
    EXPECT_FLOAT_EQ(proto->as<float>("height"_key), 1.0f) << klass;
    EXPECT_FLOAT_EQ(proto->as<float>("radius"_key), 0.5f) << klass;
    EXPECT_FALSE(proto->findField("closed"_key)) << klass << ": an area needs no switch";
    EXPECT_TRUE(genie::shape_fields_of(bdg::bison::key_t{klass})) << klass;
  }
  EXPECT_EQ(names_of(*genie::find_class_prototype("genie"_key, "RigidbodyComponent"_key)),
      (std::vector<std::string>{"Box", "Circle", "Sprite"}));
  EXPECT_FALSE(genie::find_class_prototype("genie"_key, "RigidbodyComponent"_key)->findField("points"_key));
  EXPECT_TRUE(genie::find_class_prototype("genie"_key, "TriggerComponent"_key)->findField("points"_key));
  EXPECT_FALSE(genie::shape_fields_of("PoseComponent"_key));
}

TEST_F(ShapeFieldsTest, AnExtensionsComponentHasAShapeByRegistration) {
  auto c = add("TestShapedComponent", {100, 50, 0});
  EXPECT_EQ(c->shape().kind(), shape_kind::line);
  EXPECT_FLOAT_EQ(c->shape().length(), 10.0f);
  expect_near(as_vec3(c->call("shape_point"_key, args({{"distance", 4.0f}}))), {104, 50, 0});
}

TEST_F(ShapeFieldsTest, ExtraAndUnknownValues) {
  auto c = add("TestShapedComponent", {});
  (*c)["shape"_key] = "Global"_key;
  EXPECT_EQ(c->shape().kind(), shape_kind::none);
  (*c)["shape"_key] = "Nonsense"_key;
  EXPECT_EQ(c->shape().kind(), shape_kind::line) << "the default";
  auto rb = add<genie::rigidbody_component>("RigidbodyComponent", {});
  (*rb)["shape"_key] = "Polygon"_key;
  EXPECT_EQ(rb->shape().kind(), shape_kind::box) << "not offered";
}

TEST_F(ShapeFieldsTest, AnAreaSplineIsAlwaysClosed) {
  auto t = add<genie::trigger_component>("TriggerComponent", {});
  (*t)["shape"_key] = "Spline"_key;
  (*t)["points"_key] = std::vector<float>{0, 0, 40, 0, 20, 40};
  EXPECT_TRUE(t->shape().has_area());
  auto c = add("TestShapedComponent", {});
  (*c)["shape"_key] = "Spline"_key;
  (*c)["points"_key] = std::vector<float>{0, 0, 40, 0, 20, 40};
  EXPECT_FALSE(c->shape().has_area());
  (*c)["closed"_key] = true;
  EXPECT_TRUE(c->shape().has_area());
}

// ── Cache ─────────────────────────────────────────────────────────────────────

TEST_F(ShapeFieldsTest, TheRevisionChangesWithTheShapeOnly) {
  auto t = add<genie::trigger_component>("TriggerComponent", {});
  const auto first = t->shape_revision();
  EXPECT_EQ(t->shape_revision(), first);
  pose_->set_position(5, 5);
  (*t)["collision_layer"_key] = std::string{"Default"};
  EXPECT_EQ(t->shape_revision(), first);
  (*t)["width"_key] = 20.0f;
  EXPECT_NE(t->shape_revision(), first);
  EXPECT_FLOAT_EQ(t->shape().bounds().max.x, 10.0f);
  const auto second = t->shape_revision();
  (*t)["shape"_key] = "Polygon"_key;
  (*t)["points"_key] = std::vector<float>{0, 0, 10, 0, 0, 10, 99}; // an odd number is dropped
  EXPECT_NE(t->shape_revision(), second);
  EXPECT_EQ(t->shape().params().points.size(), 3u);
}

TEST_F(ShapeFieldsTest, AClonesShapeIsItsOwn) {
  auto t = add<genie::trigger_component>("TriggerComponent", {});
  (*t)["width"_key] = 20.0f;
  EXPECT_FLOAT_EQ(t->shape().bounds().max.x, 10.0f);
  auto copy = t->clone_ptr();
  auto& other = dynamic_cast<genie::shaped_component&>(*copy);
  other["width"_key] = 40.0f;
  EXPECT_FLOAT_EQ(other.shape().bounds().max.x, 20.0f);
  EXPECT_FLOAT_EQ(t->shape().bounds().max.x, 10.0f);
}

TEST_F(ShapeFieldsTest, BrokenNumbersDoNoHarm) {
  auto t = add<genie::trigger_component>("TriggerComponent", {});
  (*t)["width"_key] = NAN;
  EXPECT_FALSE(t->shape().has_area());
  const auto revision = t->shape_revision();
  EXPECT_EQ(t->shape_revision(), revision) << "not rebuilt each time";
  (*t)["shape"_key] = "Polygon"_key;
  (*t)["points"_key] = std::vector<float>(2 * 400, 1.0f);
  EXPECT_LE(t->shape().params().points.size(), genie::kMaxShapePoints);
}

TEST_F(ShapeFieldsTest, FieldValuesRoundTrip) {
  auto c = add("TestShapedComponent", {});
  const genie::shape_params wanted{.kind = shape_kind::circle, .offset = {3, 4}, .radius = 7};
  for (auto& [name, value] : genie::shape_field_values(wanted))
    (*c)[name] = value;
  EXPECT_EQ(c->shape().kind(), shape_kind::circle);
  EXPECT_EQ(c->shape().params().offset, (vec2{3, 4}));
  EXPECT_FLOAT_EQ(c->shape().params().radius, 7.0f);
}

// ── Where it is ───────────────────────────────────────────────────────────────

TEST_F(ShapeFieldsTest, MethodsFollowTheObject) {
  auto t = add<genie::trigger_component>("TriggerComponent", {100, 50, 8});
  (*t)["width"_key] = 40.0f;
  (*t)["height"_key] = 10.0f;
  EXPECT_TRUE(contains(*t, {119, 50, 0}));
  EXPECT_FALSE(contains(*t, {100, 56, 0}));
  expect_near(closest(*t, {200, 50, 0}), {120, 50, 8});
  pose_->set_rotation(1.57079633f);
  EXPECT_FALSE(contains(*t, {119, 50, 0}));
  EXPECT_TRUE(contains(*t, {100, 69, 0}));
  pose_->set_rotation(0);
  pose_->set_scale(-2, 1);
  EXPECT_TRUE(contains(*t, {139, 50, 0}));
  pose_->set_scale(0, 0);
  EXPECT_FALSE(contains(*t, {100, 50, 0})) << "scaled to nothing";
}

TEST_F(ShapeFieldsTest, MethodsFollowTheParent) {
  auto parent_shape = add<genie::trigger_component>("TriggerComponent", {100, 0, 0});
  auto parent = object_;
  pose_->set_scale(2, 2);
  auto t = add<genie::trigger_component>("TriggerComponent", {10, 0, 0}, parent.get());
  (*t)["width"_key] = 10.0f;
  EXPECT_TRUE(contains(*t, {129, 0, 0}));
  EXPECT_FALSE(contains(*t, {131, 0, 0}));
}

TEST_F(ShapeFieldsTest, AVerticalSceneStandsShapesUpright) {
  (*scene_)["physics_plane"_key] = "Vertical"_key;
  auto t = add<genie::trigger_component>("TriggerComponent", {100, 16, 50});
  (*t)["width"_key] = 10.0f;
  (*t)["height"_key] = 20.0f;
  EXPECT_TRUE(t->shape_upright());
  EXPECT_TRUE(contains(*t, {100, 16, 59}));
  EXPECT_FALSE(contains(*t, {100, 16, 61}));
  expect_near(closest(*t, {100, 0, 90}), {100, 16, 60});

  auto c = add("TestShapedComponent", {0, 16, 0});
  (*c)["points"_key] = std::vector<float>{0, 0, 0, -10}; // up
  expect_near(as_vec3(c->call("shape_direction"_key, args({{"distance", 4.0f}}))), {0, 0, 1});

  (*layer_)["screen_space"_key] = true;
  EXPECT_FALSE(t->shape_upright());
  EXPECT_TRUE(contains(*t, {100, 25, 0}));
}

TEST_F(ShapeFieldsTest, SamplesAreInside) {
  auto t = add<genie::trigger_component>("TriggerComponent", {100, 50, 0});
  (*t)["shape"_key] = "Polygon"_key;
  (*t)["points"_key] = std::vector<float>{0, 0, 40, 0, 40, 10, 10, 10, 10, 30, 0, 30};
  for (float u : {0.05f, 0.5f, 0.95f})
    for (float v : {0.05f, 0.5f, 0.95f})
      EXPECT_TRUE(contains(*t,
          as_vec3(t->call("shape_sample"_key, args({{"u", u}, {"v", v}})))));
  EXPECT_FLOAT_EQ(t->call("shape_length"_key, dynamic{}).as<float>("value"_key), 140.0f);
  EXPECT_FLOAT_EQ(t->call("shape_distance"_key, at({120, 40, 0})).as<float>("value"_key), 20.0f);
}
