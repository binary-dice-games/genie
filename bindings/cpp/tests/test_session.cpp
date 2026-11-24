// MIT License © 2026 Binary Dice Games
//
// Tests for the header-only C++ binding to genie's C ABI (genie_cpp).
// A genie_cpp::session starts its own in-process genie::server and connects
// to it as an RMI client, synchronously -- these tests exercise the binding
// end-to-end against only genie_client_dll's C ABI, with no extra fixture.
#include <genie_cpp/genie.hpp>

#include <gtest/gtest.h>

namespace genie = bdg::genie::binding;
using namespace bdg::genie::binding;  // for the "_key" literal operator

// ── key_t: constexpr literal must be bit-identical to the runtime C ABI ────

TEST(GenieCppKeyTest, LiteralMatchesRuntimeGenieKey) {
  for (const char* name : {"scene_manager", "id", "", "a_much_longer_field_name_here"}) {
    genie::hash_t runtime = genie_key(name);
    genie::hash_t compile_time = genie::key_t{name}.id;
    EXPECT_EQ(runtime, compile_time) << "mismatch for \"" << name << "\"";
  }
}

TEST(GenieCppKeyTest, LiteralIsConstexpr) {
  constexpr genie::key_t k = "scene_manager"_key;
  static_assert(k.id != 0, "must hash to something non-zero");
  EXPECT_EQ(k.id, genie_key("scene_manager"));
}

TEST(GenieCppKeyTest, MsbIsAlwaysSet) {
  EXPECT_NE("x"_key.id & 0x80000000u, 0u);
}

// ── value: header-only bison_handle wrapper ─────────────────────────────

TEST(GenieCppValueTest, ScalarFieldsRoundTrip) {
  genie::value v;
  v.set_int("i"_key, 42).set_float("f"_key, 1.5f).set_bool("b"_key, true).set_string("s"_key, "hi");

  EXPECT_EQ(v.get_int("i"_key), 42);
  EXPECT_FLOAT_EQ(*v.get_float("f"_key), 1.5f);
  EXPECT_EQ(v.get_bool("b"_key), true);
  EXPECT_EQ(v.get_string("s"_key), "hi");
}

TEST(GenieCppValueTest, KeyFieldRoundTrips) {
  genie::value v;
  v.set_key("id"_key, "hero"_key);
  EXPECT_EQ(v.get_key("id"_key), "hero"_key);
}

TEST(GenieCppValueTest, FieldRefAssignmentSugar) {
  genie::value v;
  v["text"_key] = std::string{"hello"};
  v["count"_key] = 7;
  EXPECT_EQ(v.get_string("text"_key), "hello");
  EXPECT_EQ(v.get_int("count"_key), 7);
}

TEST(GenieCppValueTest, NestedObjectRoundTrips) {
  genie::value inner;
  inner["x"_key] = 1;
  genie::value outer;
  outer["child"_key] = inner;

  auto child = outer.get_object("child"_key);
  ASSERT_TRUE(child.has_value());
  EXPECT_EQ(child->get_int("x"_key), 1);
}

// ── session: genie_handle lifecycle ─────────────────────────────────────

TEST(GenieCppSessionTest, CreateAndDestroy) {
  genie::session s;
  EXPECT_EQ(s.last_error(), "");
}

TEST(GenieCppSessionTest, MoveConstructionTransfersOwnership) {
  genie::session s1;
  // Declared before mgr so it is destroyed *after* mgr (C++ destroys
  // locals in reverse declaration order): s2 ends up owning the live
  // session handle below, and mgr's proxy must not outlive it.
  genie::session s2;
  genie::object mgr = s1.find_manager("scene_manager");
  s2 = std::move(s1);
  // The manager instance still belongs to the moved-to session; a further
  // operation on it must still succeed.
  genie::value snap = mgr.get();
  EXPECT_TRUE(snap.valid());
}

TEST(GenieCppSessionTest, FindManagerUnknownNameFails) {
  genie::session s;
  EXPECT_THROW(s.find_manager("not_a_real_manager"), genie::error);
}

TEST(GenieCppSessionTest, InstantiateUnregisteredClassFails) {
  genie::session s;
  EXPECT_THROW(s.instantiate("NotARealClass"_key, "genie"_key), genie::error);
}

TEST(GenieCppSessionTest, FindManagerReturnsSameSingletonEachTime) {
  genie::session s;
  genie::object a = s.find_manager("scene_manager");
  genie::object b = s.find_manager("scene_manager");

  genie::value fields;
  fields["__probe"_key] = 1;
  a.set(fields);
  // Both handles are proxies onto the same underlying session-scoped
  // singleton instance, so a field set through one is visible through the
  // other.
  genie::value snap = b.get();
  EXPECT_EQ(snap.get_int("__probe"_key), 1);
}

// ── Scene lifecycle: build, save, reload, walk, mutate ──────────────────

namespace {

// {name_field: name, ref_field: target's object id} -- how an object is
// passed to a method over RMI.
genie::value ref_params(
    genie::key_t name_field,
    genie::key_t name,
    genie::key_t ref_field,
    const genie::object& target) {
  genie::value p;
  p.set_key(name_field, name);
  p.set_key(ref_field, target.id());
  return p;
}

} // namespace

TEST(GenieCppSessionTest, SceneRoundTrip) {
  genie::session s;
  genie::object scene_mgr = s.find_manager("scene_manager");

  genie::value create_params;
  create_params.set_key("name"_key, "Fixture"_key);
  auto scene = s.ref(scene_mgr.call("create"_key, create_params), "scene"_key);
  ASSERT_TRUE(scene.has_value());

  // Built on the server: instantiate, configure, link by object id.
  genie::object layer = s.instantiate("Layer"_key, "genie"_key);
  genie::object hero = s.instantiate("Object"_key, "genie"_key);
  genie::key_t hero_id = "hero"_key;
  genie::value hero_fields;
  hero_fields.set_string("name"_key, "Hero");
  hero_fields.set_key("id"_key, hero_id);
  hero.set(hero_fields);

  layer.call(
      "add_object"_key, ref_params("name"_key, "Hero"_key, "object"_key, hero));
  scene->call(
      "add_layer"_key, ref_params("name"_key, "L"_key, "layer"_key, layer));
  scene->call("reindex_objects"_key);

  s.save_scene("Fixture", "genie_cpp_binding_test_fixture.bin");
  s.unload_scene("Fixture");
  EXPECT_FALSE(s.find_scene("Fixture").has_value());

  genie::object reloaded =
      s.load_scene("genie_cpp_binding_test_fixture.bin", "Fixture2");

  auto found_hero = s.find_object(reloaded, hero_id);
  ASSERT_TRUE(found_hero.has_value());
  EXPECT_EQ(found_hero->get().get_string("name"_key), "Hero");
  EXPECT_EQ(found_hero->get().get_key("id"_key), hero_id);

  // The handle is the live server object: a write through it sticks.
  genie::value rename;
  rename.set_string("name"_key, "Renamed");
  found_hero->set(rename);
  auto again = s.find_object(reloaded, hero_id);
  ASSERT_TRUE(again.has_value());
  EXPECT_EQ(again->get().get_string("name"_key), "Renamed");
}

TEST(GenieCppSessionTest, SaveUnknownSceneNameIsNotFound) {
  genie::session s;
  s.find_manager("scene_manager");  // ensure the session is fully up
  EXPECT_THROW(s.save_scene("NeverLoaded", "irrelevant.bin"), genie::error);
}
