// MIT License © 2026 Binary Dice Games
#include <gtest/gtest.h>

#include "src/baked/baked_prefab.hpp"
#include "src/baked/document_text.hpp"
#include "src/scene/field_codec.hpp"
#include "src/scene/object.hpp"
#include "src/scene/pose_component.hpp"
#include "src/scene/prefab_codec.hpp"
#include "src/scene/prefab_instance_component.hpp"
#include "src/server/genie_registry.hpp"

#include "src/bison/bison_serialization.hpp"

#include <cmath>
#include <limits>
#include <memory>
#include <string>
#include <vector>

using namespace bdg::bison;

namespace genie = bdg::genie;
namespace bison = bdg::bison;

namespace {

struct PrefabCodecTest : public ::testing::Test {
  void SetUp() override {
    genie::register_engine_classes();
  }
};

field round_trip(const field& f, const field* proto = nullptr) {
  return genie::value_to_field(genie::field_to_value(f, proto), proto);
}

/// Byte-exact comparison through bison's own serialization.
bison::buffer bytes_of(const field& f) {
  buffer_serializer ser;
  f.serialize(ser);
  return ser.buffer();
}

dynamic_ptr as_ptr(std::shared_ptr<genie::object> o) {
  return dynamic_ptr{std::static_pointer_cast<dynamic>(std::move(o))};
}

/// A two-level subtree: "Enemy" (pose + instance component) with child
/// "Weapon".
std::shared_ptr<genie::object> make_enemy() {
  auto root = genie::object::create("Enemy");
  (*root)["prefab_node"_key] = bison::key_t{0x80001234U};
  (*root)["tags"_key] = std::string{"enemy"};
  auto pose = dynamic::create_instance("genie"_key, "PoseComponent"_key);
  (*pose)["position"_key] = std::vector<float>{1.5f, -2.0f};
  (*pose)["rotation"_key] = 0.25f;
  root->set_component("PoseComponent"_key, pose);

  auto child = genie::object::create("Weapon");
  (*child)["sibling_order"_key] = int32_t{3};
  auto cpose = dynamic::create_instance("genie"_key, "PoseComponent"_key);
  (*cpose)["scale"_key] = std::vector<float>{2.0f, 2.0f};
  child->set_component("PoseComponent"_key, cpose);
  root->add_child("Weapon"_key, as_ptr(child));
  return root;
}

} // namespace

// ── field_codec ──────────────────────────────────────────────────────────────

TEST_F(PrefabCodecTest, ScalarsAndArraysRoundTripExactly) {
  std::vector<field> values = {
      field{true},
      field{int32_t{-42}},
      field{float{0.1f}},
      field{float{1.0f}},
      field{std::string{"hello"}},
      field{std::vector<float>{0.1f, 2.0f, -3.5f}},
  };
  for (const auto& v : values)
    EXPECT_EQ(bytes_of(round_trip(v)), bytes_of(v));
}

TEST_F(PrefabCodecTest, TypedValuesUsePrototypeForKeysAndIntArrays) {
  field key_proto{bison::key_t{0U}};
  field key_value{"PoseComponent"_key};
  auto j = genie::field_to_value(key_value, &key_proto);
  EXPECT_TRUE(j.is_string());
  EXPECT_EQ(
      bytes_of(genie::value_to_field(j, &key_proto)), bytes_of(key_value));

  field ints_proto{std::vector<int32_t>{}};
  field ints{std::vector<int32_t>{1, 2, 3}};
  EXPECT_TRUE(genie::field_to_value(ints, &ints_proto).is_array());
  EXPECT_EQ(bytes_of(round_trip(ints, &ints_proto)), bytes_of(ints));
}

TEST_F(PrefabCodecTest, UntypedAmbiguousValuesAreTagged) {
  field key_value{"Anything"_key};
  EXPECT_TRUE(genie::field_to_value(key_value).contains("$key"));
  EXPECT_EQ(bytes_of(round_trip(key_value)), bytes_of(key_value));

  field ints{std::vector<int32_t>{1, 2}};
  EXPECT_TRUE(genie::field_to_value(ints).contains("$ints"));
  EXPECT_EQ(bytes_of(round_trip(ints)), bytes_of(ints));

  // A long one, such as a tilemap's chunk, as runs; the array is read too.
  std::vector<int32_t> chunk(258, 0);
  chunk[0] = -1;
  chunk[20] = 7;
  chunk[21] = 7;
  const field tiles{chunk};
  EXPECT_EQ(genie::field_to_value(tiles)["$ints"], "-1 0*19 7*2 0*236");
  EXPECT_EQ(bytes_of(round_trip(tiles)), bytes_of(tiles));
  EXPECT_EQ(bytes_of(genie::value_to_field(genie::json{{"$ints", chunk}}, nullptr)), bytes_of(tiles));
}

