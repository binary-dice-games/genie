// MIT License © 2026 Binary Dice Games
/// @file test_baked_types.cpp
/// @brief Round trips of the per-type baked encoders that have no engine
///        loader test of their own (spec/40_binary_baked_assets).
#include "src/baked/baked_cursor.hpp"
#include "src/baked/baked_input_map.hpp"
#include "src/baked/baked_file.hpp"
#include "src/baked/baked_postfx.hpp"
#include "src/baked/baked_shader.hpp"

#include <gtest/gtest.h>

namespace baked = bdg::genie::baked;

// ── Post effects ─────────────────────────────────────────────────────────────

TEST(BakedPostfx, EffectRoundTripKeepsEveryField) {
  baked::postfx_data d = baked::postfx_from_json(R"({
    "prelude_version": 3, "display_name": "FX", "description": "d", "category": "Test", "stage": "Scene",
    "history": 2, "feedback": true,
    "params": [{"name": "strength", "component_count": 2, "default_value": [0.5, 1], "min": -1, "max": 2,
                "kind": "Float", "display_name": "Strength", "description": "how much"},
               {"name": "mode", "default_value": 1, "kind": "Enum", "options": ["A", "B"]}],
    "textures": [{"name": "lut", "default": "textures/lut.png", "filter": "Nearest", "wrap": "Repeat"}],
    "passes": [{"name": "half", "scale": 0.5, "format": "HDR", "inputs": ["source"],
                "fragment_spv": "fx.half.frag.spv", "fragment_glsl": "fx.half.frag.glsl"},
               {"name": "main", "scale": "viewport", "inputs": ["pass:half", "lut", "source"],
                "fragment_spv": "fx.main.frag.spv"}]})");
  ASSERT_EQ(d.params.size(), 2u);
  EXPECT_TRUE(d.params[0].has_range);
  EXPECT_EQ(d.params[1].default_value, std::vector<float>{1.0f});  // a scalar is one component
  EXPECT_TRUE(d.passes[1].viewport_scale);
  const auto bytes = baked::encode_postfx(d);
  EXPECT_EQ(baked::decode_postfx(bytes.data(), bytes.size()), d);
}

TEST(BakedPostfx, PresetRoundTrip) {
  baked::postfx_data d = baked::postfx_from_json(R"({"prelude_version": 3, "base": "postfx/crt.postfx",
    "display_name": "Amber", "param_values": {"tint": [1, 0.7, 0.2]}, "texture_values": {"lut": "a.png"}})");
  EXPECT_TRUE(d.is_preset());
  EXPECT_TRUE(d.passes.empty());
  const auto bytes = baked::encode_postfx(d);
  const auto again = baked::decode_postfx(bytes.data(), bytes.size());
  EXPECT_EQ(again, d);
  EXPECT_EQ(again.texture_values.at("lut"), "a.png");
}

TEST(BakedPostfx, RejectsOtherBakedTypesAndJson) {
  const std::string json = R"({"prelude_version": 3, "passes": []})";
  EXPECT_THROW(baked::decode_postfx(reinterpret_cast<const uint8_t*>(json.data()), json.size()), baked::baked_error);
  EXPECT_THROW(baked::postfx_from_json("not json"), std::runtime_error);
  EXPECT_THROW(baked::postfx_from_json("[1, 2]"), std::runtime_error);
}

// ── .shader ──────────────────────────────────────────────────────────────────

TEST(BakedShader, RoundTrip) {
  baked::shader_data d = baked::shader_from_json(R"({"fragment_spv": "s.frag.spv",
    "params": [{"name": "amount", "component_count": 2, "default_value": [0.5, 1], "usage": "Custom"},
               {"name": "clock", "usage": "Time"}],
    "textures": [{"name": "mask"}]})");
  EXPECT_TRUE(d.fragment_glsl.empty());
  EXPECT_EQ(d.prelude_version, 0); // a complete shader of the older form
  auto bytes = baked::encode_shader(d);
  EXPECT_EQ(baked::decode_shader(bytes.data(), bytes.size()), d);

  d.fragment_glsl = "s.frag.glsl";
  d.prelude_version = 7;
  bytes = baked::encode_shader(d);
  EXPECT_EQ(baked::decode_shader(bytes.data(), bytes.size()), d);
}

TEST(BakedInputMap, JsonReadsBackAsTheSameMaps) {
  const auto maps = bdg::genie::baked::input_maps_from_json(
      R"({"action_maps":[{"name":"Player","actions":[{"name":"Move","kind":"axis2d","deadzone":0.2,
          "channels":["move"],"bindings":[
            {"device":"keyboard","control":"w","axis_role":"negative_y","scheme":"left"},
            {"device":"gamepad","control":"left_stick_x","axis_role":"x","scale":0.5}]}]}]})");
  const std::string json = bdg::genie::baked::input_maps_to_json(maps);
  EXPECT_EQ(bdg::genie::baked::input_maps_from_json(json), maps);
  EXPECT_NE(json.find("\"deadzone\": 0.2,"), std::string::npos) << json;
  EXPECT_EQ(maps.at(0).actions.at(0).bindings.at(0).scheme, "left");
  const auto bytes = baked::encode_input_maps(maps);
  EXPECT_EQ(baked::decode_input_maps(bytes.data(), bytes.size()), maps);
}

TEST(BakedInputMap, OnlyTheKeyboardAndMouseHaveSchemes) {
  EXPECT_THROW(baked::input_maps_from_json(R"({"action_maps":[{"name":"P","actions":[{"name":"A","bindings":[
      {"device":"gamepad","control":"button_south","scheme":"left"}]}]}]})"), std::runtime_error);
}

// ── Cursors ──────────────────────────────────────────────────────────────────

namespace {

baked::cursor_data two_frame_cursor() {
  baked::cursor_data d;
  d.width = 2;
  d.height = 1;
  d.hotspot_x = 1;
  d.frame_rate = 10.0f;
  d.frames = {std::string(8, '\1'), std::string("\0\1\2\3\4\5\6\7", 8)};
  return d;
}

} // namespace

TEST(BakedCursor, RoundTrip) {
  const baked::cursor_data d = two_frame_cursor();
  const auto bytes = baked::encode_cursor(d);
  EXPECT_EQ(baked::decode_cursor(bytes.data(), bytes.size()), d);
}

TEST(BakedCursor, RejectsAFrameOfAnotherSize) {
  baked::cursor_data d = two_frame_cursor();
  d.frames[1].pop_back();
  const auto bytes = baked::encode_cursor(d);
  EXPECT_THROW(baked::decode_cursor(bytes.data(), bytes.size()), baked::baked_error);
}

TEST(BakedCursor, FramesFollowTheClock) {
  baked::cursor_data d = two_frame_cursor();
  EXPECT_EQ(d.frame_at(0.0), 0u);
  EXPECT_EQ(d.frame_at(0.15), 1u);
  EXPECT_EQ(d.frame_at(0.25), 0u); // around again
  d.loop = false;
  EXPECT_EQ(d.frame_at(60.0), 1u); // stays on the last one
}
