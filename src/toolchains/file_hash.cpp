// MIT License © 2026 Binary Dice Games
/// @file file_hash.cpp
#include "src/toolchains/file_hash.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <fstream>
#include <sstream>
#include <stdexcept>
#include <string_view>
#include <system_error>
#include <vector>

namespace bdg::genie::toolchains {

namespace {

bool is_text_format(const std::filesystem::path& path) {
  static constexpr std::array<std::string_view, 9> kText{
      ".json", ".meta", ".info", ".prefab", ".tmx", ".tsx", ".gltf", ".csv", ".txt"};
  std::string ext = path.extension().string();
  std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  return std::find(kText.begin(), kText.end(), ext) != kText.end();
}

} // namespace

uint64_t fnv_combine_string(uint64_t h, const std::string& s) {
  for (unsigned char c : s)
    h = fnv_combine(h, static_cast<uint64_t>(c));
  return h;
}

uint64_t fnv_combine_file(uint64_t h, const std::filesystem::path& path, bool crlf_as_lf) {
  std::ifstream in(path, std::ios::binary);
  if (!in)
    throw std::runtime_error("cannot read " + path.generic_string());
  std::vector<char> buf(65536); // not on the stack: a caller's thread may have a small one
  bool held_cr = false;
  while (in.read(buf.data(), static_cast<std::streamsize>(buf.size())) || in.gcount() > 0) {
    for (std::streamsize i = 0; i < in.gcount(); ++i) {
      const auto c = static_cast<unsigned char>(buf[static_cast<size_t>(i)]);
      if (crlf_as_lf) {
        if (held_cr && c != '\n')
          h = fnv_combine(h, '\r');
        held_cr = c == '\r';
        if (held_cr)
          continue;
      }
      h = fnv_combine(h, c);
    }
  }
  return held_cr ? fnv_combine(h, '\r') : h;
}

std::string hash_to_string(uint64_t h) {
  std::ostringstream oss;
  oss << std::hex << h;
  return oss.str();
}

std::string portable_file_hash(const std::filesystem::path& path) {
  std::error_code ec;
  if (!std::filesystem::is_regular_file(path, ec))
    return {};
  try {
    return hash_to_string(fnv_combine_file(kFnvBasis, path, is_text_format(path)));
  } catch (const std::exception&) {
    return {};
  }
}

} // namespace bdg::genie::toolchains
