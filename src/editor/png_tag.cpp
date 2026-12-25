// MIT License © 2026 Binary Dice Games
/// @file png_tag.cpp
#include "src/editor/png_tag.hpp"

#include <algorithm>
#include <array>
#include <cstring>
#include <fstream>

namespace bdg::genie {

namespace {

/// Signature (8) + IHDR (4 length, 4 type, 13 data, 4 crc).
constexpr size_t kAfterHeader = 8 + 25;
constexpr std::array<uint8_t, 8> kPngSignature{0x89, 'P', 'N', 'G', '\r', '\n', 0x1a, '\n'};

uint32_t png_crc(const uint8_t* data, size_t size) {
  uint32_t crc = 0xffffffffu;
  for (size_t i = 0; i < size; ++i) {
    crc ^= data[i];
    for (int bit = 0; bit < 8; ++bit)
      crc = (crc >> 1) ^ (0xedb88320u & (0u - (crc & 1u)));
  }
  return ~crc;
}

void put_u32(std::vector<uint8_t>& out, uint32_t v) {
  for (int shift = 24; shift >= 0; shift -= 8)
    out.push_back(static_cast<uint8_t>(v >> shift));
}

uint32_t get_u32(const uint8_t* p) {
  return (uint32_t{p[0]} << 24) | (uint32_t{p[1]} << 16) | (uint32_t{p[2]} << 8) | uint32_t{p[3]};
}

} // namespace

std::vector<uint8_t> tag_png(const std::vector<uint8_t>& png, const std::string& keyword, const std::string& text) {
  if (png.size() < kAfterHeader || !std::equal(kPngSignature.begin(), kPngSignature.end(), png.begin()))
    return {};
  std::vector<uint8_t> chunk{'t', 'E', 'X', 't'};
  chunk.insert(chunk.end(), keyword.begin(), keyword.end());
  chunk.push_back(0);
  chunk.insert(chunk.end(), text.begin(), text.end());

  std::vector<uint8_t> out(png.begin(), png.begin() + kAfterHeader);
  put_u32(out, static_cast<uint32_t>(chunk.size() - 4));
  out.insert(out.end(), chunk.begin(), chunk.end());
  put_u32(out, png_crc(chunk.data(), chunk.size()));
  out.insert(out.end(), png.begin() + kAfterHeader, png.end());
  return out;
}

std::optional<png_tag> read_png_tag(const std::filesystem::path& png, const std::string& keyword) {
  std::ifstream in(png, std::ios::binary);
  std::array<uint8_t, kAfterHeader + 8> head{};
  if (!in.read(reinterpret_cast<char*>(head.data()), head.size()) ||
      !std::equal(kPngSignature.begin(), kPngSignature.end(), head.begin()))
    return std::nullopt;
  const uint32_t length = get_u32(head.data() + kAfterHeader);
  const std::string prefix = keyword + '\0';
  if (std::memcmp(head.data() + kAfterHeader + 4, "tEXt", 4) != 0 || length <= prefix.size() || length > 256)
    return std::nullopt;
  std::string body(length, '\0');
  if (!in.read(body.data(), length) || body.compare(0, prefix.size(), prefix) != 0)
    return std::nullopt;
  // The header chunk starts with the size.
  return png_tag{body.substr(prefix.size()), static_cast<int>(get_u32(head.data() + 16)),
      static_cast<int>(get_u32(head.data() + 20))};
}

} // namespace bdg::genie
