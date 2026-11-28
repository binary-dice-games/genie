// MIT License © 2026 Binary Dice Games
//
// Pure wire-format round-trip tests for web_gbuffer_protocol
// (spec/07_rendering/DESIGN.md's "`web_deferred_renderer`" section) -- no
// networking, no browser, mirrors wish's own tests/test_web_renderer.cpp split
// between wire-format tests and end-to-end/integration ones.
//
// Only built when GENIE_ENABLE_WEB_DEFERRED is ON (src/render/tests/CMakeLists.txt).
#include <gtest/gtest.h>

#include "src/render/web_gbuffer_protocol.hpp"

#include <cstddef>
#include <vector>

namespace genie = bdg::genie;

namespace {

genie::gbuffer_geometry_draw make_geometry_draw() {
  genie::gbuffer_geometry_draw draw;
  draw.target_group_id = 7;
  draw.width = 256;
  draw.height = 128;
  draw.texture_ids = {11, 22, 33};
  draw.vertices = {
      {-1.0f, -1.0f, 0.0f, 0.0f, 0.25f},
      {1.0f, -1.0f, 1.0f, 0.0f, 0.25f},
      {1.0f, 1.0f, 1.0f, 1.0f, 0.25f},
      {-1.0f, 1.0f, 0.0f, 1.0f, 0.25f},
  };
  draw.indices = {0, 1, 2, 0, 2, 3};
  return draw;
}

genie::gbuffer_lighting_draw make_lighting_draw() {
  genie::gbuffer_lighting_draw draw;
  draw.target_group_id = 9;
  draw.width = 256;
  draw.height = 128;
  draw.texture_ids = {101, 102, 103};
  draw.vertices = {
      {-1.0f, -1.0f, 0.0f, 0.0f},
      {1.0f, -1.0f, 1.0f, 0.0f},
      {1.0f, 1.0f, 1.0f, 1.0f},
      {-1.0f, 1.0f, 0.0f, 1.0f},
  };
  draw.indices = {0, 1, 2, 0, 2, 3};
  // Arbitrary raw uniform payload -- decode_lighting_draw() must round-trip
  // it byte-for-byte regardless of what it actually contains (a pure codec
  // has no opinion on gpu_lighting_uniforms' layout).
  draw.uniform_data = {std::byte{1}, std::byte{2}, std::byte{3}, std::byte{4}, std::byte{0xff}};
  return draw;
}

genie::gbuffer_particle_draw make_particle_draw() {
  genie::gbuffer_particle_draw draw;
  draw.target_group_id = 5;
  draw.width = 256;
  draw.height = 128;
  draw.depth_source_group_id = 3;
  draw.texture_ids = {44};
  draw.vertices = {
      {-1.0f, -1.0f, 0.0f, 0.0f, 0.25f, 1.0f, 0.5f, 0.25f, 0.75f},
      {1.0f, -1.0f, 1.0f, 0.0f, 0.25f, 1.0f, 0.5f, 0.25f, 0.75f},
      {1.0f, 1.0f, 1.0f, 1.0f, 0.25f, 1.0f, 0.5f, 0.25f, 0.75f},
      {-1.0f, 1.0f, 0.0f, 1.0f, 0.25f, 1.0f, 0.5f, 0.25f, 0.75f},
  };
  draw.indices = {0, 1, 2, 0, 2, 3};
  return draw;
}

} // namespace

// ── GEOMETRY_DRAW ────────────────────────────────────────────────────────────

TEST(WebGBufferProtocolTest, GeometryDraw_RoundTripsAllFields) {
  auto draw = make_geometry_draw();
  auto bytes = genie::web_gbuffer_protocol::encode_geometry_draw(draw);

  auto decoded = genie::web_gbuffer_protocol::decode_geometry_draw(bytes);
  ASSERT_TRUE(decoded.has_value());
  EXPECT_EQ(decoded->target_group_id, draw.target_group_id);
  EXPECT_EQ(decoded->width, draw.width);
  EXPECT_EQ(decoded->height, draw.height);
  EXPECT_EQ(decoded->texture_ids, draw.texture_ids);
  ASSERT_EQ(decoded->vertices.size(), draw.vertices.size());
  for (size_t i = 0; i < draw.vertices.size(); ++i) {
    EXPECT_FLOAT_EQ(decoded->vertices[i].x, draw.vertices[i].x);
    EXPECT_FLOAT_EQ(decoded->vertices[i].y, draw.vertices[i].y);
    EXPECT_FLOAT_EQ(decoded->vertices[i].u, draw.vertices[i].u);
    EXPECT_FLOAT_EQ(decoded->vertices[i].v, draw.vertices[i].v);
    EXPECT_FLOAT_EQ(decoded->vertices[i].depth, draw.vertices[i].depth);
  }
  EXPECT_EQ(decoded->indices, draw.indices);
}

