// MIT License © 2026 Binary Dice Games
//
// Post-processing data model and planner tests (spec/34_post_processing
// steps 2-4): post_effect_asset manifest loading and presets, the camera's
// effect slots, and plan_post_chain(). No GPU needed.
#include "tests/bake_fixture.hpp"

#include <gtest/gtest.h>

#include "src/assets/post_effect_asset.hpp"
#include "src/render/post_chain.hpp"
#include "src/scene/camera_component.hpp"
#include "src/server/genie_registry.hpp"

#include <filesystem>
#include <cstring>
#include <fstream>

using namespace bdg::bison;
namespace genie = bdg::genie;
namespace post = bdg::genie::post;

namespace {

// ── Fixtures ────────────────────────────────────────────────────────────────

std::shared_ptr<post::effect_definition> make_effect(post::effect_stage stage, int passes = 1) {
  auto def = std::make_shared<post::effect_definition>();
  def->display_name = "fx";
  def->stage = stage;
  def->params = {post::param_def{"strength", 1, {0.5f, 0, 0, 0}}, post::param_def{"tint", 3, {1, 1, 1, 0}}};
  def->textures = {post::texture_def{"lut", "textures/lut.png", genie::texture_filter::Nearest,
      genie::texture_wrap::Repeat}};
  for (int i = 0; i < passes; ++i) {
    post::pass_def pass;
    pass.name = "p" + std::to_string(i);
    pass.inputs = {"source"};
    pass.fragment_glsl = "x";
    def->passes.push_back(pass);
  }
  return def;
}

post::resolved_slot slot(std::shared_ptr<const post::effect_definition> def, const std::string& name = "fx") {
  post::resolved_slot s;
  s.state.effect = name;
  s.definition = std::move(def);
  return s;
}

post::plan_settings settings(int w = 320, int h = 180) {
  post::plan_settings s;
  s.scene_width = w;
  s.scene_height = h;
  s.viewport_width = w * 2;
  s.viewport_height = h * 2;
  return s;
}

float param_float(const post::planned_pass& pass, size_t offset_in_params) {
  float v = 0.0f;
  std::memcpy(&v, pass.param_bytes.data() + offset_in_params, sizeof(v));
  return v;
}

} // namespace

// ── Planner ─────────────────────────────────────────────────────────────────

TEST(PostChainPlanTest, NoSlotsNoHdrNoInternalResolutionDoesNotRun) {
  post::post_plan plan = post::plan_post_chain({}, settings());
  EXPECT_FALSE(plan.runs);
  EXPECT_TRUE(plan.passes.empty());
}

TEST(PostChainPlanTest, HdrOrInternalResolutionOrForcedResolveRunsAResolveOnlyChain) {
  post::plan_settings s = settings();
  s.hdr_requested = true;
  post::post_plan plan = post::plan_post_chain({}, s);
  ASSERT_TRUE(plan.runs);
  ASSERT_EQ(plan.passes.size(), 1u);
  EXPECT_EQ(plan.resolve_index, 0u);
  EXPECT_EQ(plan.scene_format, genie::gpu_target_format::RGBA16F);

  s = settings();
  s.internal_resolution = true;
  EXPECT_TRUE(post::plan_post_chain({}, s).runs);
  s = settings();
  s.force_resolve = true;
  EXPECT_TRUE(post::plan_post_chain({}, s).runs);
}

TEST(PostChainPlanTest, SceneSlotsRunBeforeTheResolveAndFinalAfterInSlotOrder) {
  auto scene_fx = make_effect(post::effect_stage::Scene);
  auto final_fx = make_effect(post::effect_stage::Final);
  // Camera order: Final A, Scene B, Final C, Scene D.
  std::vector<post::resolved_slot> slots{slot(final_fx, "A"), slot(scene_fx, "B"), slot(final_fx, "C"),
      slot(scene_fx, "D")};
  post::post_plan plan = post::plan_post_chain(slots, settings());
  ASSERT_EQ(plan.passes.size(), 5u);
  EXPECT_EQ(plan.passes[0].slot_index, 1);
  EXPECT_EQ(plan.passes[1].slot_index, 3);
  EXPECT_EQ(plan.resolve_index, 2u);
  EXPECT_EQ(plan.passes[2].slot_index, -1);
  EXPECT_EQ(plan.passes[3].slot_index, 0);
  EXPECT_EQ(plan.passes[4].slot_index, 2);
  // Chain slots are positions in run order (stable feedback/target ids).
  EXPECT_EQ(plan.passes[3].chain_slot, 2);
}

