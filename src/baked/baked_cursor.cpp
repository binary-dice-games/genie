// MIT License © 2026 Binary Dice Games
/// @file baked_cursor.cpp
#include "src/baked/baked_cursor.hpp"
#include "src/baked/baked_tree.hpp"

#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace bdg::genie::baked {

using namespace bdg::bison;

namespace {

constexpr format kCursorFormat{{'G', 'C', 'U', 'R'}, kCursorFormatVersion, "cursor"};

} // namespace

size_t cursor_data::frame_at(double seconds) const {
  if (frames.size() < 2 || seconds <= 0.0)
    return 0;
  const auto frame = static_cast<uint64_t>(seconds * static_cast<double>(frame_rate));
  return static_cast<size_t>(loop ? frame % frames.size() : std::min<uint64_t>(frame, frames.size() - 1));
}

void validate_cursor(const cursor_data& data) {
  if (data.width < 1 || data.height < 1 || data.width > kMaxCursorSize || data.height > kMaxCursorSize)
    throw std::runtime_error("a cursor must be 1 to " + std::to_string(kMaxCursorSize) + " pixels wide and high, not " +
        std::to_string(data.width) + " x " + std::to_string(data.height));
  if (data.hotspot_x < 0 || data.hotspot_y < 0 || data.hotspot_x >= data.width || data.hotspot_y >= data.height)
    throw std::runtime_error("the hotspot lies outside the image");
  if (!std::isfinite(data.frame_rate) || data.frame_rate <= 0.0f)
    throw std::runtime_error("\"frame_rate\" must be greater than 0");
  if (data.frames.empty())
    throw std::runtime_error("no image");
  const size_t bytes = static_cast<size_t>(data.width) * static_cast<size_t>(data.height) * 4u;
  for (const std::string& frame : data.frames)
    if (frame.size() != bytes)
      throw std::runtime_error("a frame has the wrong size");
}

std::vector<uint8_t> encode_cursor(const cursor_data& data) {
  auto root = node();
  (*root)[key_t{"width"}] = data.width;
  (*root)[key_t{"height"}] = data.height;
  (*root)[key_t{"hotspot_x"}] = data.hotspot_x;
  (*root)[key_t{"hotspot_y"}] = data.hotspot_y;
  (*root)[key_t{"frame_rate"}] = data.frame_rate;
  (*root)[key_t{"loop"}] = data.loop;
  (*root)[key_t{"frames"}] = make_string_list(data.frames);
  return write(kCursorFormat, *root);
}

cursor_data decode_cursor(const uint8_t* bytes, size_t size) {
  return decode(kCursorFormat, bytes, size, [](const dynamic& root) {
    cursor_data data;
    data.width = get<int32_t>(root, "width");
    data.height = get<int32_t>(root, "height");
    data.hotspot_x = get<int32_t>(root, "hotspot_x");
    data.hotspot_y = get<int32_t>(root, "hotspot_y");
    data.frame_rate = get<float>(root, "frame_rate");
    data.loop = get<bool>(root, "loop");
    data.frames = read_string_list(root, "frames");
    validate_cursor(data);
    return data;
  });
}

} // namespace bdg::genie::baked
