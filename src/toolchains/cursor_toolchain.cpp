// MIT License © 2026 Binary Dice Games
/// @file cursor_toolchain.cpp
#include "src/toolchains/cursor_toolchain.hpp"

#include "src/baked/baked_cursor.hpp"
#include "src/baked/baked_file.hpp"

#include <nlohmann/json.hpp>
#include <stb_image.h>

#include <algorithm>
#include <cstring>
#include <fstream>
#include <memory>
#include <stdexcept>

namespace bdg::genie::toolchains {

namespace {

namespace fs = std::filesystem;
using json = nlohmann::json;

constexpr int kMaxScale = 8;

/// The images of @p source, a PNG or a folder of them, in playing order.
std::vector<fs::path> frame_files(const fs::path& source) {
  if (!fs::is_directory(source))
    return {source};
  std::vector<fs::path> out;
  for (const auto& entry : fs::directory_iterator(source))
    if (entry.is_regular_file() && entry.path().extension() == ".png")
      out.push_back(entry.path());
  std::sort(out.begin(), out.end());
  return out;
}

/// @p file enlarged @p scale times without smoothing.
std::string read_frame(const fs::path& file, int scale, int& width, int& height) {
  int comp = 0;
  std::unique_ptr<unsigned char, decltype(&stbi_image_free)> pixels{
      stbi_load(file.string().c_str(), &width, &height, &comp, 4), stbi_image_free};
  if (!pixels)
    throw std::runtime_error(file.filename().string() + ": not a readable image");
  if (width > baked::kMaxCursorSize || height > baked::kMaxCursorSize)
    throw std::runtime_error(file.filename().string() + ": larger than a cursor can be");
  const size_t w = static_cast<size_t>(width), h = static_cast<size_t>(height), s = static_cast<size_t>(scale);
  std::string out(w * h * s * s * 4u, '\0');
  for (size_t y = 0; y < h * s; ++y)
    for (size_t x = 0; x < w * s; ++x)
      std::memcpy(&out[(y * w * s + x) * 4u], &pixels.get()[(y / s * w + x / s) * 4u], 4);
  width *= scale;
  height *= scale;
  return out;
}

baked::cursor_data read_cursor(const toolchain_input& input) {
  const auto it = input.sources.find("images");
  if (it == input.sources.end())
    throw std::runtime_error("cursor toolchain requires an \"images\" source");
  std::ifstream in(input.meta_path, std::ios::binary);
  const json meta = json::parse(in, nullptr, false);
  if (!meta.is_object())
    throw std::runtime_error("the .meta is not a JSON object");
  const json scale = meta.value("scale", json(1));
  if (!scale.is_number_integer() || scale.get<int>() < 1 || scale.get<int>() > kMaxScale)
    throw std::runtime_error("\"scale\" must be a whole number from 1 to " + std::to_string(kMaxScale));
  const json hotspot = meta.value("hotspot_px", json::array({0, 0}));
  if (!hotspot.is_array() || hotspot.size() != 2 || !hotspot[0].is_number_integer() || !hotspot[1].is_number_integer())
    throw std::runtime_error("\"hotspot_px\" must be two whole numbers");
  const json rate = meta.value("frame_rate", json(8.0));
  const json loop = meta.value("loop", json(true));
  if (!rate.is_number() || !loop.is_boolean())
    throw std::runtime_error("\"frame_rate\" must be a number and \"loop\" true or false");

  const int s = scale.get<int>();
  baked::cursor_data data;
  // The middle of the enlarged pixel would be off by half of it for an
  // arrow's tip: its top left corner points.
  data.hotspot_x = hotspot[0].get<int>() * s;
  data.hotspot_y = hotspot[1].get<int>() * s;
  data.frame_rate = rate.get<float>();
  data.loop = loop.get<bool>();
  for (const fs::path& file : frame_files(it->second)) {
    int width = 0, height = 0;
    data.frames.push_back(read_frame(file, s, width, height));
    if (data.frames.size() > 1 && (width != data.width || height != data.height))
      throw std::runtime_error(file.filename().string() + ": every frame must have the same size");
    data.width = width;
    data.height = height;
  }
  if (data.frames.empty())
    throw std::runtime_error(it->second.string() + ": no .png images");
  baked::validate_cursor(data);
  return data;
}

} // namespace

bool cursor_toolchain::process(
    const toolchain_input& input, std::vector<std::filesystem::path>& outputs, std::string& error) const {
  const auto out = input.output_dir / (input.output_name + ".cursor");
  try {
    if (!baked::write_file(out, baked::encode_cursor(read_cursor(input)), error))
      return false;
  } catch (const std::exception& e) {
    error = input.meta_path.string() + ": " + e.what();
    return false;
  }
  outputs.push_back(out);
  return true;
}

bool cursor_toolchain::make_thumbnail(const toolchain_input& input, thumbnail_image& out) const {
  try {
    const baked::cursor_data data = read_cursor(input);
    out.width = data.width;
    out.height = data.height;
    out.rgba.assign(data.frames[0].begin(), data.frames[0].end());
    return true;
  } catch (const std::exception&) {
    return false;
  }
}

void register_cursor_toolchain(toolchain_registry& registry) {
  registry.register_toolchain(std::make_shared<cursor_toolchain>());
}

} // namespace bdg::genie::toolchains