TEST(PostChainPlanTest, DisabledAndUnloadedSlotsAreSkipped) {
  auto fx = make_effect(post::effect_stage::Final);
  std::vector<post::resolved_slot> slots{slot(fx), slot(nullptr, "missing"), slot(fx)};
  slots[2].state.enabled = false;
  post::post_plan plan = post::plan_post_chain(slots, settings());
  ASSERT_EQ(plan.passes.size(), 2u); // resolve + slot 0
  EXPECT_EQ(plan.passes[1].slot_index, 0);
  ASSERT_EQ(plan.warnings.size(), 1u);
  EXPECT_NE(plan.warnings[0].find("missing"), std::string::npos);
}

TEST(PostChainPlanTest, SlotLimitIsEnforced) {
  auto fx = make_effect(post::effect_stage::Final);
  std::vector<post::resolved_slot> slots(post::kMaxSlots + 2, slot(fx));
  post::post_plan plan = post::plan_post_chain(slots, settings());
  EXPECT_EQ(plan.passes.size(), static_cast<size_t>(post::kMaxSlots) + 1);
  EXPECT_EQ(plan.warnings.size(), 2u);
}

TEST(PostChainPlanTest, PassSizesFollowScaleAndViewport) {
  auto fx = make_effect(post::effect_stage::Scene, 3);
  fx->passes[0].scale = 0.5f;
  fx->passes[1].scale = 0.25f;
  fx->passes[1].inputs = {"pass:p0"};
  fx->passes[2].viewport_scale = true;
  auto after = make_effect(post::effect_stage::Scene);
  post::post_plan plan = post::plan_post_chain({slot(fx), slot(after)}, settings(320, 180));
  ASSERT_EQ(plan.passes.size(), 5u);
  EXPECT_EQ(plan.passes[0].width, 160);
  EXPECT_EQ(plan.passes[0].height, 90);
  EXPECT_EQ(plan.passes[1].width, 80); // relative to the effect's input, not the previous pass
  EXPECT_EQ(plan.passes[1].inputs[0].kind, post::input_kind::pass);
  EXPECT_EQ(plan.passes[1].inputs[0].index, 0);
  EXPECT_EQ(plan.passes[2].width, 640);
  EXPECT_TRUE(plan.passes[2].last_in_slot);
  EXPECT_FALSE(plan.passes[0].last_in_slot);
  // The next slot's input is the previous slot's output size.
  EXPECT_EQ(plan.passes[3].width, 640);
  EXPECT_EQ(plan.passes[4].slot_index, -1); // resolve
  EXPECT_EQ(plan.passes[4].width, 640);
}

TEST(PostChainPlanTest, FormatsFollowStageAndHdrSupport) {
  auto scene_fx = make_effect(post::effect_stage::Scene);
  auto final_fx = make_effect(post::effect_stage::Final);
  post::plan_settings s = settings();
  s.hdr_requested = true;
  post::post_plan plan = post::plan_post_chain({slot(scene_fx), slot(final_fx)}, s);
  EXPECT_TRUE(plan.hdr);
  EXPECT_EQ(plan.passes[0].format, genie::gpu_target_format::RGBA16F);
  EXPECT_EQ(plan.passes[1].format, genie::gpu_target_format::RGBA8); // resolve
  EXPECT_EQ(plan.passes[2].format, genie::gpu_target_format::RGBA8);

  s.hdr_supported = false;
  plan = post::plan_post_chain({slot(scene_fx)}, s);
  EXPECT_FALSE(plan.hdr);
  EXPECT_TRUE(plan.hdr_fallback);
  EXPECT_EQ(plan.passes[0].format, genie::gpu_target_format::RGBA8);
}

