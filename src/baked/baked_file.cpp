// MIT License © 2026 Binary Dice Games
/// @file baked_file.cpp
#include "src/baked/baked_file.hpp"

#include <cstring>
#include <fstream>
#include <iterator>

namespace bdg::genie::baked {

using namespace bdg::bison;

namespace {

[[noreturn]] void fail(const format& fmt, const std::string& what) {
  throw baked_error(std::string{fmt.what} + ": " + what + " (rebuild the assets)");
}

void put_u32(std::vector<uint8_t>& out, size_t at, uint32_t v) {
  for (int i = 0; i < 4; ++i)
    out[at + static_cast<size_t>(i)] = static_cast<uint8_t>(v >> (8 * i));
}

uint32_t get_u32(const uint8_t* bytes, size_t at) {
  uint32_t v = 0;
  for (int i = 0; i < 4; ++i)
    v |= static_cast<uint32_t>(bytes[at + static_cast<size_t>(i)]) << (8 * i);
  return v;
}

} // namespace

std::vector<uint8_t> write(const format& fmt, const dynamic& payload) {
  buffer_serializer serializer;
  payload.serialize(serializer);
  const auto& body = serializer.buffer();
  std::vector<uint8_t> out(kHeaderBytes);
  std::memcpy(out.data(), fmt.magic, 4);
  put_u32(out, 4, fmt.version);
  put_u32(out, 8, static_cast<uint32_t>(body.size()));
  out.insert(out.end(), body.begin(), body.end());
  return out;
}

bool has_magic(const format& fmt, const uint8_t* bytes, size_t size) {
  return bytes && size >= 4 && std::memcmp(bytes, fmt.magic, 4) == 0;
}

dynamic read(const format& fmt, const uint8_t* bytes, size_t size) {
  if (size < kHeaderBytes || !has_magic(fmt, bytes, size))
    fail(fmt, "not a baked file");
  if (get_u32(bytes, 4) != fmt.version)
    fail(fmt, "unsupported version " + std::to_string(get_u32(bytes, 4)));
  if (get_u32(bytes, 8) != size - kHeaderBytes)
    fail(fmt, "truncated file");
  try {
    buffer_deserializer deserializer{bytes + kHeaderBytes, size - kHeaderBytes};
    return dynamic::deserialize(deserializer);
  } catch (const std::exception& e) {
    fail(fmt, std::string{"corrupt payload: "} + e.what());
  }
}

bool write_file(const std::filesystem::path& path, const std::vector<uint8_t>& bytes, std::string& error) {
  std::ofstream out(path, std::ios::binary | std::ios::trunc);
  out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
  if (!out) {
    error = "failed writing " + path.string();
    return false;
  }
  return true;
}

std::vector<uint8_t> read_file(const std::filesystem::path& path) {
  std::ifstream in(path, std::ios::binary);
  if (!in)
    throw std::runtime_error("cannot read " + path.string());
  return std::vector<uint8_t>((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

} // namespace bdg::genie::baked
