// MIT License © 2026 Binary Dice Games
/// @file field_codec.cpp
/// @brief Implementation of the exact field <-> JSON value codec.
#include "src/scene/field_codec.hpp"

#include "src/bison/bison_serialization.hpp"

#include <cmath>
#include <cstdio>
#include <stdexcept>

namespace bdg::genie {

using namespace bdg::bison;

namespace {

constexpr const char* kB64 =
    "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

/// @brief Whether the field holds the same variant alternative as @p proto.
bool same_type(const field& value, const field* proto) {
  return proto && proto->index() == value.index();
}

json tagged_bison(const field& value) {
  buffer_serializer ser;
  value.serialize(ser);
  return json{{"$bison", base64_encode(ser.buffer())}};
}

bool all_finite(const std::vector<float>& v) {
  for (float f : v)
    if (!std::isfinite(f))
      return false;
  return true;
}

} // namespace

std::string codec_key_name(bison::key_t k) {
  if (auto n = lookup_registered_key_name(k.id))
    return *n;
  char buf[16];
  std::snprintf(buf, sizeof buf, "#%08x", static_cast<unsigned>(k.id));
  return buf;
}

bison::key_t codec_parse_key(const std::string& name) {
  if (name.size() == 9 && name[0] == '#') {
    unsigned v = 0;
    if (std::sscanf(name.c_str() + 1, "%8x", &v) == 1)
      return bison::key_t{static_cast<hash_t>(v)};
  }
  register_key_name(hash(name.c_str()), name);
  return bison::key_t{name};
}

json field_to_value(const field& value) {
  return field_to_value(value, nullptr);
}

json field_to_value(const field& value, const field* proto) {
  const bool typed = same_type(value, proto);
  if (value.is<bool>())
    return value.as<bool>();
  if (value.is<int32_t>())
    return value.as<int32_t>();
  if (value.is<float>()) {
    const float f = value.as<float>();
    if (!std::isfinite(f))
      return tagged_bison(value);
    return static_cast<double>(f);
  }
  if (value.is<std::string>())
    return value.as<std::string>();
  if (value.is<bison::key_t>()) {
    if (typed)
      return codec_key_name(value.as<bison::key_t>());
    return json{{"$key", codec_key_name(value.as<bison::key_t>())}};
  }
  if (value.is<std::vector<float>>()) {
    const auto& v = value.as<std::vector<float>>();
    if (!all_finite(v) || (v.empty() && !typed))
      return tagged_bison(value);
    json arr = json::array();
    for (float f : v)
      arr.push_back(static_cast<double>(f));
    return arr;
  }
  if (value.is<std::vector<int32_t>>() && typed)
    return value.as<std::vector<int32_t>>();
  return tagged_bison(value);
}

field value_to_field(const json& value, const field* proto) {
  if (value.is_object()) {
    if (auto it = value.find("$bison"); it != value.end() && it->is_string()) {
      auto bytes = base64_decode(it->get<std::string>());
      try {
        buffer_deserializer deser{bytes};
        return field::deserialize(deser);
      } catch (const std::exception& e) {
        throw std::runtime_error(
            std::string("field_codec: corrupt $bison value: ") + e.what());
      }
    }
    if (auto it = value.find("$key"); it != value.end() && it->is_string())
      return field{codec_parse_key(it->get<std::string>())};
    throw std::runtime_error("field_codec: unexpected JSON object value");
  }
  if (value.is_boolean())
    return field{value.get<bool>()};
  if (value.is_number()) {
    if (proto && proto->is<float>())
      return field{value.get<float>()};
    if (proto && proto->is<int32_t>())
      return field{value.get<int32_t>()};
    if (value.is_number_float())
      return field{value.get<float>()};
    return field{value.get<int32_t>()};
  }
  if (value.is_string()) {
    if (proto && proto->is<bison::key_t>())
      return field{codec_parse_key(value.get<std::string>())};
    return field{value.get<std::string>()};
  }
  if (value.is_array()) {
    if (proto && proto->is<std::vector<int32_t>>()) {
      std::vector<int32_t> v;
      for (const auto& e : value)
        v.push_back(e.get<int32_t>());
      return field{std::move(v)};
    }
    std::vector<float> v;
    for (const auto& e : value) {
      if (!e.is_number())
        throw std::runtime_error("field_codec: array element is not a number");
      v.push_back(e.get<float>());
    }
    return field{std::move(v)};
  }
  throw std::runtime_error("field_codec: unsupported JSON value");
}

std::string base64_encode(const bison::buffer& bytes) {
  std::string out;
  out.reserve((bytes.size() + 2) / 3 * 4);
  size_t i = 0;
  for (; i + 2 < bytes.size(); i += 3) {
    const unsigned n = (bytes[i] << 16) | (bytes[i + 1] << 8) | bytes[i + 2];
    out += kB64[(n >> 18) & 63];
    out += kB64[(n >> 12) & 63];
    out += kB64[(n >> 6) & 63];
    out += kB64[n & 63];
  }
  if (i < bytes.size()) {
    unsigned n = bytes[i] << 16;
    if (i + 1 < bytes.size())
      n |= bytes[i + 1] << 8;
    out += kB64[(n >> 18) & 63];
    out += kB64[(n >> 12) & 63];
    out += i + 1 < bytes.size() ? kB64[(n >> 6) & 63] : '=';
    out += '=';
  }
  return out;
}

bison::buffer base64_decode(const std::string& text) {
  if (text.size() % 4 != 0)
    throw std::runtime_error("base64: length is not a multiple of 4");
  auto decode_char = [](char c) -> int {
    if (c >= 'A' && c <= 'Z')
      return c - 'A';
    if (c >= 'a' && c <= 'z')
      return c - 'a' + 26;
    if (c >= '0' && c <= '9')
      return c - '0' + 52;
    if (c == '+')
      return 62;
    if (c == '/')
      return 63;
    return -1;
  };
  bison::buffer out;
  out.reserve(text.size() / 4 * 3);
  for (size_t i = 0; i < text.size(); i += 4) {
    unsigned n = 0;
    int pad = 0;
    for (size_t j = 0; j < 4; ++j) {
      const char c = text[i + j];
      if (c == '=' && i + 4 == text.size() && j >= 2) {
        ++pad;
        n <<= 6;
        continue;
      }
      const int d = decode_char(c);
      if (d < 0 || pad > 0)
        throw std::runtime_error("base64: invalid character");
      n = (n << 6) | static_cast<unsigned>(d);
    }
    out.push_back(static_cast<uint8_t>((n >> 16) & 0xFF));
    if (pad < 2)
      out.push_back(static_cast<uint8_t>((n >> 8) & 0xFF));
    if (pad < 1)
      out.push_back(static_cast<uint8_t>(n & 0xFF));
  }
  return out;
}

} // namespace bdg::genie