TEST(PostChainPlanTest, RequiredInputsAreCollected) {
  auto fx = make_effect(post::effect_stage::Scene);
  fx->passes[0].inputs = {"light", "depth", "mask", "history2", "source"};
  fx->feedback = true;
  post::post_plan plan = post::plan_post_chain({slot(fx)}, settings());
  EXPECT_TRUE(plan.needs_light);
  EXPECT_TRUE(plan.needs_aux);
  EXPECT_TRUE(plan.needs_mask);
  EXPECT_FALSE(plan.needs_motion); // depth only: no velocity tracking
  EXPECT_EQ(plan.history_depth, 3);
  EXPECT_EQ(plan.feedback_slots, std::vector<int>{0});

  fx->passes[0].inputs = {"motion", "source"};
  plan = post::plan_post_chain({slot(fx)}, settings());
  EXPECT_TRUE(plan.needs_motion);
}

TEST(PostChainPlanTest, ParamValuesUseOverridesOfTheRightShape) {
  auto fx = make_effect(post::effect_stage::Final);
  post::resolved_slot s = slot(fx);
  s.state.param_overrides["strength"] = {2.0f};
  s.state.param_overrides["tint"] = {0.5f}; // wrong size: ignored
  s.state.weight = 3.0f;                    // clamped
  post::post_plan plan = post::plan_post_chain({s}, settings());
  const post::planned_pass& pass = plan.passes[1];
  EXPECT_FLOAT_EQ(pass.weight, 1.0f);
  // strength at 0, tint (vec3) at 16.
  EXPECT_FLOAT_EQ(param_float(pass, 0), 2.0f);
  EXPECT_FLOAT_EQ(param_float(pass, 16), 1.0f);
  ASSERT_EQ(plan.warnings.size(), 1u);
  EXPECT_NE(plan.warnings[0].find("tint"), std::string::npos);
}

TEST(PostChainPlanTest, TextureBindingsUseOverridesAndSamplerState) {
  auto fx = make_effect(post::effect_stage::Final);
  fx->passes[0].inputs = {"lut", "source"};
  post::resolved_slot s = slot(fx);
  post::post_plan plan = post::plan_post_chain({s}, settings());
  ASSERT_EQ(plan.passes[1].inputs[0].kind, post::input_kind::texture);
  EXPECT_EQ(plan.passes[1].inputs[0].texture_path, "textures/lut.png");
  EXPECT_EQ(plan.passes[1].inputs[0].sampler.wrap, genie::texture_wrap::Repeat);
  s.state.texture_overrides["lut"] = "textures/other.png";
  plan = post::plan_post_chain({s}, settings());
  EXPECT_EQ(plan.passes[1].inputs[0].texture_path, "textures/other.png");
}

TEST(PostChainPlanTest, PresetsReplaceDefaultsOfMatchingShape) {
  auto fx = make_effect(post::effect_stage::Final);
  post::preset_values preset;
  preset.params["tint"] = {1.0f, 0.7f, 0.2f};
  preset.params["strength"] = {1.0f, 2.0f}; // wrong size
  preset.params["unknown"] = {1.0f};
  preset.textures["lut"] = "textures/amber.png";
  post::effect_definition merged = post::apply_preset(*fx, preset, "Amber", "", "");
  EXPECT_EQ(merged.display_name, "Amber");
  EXPECT_FLOAT_EQ(merged.params[1].default_value[1], 0.7f);
  EXPECT_FLOAT_EQ(merged.params[0].default_value[0], 0.5f);
  EXPECT_EQ(merged.textures[0].default_path, "textures/amber.png");
}

// ── post_effect_asset ───────────────────────────────────────────────────────

namespace {

struct PostEffectAssetTest : public ::testing::Test {
  std::filesystem::path dir;

  void SetUp() override {
    genie::register_engine_classes();
    dir = std::filesystem::temp_directory_path() /
        ("genie_postfx_" + std::string(::testing::UnitTest::GetInstance()->current_test_info()->name()));
    std::filesystem::create_directories(dir);
    std::ofstream(dir / "fx.main.frag.spv", std::ios::binary) << "SPIRV";
    std::ofstream(dir / "fx.main.frag.glsl", std::ios::binary) << "#version 330 core\nvoid main() {}\n";
  }
  void TearDown() override { std::filesystem::remove_all(dir); }