TEST(WebGBufferProtocolTest, GeometryDraw_RoundTripsDepthBiasAndScale) {
  // spec/27_sprite_sorting: the depth-test mapping travels with each vertex.
  auto draw = make_geometry_draw();
  for (auto& v : draw.vertices) {
    v.emissive = 0.5f;
    v.depth_bias = 0.25f;
    v.depth_scale = 0.125f;
  }
  auto decoded = genie::web_gbuffer_protocol::decode_geometry_draw(
      genie::web_gbuffer_protocol::encode_geometry_draw(draw));
  ASSERT_TRUE(decoded.has_value());
  ASSERT_EQ(decoded->vertices.size(), draw.vertices.size());
  for (const auto& v : decoded->vertices) {
    EXPECT_FLOAT_EQ(v.emissive, 0.5f);
    EXPECT_FLOAT_EQ(v.depth_bias, 0.25f);
    EXPECT_FLOAT_EQ(v.depth_scale, 0.125f);
  }
}

TEST(WebGBufferProtocolTest, GeometryDraw_EnvelopeUsesExpectedMsgType) {
  auto bytes = genie::web_gbuffer_protocol::encode_geometry_draw(make_geometry_draw());
  ASSERT_FALSE(bytes.empty());
  EXPECT_EQ(std::to_integer<uint8_t>(bytes[0]), static_cast<uint8_t>(genie::web_gbuffer_msg_type::geometry_draw));
}

TEST(WebGBufferProtocolTest, GeometryDraw_DecodeRejectsWrongMsgType) {
  auto bytes = genie::web_gbuffer_protocol::encode_lighting_draw(make_lighting_draw());
  EXPECT_FALSE(genie::web_gbuffer_protocol::decode_geometry_draw(bytes).has_value());
}

TEST(WebGBufferProtocolTest, GeometryDraw_DecodeRejectsTruncatedMessage) {
  auto bytes = genie::web_gbuffer_protocol::encode_geometry_draw(make_geometry_draw());
  bytes.resize(bytes.size() / 2);
  EXPECT_FALSE(genie::web_gbuffer_protocol::decode_geometry_draw(bytes).has_value());
}

TEST(WebGBufferProtocolTest, GeometryDraw_EmptyIndicesAndVerticesRoundTrip) {
  genie::gbuffer_geometry_draw draw;
  draw.target_group_id = 1;
  draw.width = 1;
  draw.height = 1;
  auto bytes = genie::web_gbuffer_protocol::encode_geometry_draw(draw);
  auto decoded = genie::web_gbuffer_protocol::decode_geometry_draw(bytes);
  ASSERT_TRUE(decoded.has_value());
  EXPECT_TRUE(decoded->texture_ids.empty());
  EXPECT_TRUE(decoded->vertices.empty());
  EXPECT_TRUE(decoded->indices.empty());
}

// ── LIGHTING_DRAW ────────────────────────────────────────────────────────────

TEST(WebGBufferProtocolTest, LightingDraw_RoundTripsAllFieldsIncludingRawUniformBytes) {
  auto draw = make_lighting_draw();
  auto bytes = genie::web_gbuffer_protocol::encode_lighting_draw(draw);

  auto decoded = genie::web_gbuffer_protocol::decode_lighting_draw(bytes);
  ASSERT_TRUE(decoded.has_value());
  EXPECT_EQ(decoded->target_group_id, draw.target_group_id);
  EXPECT_EQ(decoded->width, draw.width);
  EXPECT_EQ(decoded->height, draw.height);
  EXPECT_EQ(decoded->texture_ids, draw.texture_ids);
  ASSERT_EQ(decoded->vertices.size(), draw.vertices.size());
  for (size_t i = 0; i < draw.vertices.size(); ++i) {
    EXPECT_FLOAT_EQ(decoded->vertices[i].x, draw.vertices[i].x);
    EXPECT_FLOAT_EQ(decoded->vertices[i].y, draw.vertices[i].y);
    EXPECT_FLOAT_EQ(decoded->vertices[i].u, draw.vertices[i].u);
    EXPECT_FLOAT_EQ(decoded->vertices[i].v, draw.vertices[i].v);
  }
  EXPECT_EQ(decoded->indices, draw.indices);
  EXPECT_EQ(decoded->uniform_data, draw.uniform_data);
}

TEST(WebGBufferProtocolTest, LightingDraw_EnvelopeUsesExpectedMsgType) {
  auto bytes = genie::web_gbuffer_protocol::encode_lighting_draw(make_lighting_draw());
  ASSERT_FALSE(bytes.empty());
  EXPECT_EQ(std::to_integer<uint8_t>(bytes[0]), static_cast<uint8_t>(genie::web_gbuffer_msg_type::lighting_draw));
}

TEST(WebGBufferProtocolTest, LightingDraw_DecodeRejectsWrongMsgType) {
  auto bytes = genie::web_gbuffer_protocol::encode_geometry_draw(make_geometry_draw());
  EXPECT_FALSE(genie::web_gbuffer_protocol::decode_lighting_draw(bytes).has_value());
}

TEST(WebGBufferProtocolTest, LightingDraw_DecodeRejectsTruncatedMessage) {
  auto bytes = genie::web_gbuffer_protocol::encode_lighting_draw(make_lighting_draw());
  bytes.resize(bytes.size() - 3);
  EXPECT_FALSE(genie::web_gbuffer_protocol::decode_lighting_draw(bytes).has_value());
}

