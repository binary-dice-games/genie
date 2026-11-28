// MIT License © 2026 Binary Dice Games
/// @file web_gbuffer_protocol.cpp
/// @brief Implementation of bdg::genie::web_gbuffer_protocol.
#include "src/render/web_gbuffer_protocol.hpp"

#ifdef GENIE_WEB_DEFERRED_ENABLED

#include <cstring>

namespace bdg::genie::web_gbuffer_protocol {

// ── byte-buffer writer helpers (mirrors bdg::wish::draw_protocol.cpp) ──────

namespace {

void put_u8(std::vector<std::byte>& buf, uint8_t v) {
  buf.push_back(std::byte{v});
}

void put_u16(std::vector<std::byte>& buf, uint16_t v) {
  std::byte b[2];
  std::memcpy(b, &v, sizeof(v));
  buf.insert(buf.end(), b, b + sizeof(b));
}

void put_u32(std::vector<std::byte>& buf, uint32_t v) {
  std::byte b[4];
  std::memcpy(b, &v, sizeof(v));
  buf.insert(buf.end(), b, b + sizeof(b));
}

void put_f32(std::vector<std::byte>& buf, float v) {
  uint32_t u;
  std::memcpy(&u, &v, sizeof(u));
  put_u32(buf, u);
}

void put_bytes(std::vector<std::byte>& buf, const void* data, size_t n) {
  auto p = static_cast<const std::byte*>(data);
  buf.insert(buf.end(), p, p + n);
}

std::vector<std::byte> wrap_envelope(web_gbuffer_msg_type type, std::vector<std::byte> payload) {
  std::vector<std::byte> out;
  out.reserve(payload.size() + 8);
  put_u8(out, static_cast<uint8_t>(type));
  put_u8(out, 0);
  put_u8(out, 0);
  put_u8(out, 0);
  put_u32(out, static_cast<uint32_t>(payload.size()));
  out.insert(out.end(), payload.begin(), payload.end());
  return out;
}

class reader {
 public:
  explicit reader(std::span<const std::byte> data) : data_(data) {}

  bool has(size_t n) const {
    return pos_ + n <= data_.size();
  }

  std::optional<uint8_t> u8() {
    if (!has(1))
      return std::nullopt;
    uint8_t v = std::to_integer<uint8_t>(data_[pos_]);
    pos_ += 1;
    return v;
  }

  std::optional<uint16_t> u16() {
    if (!has(2))
      return std::nullopt;
    uint16_t v;
    std::memcpy(&v, data_.data() + pos_, sizeof(v));
    pos_ += 2;
    return v;
  }

  std::optional<uint32_t> u32() {
    if (!has(4))
      return std::nullopt;
    uint32_t v;
    std::memcpy(&v, data_.data() + pos_, sizeof(v));
    pos_ += 4;
    return v;
  }

  std::optional<float> f32() {
    auto u = u32();
    if (!u)
      return std::nullopt;
    float v;
    std::memcpy(&v, &*u, sizeof(v));
    return v;
  }

  // Returns the next `n` raw bytes as a span into the underlying buffer
  // (no copy); `std::nullopt` if fewer than `n` bytes remain.
  std::optional<std::span<const std::byte>> bytes(size_t n) {
    if (!has(n))
      return std::nullopt;
    auto s = data_.subspan(pos_, n);
    pos_ += n;
    return s;
  }