  std::shared_ptr<genie::post_effect_asset> load(const std::string& manifest, bool* ok) {
    std::ofstream(dir / "fx.postfx", std::ios::binary) << bdg::genie::test::baked_postfx(manifest);
    auto fx = dynamic::instantiate<genie::post_effect_asset>("genie"_key, "PostEffectAsset"_key);
    auto lk = fx->write_lock();
    *ok = fx->load_contents(dir / "fx.postfx");
    return fx;
  }
};

const std::string kManifest = R"({
  "prelude_version": 1, "display_name": "Fixture", "category": "Test", "stage": "Scene",
  "history": 2, "feedback": true,
  "params": [{"name": "strength", "component_count": 1, "default_value": [0.5], "min": 0, "max": 2,
              "kind": "Float"},
             {"name": "mode", "component_count": 1, "default_value": [1], "kind": "Enum",
              "options": ["A", "B"]}],
  "textures": [{"name": "lut", "default": "textures/lut.png", "filter": "Nearest", "wrap": "Repeat"}],
  "passes": [{"name": "main", "scale": "viewport", "format": "HDR",
              "inputs": ["lut", "history1", "source"],
              "fragment_spv": "fx.main.frag.spv", "fragment_glsl": "fx.main.frag.glsl"}]
})";

} // namespace

TEST_F(PostEffectAssetTest, LoadsTheDefinitionAndMirrorsFields) {
  bool ok = false;
  auto fx = load(kManifest, &ok);
  ASSERT_TRUE(ok);
  auto def = fx->definition();
  ASSERT_TRUE(def);
  EXPECT_EQ(def->stage, post::effect_stage::Scene);
  EXPECT_EQ(def->history, 2);
  EXPECT_TRUE(def->feedback);
  ASSERT_EQ(def->params.size(), 2u);
  EXPECT_TRUE(def->params[0].has_range);
  EXPECT_FLOAT_EQ(def->params[0].max, 2.0f);
  EXPECT_EQ(def->params[1].options, (std::vector<std::string>{"A", "B"}));
  EXPECT_EQ(def->textures[0].wrap, genie::texture_wrap::Repeat);
  ASSERT_EQ(def->passes.size(), 1u);
  EXPECT_TRUE(def->passes[0].viewport_scale);
  EXPECT_EQ(def->passes[0].format, post::pass_format::HDR);
  EXPECT_EQ(def->passes[0].fragment_spv.size(), 5u);
  EXPECT_FALSE(def->passes[0].fragment_glsl.empty());

  EXPECT_EQ((*fx)["display_name"_key].as<std::string>(), "Fixture");
  EXPECT_EQ((*fx)["stage"_key].as<int32_t>(), 0);
  auto passes = (*fx)["passes"_key].as<dynamic_ptr>();
  ASSERT_TRUE(passes);
  EXPECT_EQ((*passes)[0].as<dynamic_ptr>()->get_as<std::string>("inputs"_key, ""), "lut,history1,source");
  auto params = (*fx)["params"_key].as<dynamic_ptr>();
  EXPECT_EQ((*params)[1].as<dynamic_ptr>()->get_as<std::string>("options"_key, ""), "A|B");
  EXPECT_FALSE(fx->is_preset());
}

TEST_F(PostEffectAssetTest, RejectsStaleOrInvalidManifests) {
  auto rejects = [&](const std::string& from, const std::string& to) {
    std::string text = kManifest;
    const size_t at = text.find(from);
    EXPECT_NE(at, std::string::npos) << from;
    text.replace(at, from.size(), to);
    bool ok = true;
    load(text, &ok);
    return !ok;
  };
  EXPECT_TRUE(rejects("\"prelude_version\": 1", "\"prelude_version\": 99"));
  EXPECT_TRUE(rejects("\"lut\", \"history1\"", "\"nope\", \"history1\""));
  EXPECT_TRUE(rejects("\"history1\", \"source\"", "\"history1\""));         // last pass without source
  EXPECT_TRUE(rejects("fx.main.frag.spv", "../outside.spv"));                // sandbox
  EXPECT_TRUE(rejects("fx.main.frag.glsl", "missing.glsl"));
  EXPECT_TRUE(rejects("\"name\": \"strength\"", "\"name\": \"pp_strength\"")); // reserved prefix
  EXPECT_TRUE(rejects("\"stage\": \"Scene\"", "\"stage\": \"Mid\""));
}

