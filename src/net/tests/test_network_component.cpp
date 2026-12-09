// MIT License © 2026 Binary Dice Games
// NetworkComponent, net attributes and replicated-field resolution
// (spec/39_networking/PLAN.md step 1).
#include "src/net/net_attributes.hpp"
#include "src/net/net_config.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/network_component.hpp"
#include "src/scene/object.hpp"
#include "src/scene/pose_component.hpp"
#include "src/scene/scene.hpp"
#include "src/server/genie_registry.hpp"

#include "context/context.hpp"
#include "src/rmi/shared/ids.hpp"

#include <gtest/gtest.h>

#include <algorithm>

using namespace bdg::bison;
namespace genie = bdg::genie;
namespace wish = bdg::wish;

namespace {

bool has_field(const std::vector<genie::replicated_field_ref>& refs, const char* comp, const char* fld,
    bool* interpolated = nullptr) {
  const bdg::bison::key_t ck = comp ? bdg::bison::key_t{comp} : bdg::bison::key_t{0U};
  for (const auto& r : refs) {
    if (r.component == ck && r.field == bdg::bison::key_t{fld}) {
      if (interpolated)
        *interpolated = r.interpolated;
      return true;
    }
  }
  return false;
}

template <typename T>
std::shared_ptr<T> attach(genie::object& obj, const char* klass) {
  auto comp = dynamic::instantiate<T>("genie"_key, bdg::bison::key_t{klass});
  obj.set_component(bdg::bison::key_t{klass}, dynamic_ptr{std::static_pointer_cast<dynamic>(comp)});
  return comp;
}

class NetworkComponentTest : public ::testing::Test {
 protected:
  void SetUp() override {
    genie::register_engine_classes();
    sync_ = std::make_shared<wish::sync_context>(
        std::in_place, std::make_unique<wish::context>(bdg::bison::rmi::shared::generate_id()));
    res_ = wish::context_wlock{*sync_}->resource_dir;
  }
  wish::sync_context_ptr sync_;
  std::filesystem::path res_;
};

} // namespace

// ── Registration ────────────────────────────────────────────────────────────

TEST_F(NetworkComponentTest, RegistersWithDesignDefaults) {
  auto nc = dynamic::instantiate<genie::network_component>("genie"_key, "NetworkComponent"_key);
  ASSERT_NE(nc, nullptr);
  EXPECT_EQ(nc->get_as<bdg::bison::key_t>("authority"_key).id, "Server"_key.id);
  EXPECT_FALSE(nc->owner_authority());
  EXPECT_EQ(nc->owner(), 0);
  EXPECT_FALSE(nc->id().valid());
  EXPECT_EQ(nc->get_as<std::string>("include"_key), "");
  EXPECT_EQ(nc->get_as<std::string>("exclude"_key), "");
  EXPECT_TRUE(nc->interpolate());
  EXPECT_FALSE(nc->transfer_to_host_on_leave());
}

TEST_F(NetworkComponentTest, OfflineComponentIsAuthorityAndOwner) {
  auto obj = genie::object::create("A");
  auto nc = attach<genie::network_component>(*obj, "NetworkComponent");
  dynamic params;
  EXPECT_TRUE(nc->call("is_authority"_key, params).get_as<bool>("value"_key, false));
  EXPECT_TRUE(nc->call("is_owner"_key, params).get_as<bool>("value"_key, false));
}

TEST_F(NetworkComponentTest, RoundTripsThroughSceneSaveLoad) {
  auto sc = dynamic::instantiate<genie::scene>("genie"_key, "Scene"_key);
  auto lyr = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
  auto obj = genie::object::create("Player");
  auto nc = attach<genie::network_component>(*obj, "NetworkComponent");
  (*nc)["authority"_key] = "Owner"_key;
  (*nc)["include"_key] = std::string{"LightComponent"};
  (*nc)["on_owner_leave"_key] = "TransferToHost"_key;
  (*nc)["interpolate"_key] = false;
  nc->set_owner(3);
  nc->set_id({2, 7});
  lyr->add_object("Player"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});
  sc->add_layer("L"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(lyr)});
  sc->save("net.scene", res_);

  auto loaded = genie::scene::load("net.scene", res_);
  ASSERT_NE(loaded, nullptr);
  genie::object* back = loaded->find_object(obj->id());
  ASSERT_NE(back, nullptr);
  auto* lnc = dynamic_cast<genie::network_component*>(back->find_component("NetworkComponent"_key));
  ASSERT_NE(lnc, nullptr);
  EXPECT_TRUE(lnc->owner_authority());
  EXPECT_EQ(lnc->owner(), 3);
  EXPECT_EQ(lnc->id(), (genie::net_id{2, 7}));
  EXPECT_FALSE(lnc->interpolate());
  EXPECT_TRUE(lnc->transfer_to_host_on_leave());
  ASSERT_EQ(lnc->include_classes().size(), 1u);
  EXPECT_EQ(lnc->include_classes()[0], "LightComponent");
}

// ── replicated_fields() ─────────────────────────────────────────────────────

TEST_F(NetworkComponentTest, NonNetworkedObjectHasNoReplicatedFields) {
  auto obj = genie::object::create("A");
  attach<genie::pose_component>(*obj, "PoseComponent");
  EXPECT_TRUE(genie::replicated_fields(*obj).empty());
}