 private:
  std::span<const std::byte> data_;
  size_t pos_ = 0;
};

std::optional<std::span<const std::byte>> unwrap_envelope(
    std::span<const std::byte> message, web_gbuffer_msg_type expected) {
  reader r{message};
  auto type = r.u8();
  if (!type || static_cast<web_gbuffer_msg_type>(*type) != expected)
    return std::nullopt;
  if (!r.u8() || !r.u8() || !r.u8()) // 3 reserved bytes
    return std::nullopt;
  auto len = r.u32();
  if (!len)
    return std::nullopt;
  std::span<const std::byte> payload = message.subspan(8);
  if (payload.size() != *len)
    return std::nullopt;
  return payload;
}

// Shared by both encoders: target group id/shape, texture id list.
void put_group_header(std::vector<std::byte>& payload, uint32_t group_id, uint32_t width, uint32_t height,
    const std::vector<uint32_t>& texture_ids) {
  put_u32(payload, group_id);
  put_u32(payload, width);
  put_u32(payload, height);
  put_u32(payload, static_cast<uint32_t>(texture_ids.size()));
  for (uint32_t id : texture_ids)
    put_u32(payload, id);
}

} // namespace

// ── GEOMETRY_DRAW ────────────────────────────────────────────────────────────

std::vector<std::byte> encode_geometry_draw(const gbuffer_geometry_draw& draw) {
  std::vector<std::byte> payload;
  put_group_header(payload, draw.target_group_id, draw.width, draw.height, draw.texture_ids);

  put_u32(payload, static_cast<uint32_t>(draw.vertices.size()));
  for (const auto& v : draw.vertices) {
    put_f32(payload, v.x);
    put_f32(payload, v.y);
    put_f32(payload, v.u);
    put_f32(payload, v.v);
    put_f32(payload, v.depth);
    put_f32(payload, v.emissive);
    put_f32(payload, v.depth_bias);
    put_f32(payload, v.depth_scale);
  }

  put_u32(payload, static_cast<uint32_t>(draw.indices.size()));
  for (uint16_t idx : draw.indices)
    put_u16(payload, idx);

  return wrap_envelope(web_gbuffer_msg_type::geometry_draw, std::move(payload));
}

std::optional<gbuffer_geometry_draw> decode_geometry_draw(std::span<const std::byte> message) {
  auto payload = unwrap_envelope(message, web_gbuffer_msg_type::geometry_draw);
  if (!payload)
    return std::nullopt;

  reader r{*payload};
  gbuffer_geometry_draw draw;

  auto group_id = r.u32();
  auto width = r.u32();
  auto height = r.u32();
  auto tex_count = r.u32();
  if (!group_id || !width || !height || !tex_count)
    return std::nullopt;
  draw.target_group_id = *group_id;
  draw.width = *width;
  draw.height = *height;
  draw.texture_ids.reserve(*tex_count);
  for (uint32_t i = 0; i < *tex_count; ++i) {
    auto id = r.u32();
    if (!id)
      return std::nullopt;
    draw.texture_ids.push_back(*id);
  }

  auto vtx_count = r.u32();
  if (!vtx_count)
    return std::nullopt;
  draw.vertices.reserve(*vtx_count);
  for (uint32_t i = 0; i < *vtx_count; ++i) {
    auto x = r.f32(), y = r.f32(), u = r.f32(), v = r.f32(), depth = r.f32(), emissive = r.f32();
    auto depth_bias = r.f32(), depth_scale = r.f32();
    if (!x || !y || !u || !v || !depth || !emissive || !depth_bias || !depth_scale)
      return std::nullopt;
    draw.vertices.push_back({*x, *y, *u, *v, *depth, *emissive, *depth_bias, *depth_scale});
  }

  auto idx_count = r.u32();
  if (!idx_count)
    return std::nullopt;
  draw.indices.reserve(*idx_count);
  for (uint32_t i = 0; i < *idx_count; ++i) {
    auto idx = r.u16();
    if (!idx)
      return std::nullopt;
    draw.indices.push_back(*idx);
  }

  return draw;
}

// ── LIGHTING_DRAW ────────────────────────────────────────────────────────────

std::vector<std::byte> encode_lighting_draw(const gbuffer_lighting_draw& draw) {
  std::vector<std::byte> payload;
  put_group_header(payload, draw.target_group_id, draw.width, draw.height, draw.texture_ids);

  put_u32(payload, static_cast<uint32_t>(draw.vertices.size()));
  for (const auto& v : draw.vertices) {
    put_f32(payload, v.x);
    put_f32(payload, v.y);
    put_f32(payload, v.u);
    put_f32(payload, v.v);
  }

  put_u32(payload, static_cast<uint32_t>(draw.indices.size()));
  for (uint16_t idx : draw.indices)
    put_u16(payload, idx);

  put_u32(payload, static_cast<uint32_t>(draw.uniform_data.size()));
  put_bytes(payload, draw.uniform_data.data(), draw.uniform_data.size());

  return wrap_envelope(web_gbuffer_msg_type::lighting_draw, std::move(payload));
}

std::optional<gbuffer_lighting_draw> decode_lighting_draw(std::span<const std::byte> message) {
  auto payload = unwrap_envelope(message, web_gbuffer_msg_type::lighting_draw);
  if (!payload)
    return std::nullopt;

  reader r{*payload};
  gbuffer_lighting_draw draw;

  auto group_id = r.u32();
  auto width = r.u32();
  auto height = r.u32();
  auto tex_count = r.u32();
  if (!group_id || !width || !height || !tex_count)
    return std::nullopt;
  draw.target_group_id = *group_id;
  draw.width = *width;
  draw.height = *height;
  draw.texture_ids.reserve(*tex_count);
  for (uint32_t i = 0; i < *tex_count; ++i) {
    auto id = r.u32();
    if (!id)
      return std::nullopt;
    draw.texture_ids.push_back(*id);
  }

  auto vtx_count = r.u32();
  if (!vtx_count)
    return std::nullopt;
  draw.vertices.reserve(*vtx_count);
  for (uint32_t i = 0; i < *vtx_count; ++i) {
    auto x = r.f32(), y = r.f32(), u = r.f32(), v = r.f32();
    if (!x || !y || !u || !v)
      return std::nullopt;
    draw.vertices.push_back({*x, *y, *u, *v});
  }

  auto idx_count = r.u32();
  if (!idx_count)
    return std::nullopt;
  draw.indices.reserve(*idx_count);
  for (uint32_t i = 0; i < *idx_count; ++i) {
    auto idx = r.u16();
    if (!idx)
      return std::nullopt;
    draw.indices.push_back(*idx);
  }

  auto uniform_bytes = r.u32();
  if (!uniform_bytes)
    return std::nullopt;
  auto uniform_span = r.bytes(*uniform_bytes);
  if (!uniform_span)
    return std::nullopt;
  draw.uniform_data.assign(uniform_span->begin(), uniform_span->end());

  return draw;
}

// ── PARTICLE_DRAW ────────────────────────────────────────────────────────────

std::vector<std::byte> encode_particle_draw(const gbuffer_particle_draw& draw) {
  std::vector<std::byte> payload;
  put_group_header(payload, draw.target_group_id, draw.width, draw.height, draw.texture_ids);
  put_u32(payload, draw.depth_source_group_id);

  put_u32(payload, static_cast<uint32_t>(draw.vertices.size()));
  for (const auto& v : draw.vertices) {
    put_f32(payload, v.x);
    put_f32(payload, v.y);
    put_f32(payload, v.u);
    put_f32(payload, v.v);
    put_f32(payload, v.depth);
    put_f32(payload, v.r);
    put_f32(payload, v.g);
    put_f32(payload, v.b);
    put_f32(payload, v.a);
  }

  put_u32(payload, static_cast<uint32_t>(draw.indices.size()));
  for (uint16_t idx : draw.indices)
    put_u16(payload, idx);

  return wrap_envelope(web_gbuffer_msg_type::particle_draw, std::move(payload));
}

std::optional<gbuffer_particle_draw> decode_particle_draw(std::span<const std::byte> message) {
  auto payload = unwrap_envelope(message, web_gbuffer_msg_type::particle_draw);
  if (!payload)
    return std::nullopt;

  reader r{*payload};
  gbuffer_particle_draw draw;

  auto group_id = r.u32();
  auto width = r.u32();
  auto height = r.u32();
  auto tex_count = r.u32();
  if (!group_id || !width || !height || !tex_count)
    return std::nullopt;
  draw.target_group_id = *group_id;
  draw.width = *width;
  draw.height = *height;
  draw.texture_ids.reserve(*tex_count);
  for (uint32_t i = 0; i < *tex_count; ++i) {
    auto id = r.u32();
    if (!id)
      return std::nullopt;
    draw.texture_ids.push_back(*id);
  }

  auto depth_source_group_id = r.u32();
  if (!depth_source_group_id)
    return std::nullopt;
  draw.depth_source_group_id = *depth_source_group_id;

  auto vtx_count = r.u32();
  if (!vtx_count)
    return std::nullopt;
  draw.vertices.reserve(*vtx_count);
  for (uint32_t i = 0; i < *vtx_count; ++i) {
    auto x = r.f32(), y = r.f32(), u = r.f32(), v = r.f32(), depth = r.f32();
    auto red = r.f32(), green = r.f32(), blue = r.f32(), alpha = r.f32();
    if (!x || !y || !u || !v || !depth || !red || !green || !blue || !alpha)
      return std::nullopt;
    draw.vertices.push_back({*x, *y, *u, *v, *depth, *red, *green, *blue, *alpha});
  }

  auto idx_count = r.u32();
  if (!idx_count)
    return std::nullopt;
  draw.indices.reserve(*idx_count);
  for (uint32_t i = 0; i < *idx_count; ++i) {
    auto idx = r.u16();
    if (!idx)
      return std::nullopt;
    draw.indices.push_back(*idx);
  }

  return draw;
}

} // namespace bdg::genie::web_gbuffer_protocol

#endif // GENIE_WEB_DEFERRED_ENABLED