TEST_F(PostEffectAssetTest, RejectsFilesThatAreNotCurrentBakedManifests) {
  auto loads = [&](const std::string& bytes) {
    std::ofstream(dir / "fx.postfx", std::ios::binary | std::ios::trunc) << bytes;
    auto fx = dynamic::instantiate<genie::post_effect_asset>("genie"_key, "PostEffectAsset"_key);
    auto lk = fx->write_lock();
    return fx->load_contents(dir / "fx.postfx");
  };
  const std::string baked = bdg::genie::test::baked_postfx(kManifest);
  EXPECT_TRUE(loads(baked));
  EXPECT_FALSE(loads(kManifest));                        // the old JSON manifest
  EXPECT_FALSE(loads(baked.substr(0, baked.size() - 4))); // truncated
  std::string stale = baked;
  stale[4] = static_cast<char>(stale[4] + 1); // container version
  EXPECT_FALSE(loads(stale));
  std::string foreign = baked;
  foreign[1] = 'X'; // magic
  EXPECT_FALSE(loads(foreign));
}

TEST_F(PostEffectAssetTest, LoadsAPreset) {
  bool ok = false;
  auto fx = load(R"({"prelude_version": 1, "base": "postfx/crt.postfx", "display_name": "Amber",
      "param_values": {"strength": [1.5]}, "texture_values": {"lut": "textures/amber.png"}})",
      &ok);
  ASSERT_TRUE(ok);
  EXPECT_TRUE(fx->is_preset());
  EXPECT_EQ(fx->base_path(), "postfx/crt.postfx");
  EXPECT_FALSE(fx->definition());
  EXPECT_EQ((*fx)["base"_key].as<std::string>(), "postfx/crt.postfx");
}

// ── camera_component slots ──────────────────────────────────────────────────

namespace {

std::shared_ptr<genie::camera_component> make_camera() {
  genie::register_engine_classes();
  return dynamic::instantiate<genie::camera_component>("genie"_key, "CameraComponent"_key);
}

} // namespace

TEST(CameraEffectSlotsTest, AddInsertMoveRemove) {
  auto cam = make_camera();
  EXPECT_EQ(cam->effect_count(), 0);
  EXPECT_EQ(cam->add_effect("a"), 0);
  EXPECT_EQ(cam->add_effect("b"), 1);
  EXPECT_EQ(cam->insert_effect(0, "c"), 0);   // c a b
  EXPECT_EQ(cam->insert_effect(99, "d"), 3);  // clamped: c a b d
  EXPECT_EQ(cam->find_effect("b"), 2);
  EXPECT_EQ(cam->find_effect("z"), -1);
  cam->move_effect(0, 3); // a b d c
  EXPECT_EQ(cam->effect_state(0, nullptr).effect, "a");
  EXPECT_EQ(cam->effect_state(3, nullptr).effect, "c");
  cam->move_effect(3, 1); // a c b d
  EXPECT_EQ(cam->effect_state(1, nullptr).effect, "c");
  cam->remove_effect(0); // c b d
  EXPECT_EQ(cam->effect_count(), 3);
  EXPECT_EQ(cam->effect_state(0, nullptr).effect, "c");
  cam->remove_effect(7); // no-op
  cam->move_effect(0, 9); // no-op
  EXPECT_EQ(cam->effect_count(), 3);
}

TEST(CameraEffectSlotsTest, FlagsWeightAndOverrides) {
  auto cam = make_camera();
  cam->add_effect("fx");
  cam->set_effect_enabled(0, false);
  cam->set_effect_weight(0, 2.0f);
  cam->set_effect_param(0, "strength", {0.25f});
  cam->set_effect_param(0, "tint", {1, 0, 0});
  cam->set_effect_texture(0, "lut", "textures/x.png");

  auto def = make_effect(post::effect_stage::Final);
  post::slot_state state = cam->effect_state(0, def.get());
  EXPECT_FALSE(state.enabled);
  EXPECT_FLOAT_EQ(state.weight, 1.0f);
  EXPECT_EQ(state.param_overrides["strength"], std::vector<float>{0.25f});
  EXPECT_EQ(state.param_overrides["tint"].size(), 3u);
  EXPECT_EQ(state.texture_overrides["lut"], "textures/x.png");

  cam->clear_effect_param(0, "strength");
  cam->clear_effect_texture(0, "lut");
  state = cam->effect_state(0, def.get());
  EXPECT_EQ(state.param_overrides.count("strength"), 0u);
  EXPECT_EQ(state.param_overrides.count("tint"), 1u);
  EXPECT_TRUE(state.texture_overrides.empty());
}