TEST(WebGBufferProtocolTest, LightingDraw_EmptyUniformDataRoundTrips) {
  auto draw = make_lighting_draw();
  draw.uniform_data.clear();
  auto bytes = genie::web_gbuffer_protocol::encode_lighting_draw(draw);
  auto decoded = genie::web_gbuffer_protocol::decode_lighting_draw(bytes);
  ASSERT_TRUE(decoded.has_value());
  EXPECT_TRUE(decoded->uniform_data.empty());
}

// ── PARTICLE_DRAW ────────────────────────────────────────────────────────────

TEST(WebGBufferProtocolTest, ParticleDraw_RoundTripsAllFields) {
  auto draw = make_particle_draw();
  auto bytes = genie::web_gbuffer_protocol::encode_particle_draw(draw);

  auto decoded = genie::web_gbuffer_protocol::decode_particle_draw(bytes);
  ASSERT_TRUE(decoded.has_value());
  EXPECT_EQ(decoded->target_group_id, draw.target_group_id);
  EXPECT_EQ(decoded->width, draw.width);
  EXPECT_EQ(decoded->height, draw.height);
  EXPECT_EQ(decoded->depth_source_group_id, draw.depth_source_group_id);
  EXPECT_EQ(decoded->texture_ids, draw.texture_ids);
  ASSERT_EQ(decoded->vertices.size(), draw.vertices.size());
  for (size_t i = 0; i < draw.vertices.size(); ++i) {
    EXPECT_FLOAT_EQ(decoded->vertices[i].x, draw.vertices[i].x);
    EXPECT_FLOAT_EQ(decoded->vertices[i].y, draw.vertices[i].y);
    EXPECT_FLOAT_EQ(decoded->vertices[i].u, draw.vertices[i].u);
    EXPECT_FLOAT_EQ(decoded->vertices[i].v, draw.vertices[i].v);
    EXPECT_FLOAT_EQ(decoded->vertices[i].depth, draw.vertices[i].depth);
    EXPECT_FLOAT_EQ(decoded->vertices[i].r, draw.vertices[i].r);
    EXPECT_FLOAT_EQ(decoded->vertices[i].g, draw.vertices[i].g);
    EXPECT_FLOAT_EQ(decoded->vertices[i].b, draw.vertices[i].b);
    EXPECT_FLOAT_EQ(decoded->vertices[i].a, draw.vertices[i].a);
  }
  EXPECT_EQ(decoded->indices, draw.indices);
}

TEST(WebGBufferProtocolTest, ParticleDraw_EnvelopeUsesExpectedMsgType) {
  auto bytes = genie::web_gbuffer_protocol::encode_particle_draw(make_particle_draw());
  ASSERT_FALSE(bytes.empty());
  EXPECT_EQ(std::to_integer<uint8_t>(bytes[0]), static_cast<uint8_t>(genie::web_gbuffer_msg_type::particle_draw));
}

TEST(WebGBufferProtocolTest, ParticleDraw_DecodeRejectsWrongMsgType) {
  auto bytes = genie::web_gbuffer_protocol::encode_geometry_draw(make_geometry_draw());
  EXPECT_FALSE(genie::web_gbuffer_protocol::decode_particle_draw(bytes).has_value());
}

TEST(WebGBufferProtocolTest, ParticleDraw_DecodeRejectsTruncatedMessage) {
  auto bytes = genie::web_gbuffer_protocol::encode_particle_draw(make_particle_draw());
  bytes.resize(bytes.size() / 2);
  EXPECT_FALSE(genie::web_gbuffer_protocol::decode_particle_draw(bytes).has_value());
}

TEST(WebGBufferProtocolTest, ParticleDraw_EmptyIndicesAndVerticesRoundTrip) {
  genie::gbuffer_particle_draw draw;
  draw.target_group_id = 1;
  draw.width = 1;
  draw.height = 1;
  draw.depth_source_group_id = 2;
  auto bytes = genie::web_gbuffer_protocol::encode_particle_draw(draw);
  auto decoded = genie::web_gbuffer_protocol::decode_particle_draw(bytes);
  ASSERT_TRUE(decoded.has_value());
  EXPECT_TRUE(decoded->texture_ids.empty());
  EXPECT_TRUE(decoded->vertices.empty());
  EXPECT_TRUE(decoded->indices.empty());
  EXPECT_EQ(decoded->depth_source_group_id, 2u);
}

// ── message-type disjointness with bdg::wish::draw_protocol ────────────────

TEST(WebGBufferProtocolTest, MessageTypesDoNotCollideWithDrawProtocolRange) {
  // draw_protocol.hpp's web_msg_type enum uses 0x01-0x22 -- see
  // web_gbuffer_protocol.hpp's doc comment on why this range was chosen.
  EXPECT_GE(static_cast<uint8_t>(genie::web_gbuffer_msg_type::geometry_draw), 0x30);
  EXPECT_GE(static_cast<uint8_t>(genie::web_gbuffer_msg_type::lighting_draw), 0x30);
  EXPECT_GE(static_cast<uint8_t>(genie::web_gbuffer_msg_type::particle_draw), 0x30);
}
