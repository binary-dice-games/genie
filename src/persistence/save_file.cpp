// MIT License © 2026 Binary Dice Games
/// @file save_file.cpp
#include "src/persistence/save_file.hpp"

#include "src/bison/bison_serialization.hpp"

#include <array>
#include <cstring>
#include <fstream>
#include <sstream>
#include <stdexcept>
#include <system_error>

namespace bdg::genie {

using namespace bdg::bison;

namespace {

constexpr char kMagic[4] = {'G', 'S', 'A', 'V'};

void put_u32(char* out, std::uint32_t v) {
  for (int i = 0; i < 4; ++i)
    out[i] = static_cast<char>((v >> (8 * i)) & 0xFFu);
}

std::uint32_t get_u32(const char* in) {
  std::uint32_t v = 0;
  for (int i = 0; i < 4; ++i)
    v |= static_cast<std::uint32_t>(static_cast<unsigned char>(in[i]))
        << (8 * i);
  return v;
}

const std::array<std::uint32_t, 256>& crc_table() {
  static const std::array<std::uint32_t, 256> table = [] {
    std::array<std::uint32_t, 256> t{};
    for (std::uint32_t i = 0; i < 256; ++i) {
      std::uint32_t c = i;
      for (int k = 0; k < 8; ++k)
        c = (c & 1u) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
      t[i] = c;
    }
    return t;
  }();
  return table;
}

std::string read_exact(
    std::ifstream& in,
    std::size_t size,
    const std::filesystem::path& file) {
  std::string out(size, '\0');
  if (size != 0 && !in.read(out.data(), static_cast<std::streamsize>(size)))
    throw std::runtime_error(
        "save file is truncated: " + file.filename().string());
  return out;
}

} // namespace

bool valid_slot_name(const std::string& slot) {
  if (slot.empty() || slot.size() > 64)
    return false;
  for (char c : slot) {
    const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
        (c >= '0' && c <= '9') || c == '_' || c == '-';
    if (!ok)
      return false;
  }
  return true;
}

std::filesystem::path slot_file(
    const std::filesystem::path& dir,
    const std::string& slot) {
  if (!valid_slot_name(slot))
    throw std::runtime_error(
        "invalid save slot name '" + slot + "' (use 1-64 of A-Z a-z 0-9 _ -)");
  return dir / (slot + ".save");
}

std::uint32_t crc32(const void* data, std::size_t size, std::uint32_t crc) {
  const auto& table = crc_table();
  const auto* p = static_cast<const unsigned char*>(data);
  crc = ~crc;
  for (std::size_t i = 0; i < size; ++i)
    crc = table[(crc ^ p[i]) & 0xFFu] ^ (crc >> 8);
  return ~crc;
}

std::string serialize_dynamic(const dynamic& d) {
  std::ostringstream out(std::ios::binary);
  stream_serializer ser{out};
  d.serialize(ser);
  return std::move(out).str();
}

dynamic_ptr deserialize_dynamic(const std::string& bytes) {
  std::istringstream in(bytes, std::ios::binary);
  // A short read only sets failbit; make it throw so corruption is an error.
  in.exceptions(std::ios::failbit | std::ios::badbit);
  try {
    stream_deserializer deser{in};
    dynamic_ptr root = dynamic::deserialize_instance(deser);
    if (!root)
      throw std::runtime_error("empty object");
    return root;
  } catch (const std::exception&) {
    throw std::runtime_error("save file content is corrupt");
  }
}

std::uint64_t write_save_file(
    const std::filesystem::path& file,
    const dynamic& info,
    const dynamic& body,
    bool keep_backup) {
  const std::string info_bytes = serialize_dynamic(info);
  const std::string body_bytes = serialize_dynamic(body);
  std::uint32_t crc = crc32(info_bytes.data(), info_bytes.size());
  crc = crc32(body_bytes.data(), body_bytes.size(), crc);
  char header[kSaveHeaderSize];
  std::memcpy(header, kMagic, 4);
  put_u32(header + 4, kSaveFormat);
  put_u32(header + 8, static_cast<std::uint32_t>(info_bytes.size()));
  put_u32(header + 12, static_cast<std::uint32_t>(body_bytes.size()));
  put_u32(header + 16, crc);

  std::error_code ec;
  std::filesystem::create_directories(file.parent_path(), ec);
  std::filesystem::path tmp = file;
  tmp += ".tmp";
  {
    std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
    if (!out.is_open())
      throw std::runtime_error("cannot write save file: " + tmp.string());
    out.write(header, kSaveHeaderSize);
    out.write(
        info_bytes.data(), static_cast<std::streamsize>(info_bytes.size()));
    out.write(
        body_bytes.data(), static_cast<std::streamsize>(body_bytes.size()));
    out.flush();
    if (!out) {
      out.close();
      std::filesystem::remove(tmp, ec);
      throw std::runtime_error("cannot write save file: " + tmp.string());
    }
  }
  if (std::filesystem::exists(file, ec)) {
    if (keep_backup) {
      std::filesystem::path bak = file;
      bak += ".bak";
      std::filesystem::copy_file(
          file, bak, std::filesystem::copy_options::overwrite_existing, ec);
    }
  }
  std::filesystem::rename(tmp, file, ec);
  if (ec) {
    std::error_code ignored;
    std::filesystem::remove(tmp, ignored);
    throw std::runtime_error(
        "cannot replace save file " + file.string() + ": " + ec.message());
  }
  return kSaveHeaderSize + info_bytes.size() + body_bytes.size();
}

save_file_contents read_save_file(
    const std::filesystem::path& file,
    bool info_only,
    std::uint64_t max_bytes) {
  std::error_code ec;
  const auto size = std::filesystem::file_size(file, ec);
  if (ec)
    throw std::runtime_error("no such save: " + file.stem().string());
  if (size > max_bytes)
    throw std::runtime_error(
        "save file is too large: " + file.filename().string());
  if (size < kSaveHeaderSize)
    throw std::runtime_error(
        "save file is truncated: " + file.filename().string());
  std::ifstream in(file, std::ios::binary);
  if (!in.is_open())
    throw std::runtime_error(
        "cannot open save file: " + file.filename().string());
  const std::string header = read_exact(in, kSaveHeaderSize, file);
  if (std::memcmp(header.data(), kMagic, 4) != 0)
    throw std::runtime_error("not a save file: " + file.filename().string());
  const std::uint32_t format = get_u32(header.data() + 4);
  if (format > kSaveFormat)
    throw std::runtime_error(
        "save file is from a newer version of the engine: " +
        file.filename().string());
  if (format == 0)
    throw std::runtime_error(
        "save file has an unknown format: " + file.filename().string());
  const std::uint64_t info_size = get_u32(header.data() + 8);
  const std::uint64_t body_size = get_u32(header.data() + 12);
  const std::uint32_t crc = get_u32(header.data() + 16);
  if (kSaveHeaderSize + info_size + body_size != size)
    throw std::runtime_error(
        "save file is truncated or has trailing data: " +
        file.filename().string());

  save_file_contents out;
  out.size = size;
  const std::string info_bytes =
      read_exact(in, static_cast<std::size_t>(info_size), file);
  if (info_only) {
    out.info = deserialize_dynamic(info_bytes);
    return out;
  }
  const std::string body_bytes =
      read_exact(in, static_cast<std::size_t>(body_size), file);
  std::uint32_t actual = crc32(info_bytes.data(), info_bytes.size());
  actual = crc32(body_bytes.data(), body_bytes.size(), actual);
  if (actual != crc)
    throw std::runtime_error(
        "save file is corrupt (checksum mismatch): " +
        file.filename().string());
  out.info = deserialize_dynamic(info_bytes);
  out.body = deserialize_dynamic(body_bytes);
  return out;
}

} // namespace bdg::genie