TEST(CameraEffectSlotsTest, MethodsAreReachableAsBisonMethods) {
  auto cam = make_camera();
  dynamic args;
  args["path"_key] = std::string{"fx"};
  dynamic result = cam->call("add_effect"_key, args);
  EXPECT_EQ(result.get_as<int32_t>("index"_key, -1), 0);
  dynamic param;
  param["index"_key] = int32_t{0};
  param["name"_key] = std::string{"strength"};
  param["value"_key] = 0.75f;
  cam->call("set_effect_param"_key, param);
  auto def = make_effect(post::effect_stage::Final);
  EXPECT_EQ(cam->effect_state(0, def.get()).param_overrides["strength"], std::vector<float>{0.75f});
  EXPECT_EQ(cam->call("effect_count"_key, dynamic{}).get_as<int32_t>("count"_key, 0), 1);

  const uint64_t before = cam->history_generation();
  cam->call("reset_history"_key, dynamic{});
  EXPECT_EQ(cam->history_generation(), before + 1);
}

TEST(CameraEffectSlotsTest, CloneKeepsSlots) {
  auto cam = make_camera();
  cam->add_effect("fx");
  cam->set_effect_param(0, "strength", {2.0f});
  auto copy = std::dynamic_pointer_cast<genie::camera_component>(cam->clone_ptr());
  ASSERT_TRUE(copy);
  auto def = make_effect(post::effect_stage::Final);
  EXPECT_EQ(copy->effect_state(0, def.get()).param_overrides["strength"], std::vector<float>{2.0f});
  // Independent copies.
  copy->set_effect_weight(0, 0.5f);
  EXPECT_FLOAT_EQ(cam->effect_state(0, nullptr).weight, 1.0f);
}

TEST(CameraEffectSlotsTest, SettingsDefaults) {
  auto cam = make_camera();
  EXPECT_FALSE(cam->hdr());
  EXPECT_EQ(cam->tone_mapper(), post::tonemapper::None);
  EXPECT_FLOAT_EQ(cam->internal_resolution().x, 0.0f);
  EXPECT_TRUE(cam->upscale_nearest());
  EXPECT_FLOAT_EQ(cam->distance_range().y, 4.0f);
}

// ── Effect regions and the sight input (spec/52_visibility 3.7, 3.8) ────────

TEST(PostChainPlanTest, ARegionAddsOneBlendPassAndNeedsSight) {
  auto fx = make_effect(post::effect_stage::Final, 2);
  const auto plain = post::plan_post_chain({slot(fx)}, settings());
  EXPECT_FALSE(plain.needs_sight);

  auto hidden = slot(fx);
  hidden.state.region = post::effect_region::Hidden;
  const auto plan = post::plan_post_chain({hidden}, settings());
  EXPECT_TRUE(plan.needs_sight);
  ASSERT_EQ(plan.passes.size(), plain.passes.size() + 1);
  const post::planned_pass& blend = plan.passes.back();
  EXPECT_EQ(blend.region, post::effect_region::Hidden);
  EXPECT_EQ(blend.definition, nullptr);
  EXPECT_EQ(blend.width, plan.passes[plan.passes.size() - 2].width);
}

TEST(PostChainPlanTest, TheSightInputNeedsSight) {
  auto fx = make_effect(post::effect_stage::Scene);
  fx->passes[0].inputs = {"source", "sight"};
  const auto plan = post::plan_post_chain({slot(fx)}, settings());
  EXPECT_TRUE(plan.needs_sight);
  EXPECT_EQ(plan.passes[0].inputs[1].kind, post::input_kind::sight);
}

TEST(CameraEffectRegionTest, IsStoredInTheSlotAndMaskDefaultsToOne) {
  genie::register_engine_classes();
  auto cam = dynamic::instantiate<genie::camera_component>("genie"_key, "CameraComponent"_key);
  EXPECT_EQ(cam->sight_mask(), 1u);
  const int32_t i = cam->add_effect("postfx/x.postfx");
  EXPECT_EQ(cam->effect_state(i, nullptr).region, post::effect_region::All);
  dynamic p;
  p["index"_key] = i;
  p["region"_key] = std::string{"Unexplored"};
  cam->call("set_effect_region"_key, p);
  EXPECT_EQ(cam->effect_state(i, nullptr).region, post::effect_region::Unexplored);
}