TEST_F(PrefabCodecTest, NestedObjectsBytesAndNonFiniteFloatsUseBisonEscape) {
  dynamic_ptr nested{bison::key_t{0U}, {}};
  (*nested)["a"_key] = int32_t{5};
  (*nested)["b"_key] = std::string{"x"};
  EXPECT_TRUE(genie::field_to_value(field{nested}).contains("$obj")); // readable
  EXPECT_EQ(bytes_of(round_trip(field{nested})), bytes_of(field{nested}));
  std::vector<field> values = {
      field{std::vector<uint8_t>{0, 1, 255, 7}},
      field{std::numeric_limits<float>::infinity()},
      field{std::vector<bool>{true, false}},
  };
  for (const auto& v : values) {
    EXPECT_TRUE(genie::field_to_value(v).contains("$bison"));
    EXPECT_EQ(bytes_of(round_trip(v)), bytes_of(v));
  }
}

TEST_F(PrefabCodecTest, NumberKeepsPrototypeNumericType) {
  field float_proto{float{0.0f}};
  EXPECT_TRUE(genie::value_to_field(genie::json(3), &float_proto).is<float>());
  field int_proto{int32_t{0}};
  EXPECT_TRUE(
      genie::value_to_field(genie::json(3.0), &int_proto).is<int32_t>());
}

TEST_F(PrefabCodecTest, UnregisteredKeyRoundTripsAsHex) {
  const bison::key_t k{static_cast<hash_t>(0x8abcdef1U)};
  EXPECT_EQ(genie::codec_key_name(k), "#8abcdef1");
  EXPECT_EQ(genie::codec_parse_key("#8abcdef1").id, k.id);
}

TEST_F(PrefabCodecTest, Base64RoundTripsAllLengths) {
  for (size_t n = 0; n < 8; ++n) {
    bison::buffer b;
    for (size_t i = 0; i < n; ++i)
      b.push_back(static_cast<uint8_t>(i * 37 + 1));
    EXPECT_EQ(genie::base64_decode(genie::base64_encode(b)), b);
  }
  EXPECT_EQ(genie::base64_encode({'M', 'a', 'n'}), "TWFu");
  EXPECT_THROW(genie::base64_decode("abc"), std::runtime_error);
}

// ── prefab_codec ─────────────────────────────────────────────────────────────

TEST_F(PrefabCodecTest, SubtreeRoundTripsWithoutIds) {
  auto root = make_enemy();
  const std::string text = genie::to_prefab_text(*root);
  auto back = genie::from_prefab_text(text);
  ASSERT_TRUE(back);

  EXPECT_EQ(back->get_as<std::string>("name"_key), "Enemy");
  EXPECT_EQ(back->get_as<std::string>("tags"_key), "enemy");
  EXPECT_EQ(back->get_as<bison::key_t>("prefab_node"_key).id, 0x80001234U);
  EXPECT_EQ(back->id().id, 0U) << "ids are never written";
  auto* pose = back->find_component("PoseComponent"_key);
  ASSERT_NE(pose, nullptr);
  EXPECT_NE(dynamic_cast<genie::pose_component*>(pose), nullptr)
      << "concrete component type";
  EXPECT_EQ(
      pose->get_as<std::vector<float>>("position"_key),
      (std::vector<float>{1.5f, -2.0f}));
  EXPECT_FLOAT_EQ(pose->get_as<float>("rotation"_key), 0.25f);

  auto* children = back->findField<dynamic_ptr>("children"_key);
  ASSERT_TRUE(children && *children);
  auto* weapon = (*children)->findField<dynamic_ptr>("Weapon"_key);
  ASSERT_TRUE(weapon && *weapon);
  auto& w = static_cast<genie::object&>(**weapon);
  EXPECT_EQ(w.get_as<int32_t>("sibling_order"_key), 3);
  EXPECT_EQ(
      w.find_component("PoseComponent"_key)
          ->get_as<std::vector<float>>("scale"_key),
      (std::vector<float>{2.0f, 2.0f}));
  auto parent_ud =
      std::dynamic_pointer_cast<genie::object_parent>(w.getUserdata());
  ASSERT_TRUE(parent_ud);
  EXPECT_EQ(parent_ud->parent, back.get()) << "parents are linked";
}

TEST_F(PrefabCodecTest, OutputIsDeterministic) {
  auto root = make_enemy();
  const std::string a = genie::to_prefab_text(*root);
  auto back = genie::from_prefab_text(a);
  EXPECT_EQ(genie::to_prefab_text(*back), a)
      << "re-serializing a loaded prefab is byte-identical";
  EXPECT_NE(a.find("\"node\""), std::string::npos);
  EXPECT_EQ(a.find("\"id\""), std::string::npos);
}