TEST_F(NetworkComponentTest, DefaultSetPerClass) {
  auto obj = genie::object::create("A");
  attach<genie::network_component>(*obj, "NetworkComponent");
  attach<genie::pose_component>(*obj, "PoseComponent");
  attach<genie::component>(*obj, "RigidbodyComponent");
  attach<genie::component>(*obj, "AnimatedMeshComponent");
  attach<genie::component>(*obj, "MeshComponent");
  attach<genie::component>(*obj, "MaterialComponent");
  attach<genie::component>(*obj, "TextComponent");
  attach<genie::component>(*obj, "LightComponent");
  const auto refs = genie::replicated_fields(*obj);

  EXPECT_TRUE(has_field(refs, nullptr, "name"));
  EXPECT_TRUE(has_field(refs, nullptr, "visible"));
  EXPECT_FALSE(has_field(refs, nullptr, "id"));
  bool interp = false;
  EXPECT_TRUE(has_field(refs, "PoseComponent", "position", &interp));
  EXPECT_TRUE(interp);
  EXPECT_TRUE(has_field(refs, "PoseComponent", "rotation", &interp));
  EXPECT_TRUE(interp);
  EXPECT_TRUE(has_field(refs, "PoseComponent", "scale", &interp));
  EXPECT_TRUE(interp);
  EXPECT_TRUE(has_field(refs, "PoseComponent", "depth", &interp));
  EXPECT_FALSE(interp);
  EXPECT_TRUE(has_field(refs, "PoseComponent", "sort_order"));
  EXPECT_FALSE(has_field(refs, "PoseComponent", "sort_offset"));
  EXPECT_TRUE(has_field(refs, "RigidbodyComponent", "velocity"));
  EXPECT_FALSE(has_field(refs, "RigidbodyComponent", "mass"));
  for (const char* f : {"animation", "playing", "loop", "frame_rate"})
    EXPECT_TRUE(has_field(refs, "AnimatedMeshComponent", f)) << f;
  EXPECT_FALSE(has_field(refs, "AnimatedMeshComponent", "color"));
  // The sprite's surface (spec/42_sprite_surface): image and tint.
  for (const char* f : {"image", "color"})
    EXPECT_TRUE(has_field(refs, "MeshComponent", f)) << f;
  EXPECT_TRUE(has_field(refs, "MaterialComponent", "material_name"));
  EXPECT_TRUE(has_field(refs, "TextComponent", "text"));
  EXPECT_TRUE(has_field(refs, "TextComponent", "color"));
  // No default: not replicated unless included.
  EXPECT_FALSE(std::any_of(refs.begin(), refs.end(),
      [](const auto& r) { return r.component == "LightComponent"_key; }));
  // The NetworkComponent itself is never replicated as fields.
  EXPECT_FALSE(std::any_of(refs.begin(), refs.end(),
      [](const auto& r) { return r.component == "NetworkComponent"_key; }));
}

TEST_F(NetworkComponentTest, IncludeAddsEverySerializedFieldOfAClassWithoutDefaults) {
  auto obj = genie::object::create("A");
  auto nc = attach<genie::network_component>(*obj, "NetworkComponent");
  attach<genie::component>(*obj, "LightComponent");
  (*nc)["include"_key] = std::string{" LightComponent "};
  const auto refs = genie::replicated_fields(*obj);
  EXPECT_TRUE(has_field(refs, "LightComponent", "color"));
  EXPECT_TRUE(has_field(refs, "LightComponent", "intensity"));
}

TEST_F(NetworkComponentTest, ExcludeDropsAClass) {
  auto obj = genie::object::create("A");
  auto nc = attach<genie::network_component>(*obj, "NetworkComponent");
  attach<genie::pose_component>(*obj, "PoseComponent");
  attach<genie::component>(*obj, "TextComponent");
  (*nc)["exclude"_key] = std::string{"TextComponent,PoseComponent"};
  const auto refs = genie::replicated_fields(*obj);
  EXPECT_FALSE(has_field(refs, "PoseComponent", "position"));
  EXPECT_FALSE(has_field(refs, "TextComponent", "text"));
  EXPECT_TRUE(has_field(refs, nullptr, "name"));
}

TEST_F(NetworkComponentTest, InterpolatedOnANonFloatFieldIsRejected) {
  auto proto = dynamic_ptr{"NetTestBadInterpolated"_rkey, {}};
  proto->addField("count"_rkey, field{int32_t{0}, attr<genie::Interpolated>()});
  dynamic::addClass("net_test_bad"_key, std::move(proto), "Component"_key);
  EXPECT_THROW(genie::check_net_attributes("net_test_bad"_key), std::invalid_argument);
  // The engine's own classes pass.
  EXPECT_NO_THROW(genie::check_net_attributes("genie"_key));
}

TEST_F(NetworkComponentTest, ConfigDefaults) {
  const auto s = genie::net_settings::from_config();
  EXPECT_FLOAT_EQ(s.tick_rate, 30.0f);
  EXPECT_FLOAT_EQ(s.interp_delay_ms, 100.0f);
  EXPECT_FLOAT_EQ(s.max_extrapolation_ms, 0.0f);
  EXPECT_FLOAT_EQ(s.snap_distance, 256.0f);
  EXPECT_EQ(s.timeout_ms, 5000);
  EXPECT_EQ(s.max_packets_per_tick, 4);
  EXPECT_EQ(s.max_peers, 16);
  EXPECT_EQ(s.port, 27015);
}