TEST_F(
    PrefabCodecTest,
    UnknownComponentIsSkippedAndUnknownObjectClassFallsBack) {
  const std::string text =
      R"({"genie_prefab": 1, "root": {"class": "NoSuchObjectClass",
      "fields": {"name": "X"},
      "components": [{"class": "NoSuchComponent", "fields": {}},
                     {"class": "PoseComponent", "fields": {"rotation": 1.0}}],
      "children": []}})";
  auto root = genie::from_prefab_text(text);
  ASSERT_TRUE(root);
  EXPECT_EQ(root->get_as<std::string>("name"_key), "X");
  EXPECT_NE(root->find_component("PoseComponent"_key), nullptr);
  EXPECT_EQ(root->find_component("NoSuchComponent"_key), nullptr);
}

TEST_F(PrefabCodecTest, MalformedDocumentsThrow) {
  EXPECT_THROW(genie::from_prefab_text("{not json"), std::runtime_error);
  EXPECT_THROW(genie::from_prefab_text(R"({"root": {}})"), std::runtime_error);
  EXPECT_THROW(
      genie::from_prefab_text(R"({"genie_prefab": 99, "root": {}})"),
      std::runtime_error);
}

// ── Baked prefabs (spec/40_binary_baked_assets) ──────────────────────────────

TEST_F(PrefabCodecTest, BakedPrefabInstantiatesLikeItsJsonSource) {
  auto root = make_enemy();
  (*root)["blob"_key] = std::vector<uint8_t>{1, 2, 3};  // a $bison value
  (*root)["hp"_key] = int32_t{7};
  (*root)["alive"_key] = true;
  const std::string text = genie::to_prefab_text(*root);
  const auto bytes = genie::baked::encode_prefab(genie::baked::prefab_document_from_text(text));
  const auto doc = genie::baked::decode_prefab(bytes.data(), bytes.size());
  EXPECT_EQ(genie::baked::document_text(doc), text) << "the baked document is the source document";
  auto from_json = genie::from_prefab_text(text);
  auto from_baked = genie::from_prefab_json(doc);
  EXPECT_EQ(genie::to_prefab_text(*from_baked), genie::to_prefab_text(*from_json));
  EXPECT_EQ(from_baked->get_as<std::vector<uint8_t>>("blob"_key), (std::vector<uint8_t>{1, 2, 3}));
  EXPECT_EQ(genie::baked::encode_prefab(doc), bytes) << "deterministic";
}

TEST_F(PrefabCodecTest, BakingRejectsInvalidDocumentsNamingTheNode) {
  auto rejects = [](const std::string& text, const std::string& what) {
    try {
      genie::baked::prefab_document_from_text(text);
    } catch (const std::runtime_error& e) {
      EXPECT_NE(std::string{e.what()}.find(what), std::string::npos) << e.what();
      return true;
    }
    return false;
  };
  EXPECT_TRUE(rejects("{not json", "malformed JSON"));
  EXPECT_TRUE(rejects(R"({"root": {}})", "not a prefab"));
  EXPECT_TRUE(rejects(R"({"genie_prefab": 2, "root": {}})", "version"));
  EXPECT_TRUE(rejects(R"({"genie_prefab": 1, "root": {"children": [{"fields": {"x": null}}]}})",
      "root child 0 field \"x\""));
  EXPECT_TRUE(rejects(R"({"genie_prefab": 1, "root": {"components": [{"fields": {"y": [1, "a"]}}]}})",
      "root component 0"));
  EXPECT_TRUE(rejects(R"({"genie_prefab": 1, "root": {"fields": {"big": 4294967296}}})", "32-bit"));
}

// ── PrefabInstanceComponent records ──────────────────────────────────────────

TEST_F(PrefabCodecTest, OverrideRecordsFormatParseAndDeduplicate) {
  auto comp = dynamic::instantiate<genie::prefab_instance_component>(
      "genie"_key, "PrefabInstanceComponent"_key);
  genie::override_record r;
  r.path = {
      bison::key_t{static_cast<hash_t>(0x80000001U)},
      bison::key_t{static_cast<hash_t>(0x80000002U)}};
  r.component = "PoseComponent"_key;
  r.field = "position"_key;
  EXPECT_TRUE(comp->add_record(genie::override_kind::field, r));
  EXPECT_FALSE(comp->add_record(genie::override_kind::field, r))
      << "no duplicates";
  EXPECT_EQ(
      comp->get_as<std::string>("overrides"_key),
      "#80000001/#80000002 PoseComponent position\n");

  genie::override_record root_name;
  root_name.field = "name"_key;
  comp->add_record(genie::override_kind::field, root_name);
  auto all = comp->records(genie::override_kind::field);
  ASSERT_EQ(all.size(), 2U);
  EXPECT_TRUE(comp->has_record(genie::override_kind::field, root_name));
  EXPECT_TRUE(comp->remove_record(genie::override_kind::field, r));
  EXPECT_FALSE(comp->has_record(genie::override_kind::field, r));

  genie::override_record added;
  added.component = "TriggerComponent"_key;
  comp->add_record(genie::override_kind::added_component, added);
  EXPECT_EQ(
      comp->get_as<std::string>("added_components"_key),
      ". TriggerComponent\n");
  EXPECT_TRUE(comp->has_record(genie::override_kind::added_component, added));
}
