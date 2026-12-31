// MIT License © 2026 Binary Dice Games
/// @file field_codec.cpp
/// @brief Implementation of the exact field <-> JSON value codec.
#include "src/scene/field_codec.hpp"
#include "src/baked/baked_prefab.hpp"
#include "src/config/config.hpp"

#include "src/bison/bison_serialization.hpp"

#include <cmath>
#include <cstdio>
#include <map>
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

const bison::key_t kNs{"genie"};

dynamic_ptr find_proto(bison::key_t klass) {
  auto lp = dynamic::getRegistry().rlock();
  auto ns_it = lp->find(kNs);
  if (ns_it == lp->end())
    return dynamic_ptr{nullptr};
  auto it = ns_it->second.find(klass);
  return it != ns_it->second.end() ? it->second : dynamic_ptr{nullptr};
}

bool is_identity_key(bison::key_t k) {
  return k == dynamic::CLASS || k == dynamic::PARENT || k == dynamic::NAMESPACE;
}

/// A nested dynamic as `{"$list": ...}` or `{"$obj": ...}`.
json nested_to_value(const dynamic_ptr& ptr) {
  if (!ptr)
    return json{{"$obj", nullptr}};
  const dynamic& d = *ptr;
  const auto klass = d.get_as<bison::key_t>(dynamic::CLASS, bison::key_t{0U});
  std::map<hash_t, const field*> entries;
  d.forEach([&](bison::key_t k, const field& f) {
    if (!is_identity_key(k))
      entries.emplace(k.id, &f);
  });
  bool list = klass.id == 0U;
  hash_t next = 0;
  for (const auto& entry : entries)
    if (entry.first != next++)
      list = false;
  if (list) {
    json arr = json::array();
    for (const auto& entry : entries)
      arr.push_back(field_to_value(*entry.second));
    return json{{"$list", std::move(arr)}};
  }
  json fields = json::object();
  for (const auto& [id, f] : entries) {
    const bison::key_t k{id};
    fields[codec_key_name(k)] = field_to_value(*f, class_field_proto(klass, k));
  }
  json obj{{"fields", std::move(fields)}};
  if (klass.id != 0U)
    obj["class"] = codec_key_name(klass);
  return json{{"$obj", std::move(obj)}};
}

field list_from_value(const json& list) {
  if (!list.is_array())
    throw std::runtime_error("field_codec: \"$list\" must be an array");
  dynamic_ptr out{bison::key_t{0U}, {}};
  for (size_t i = 0; i < list.size(); ++i)
    (*out)[bison::key_t{static_cast<hash_t>(i)}] =
        value_to_field(list[i], nullptr);
  return field{out};
}

field object_from_value(const json& obj) {
  if (obj.is_null())
    return field{dynamic_ptr{nullptr}};
  if (!obj.is_object())
    throw std::runtime_error("field_codec: \"$obj\" must be an object");
  bison::key_t klass{0U};
  if (auto it = obj.find("class"); it != obj.end())
    klass = codec_parse_key(it->get<std::string>());
  dynamic_ptr out{nullptr};
  if (klass.id != 0U)
    out = dynamic::create_instance(kNs, klass);
  if (!out) {
    out = dynamic_ptr{bison::key_t{0U}, {}};
    if (klass.id != 0U) {
      (*out)[dynamic::NAMESPACE] = kNs;
      (*out)[dynamic::CLASS] = klass;
    }
  }
  if (auto it = obj.find("fields"); it != obj.end()) {
    for (const auto& [name, value] : it->items()) {
      const bison::key_t k = codec_parse_key(name);
      (*out)[k] = value_to_field(value, class_field_proto(klass, k));
    }
  }
  return field{out};
}

} // namespace

const field* class_field_proto(bison::key_t klass, bison::key_t field_key) {
  for (bison::key_t cur = klass; cur.id != 0U;) {
    auto proto = find_proto(cur);
    if (!proto)
      return nullptr;
    if (auto* f = proto->findField(field_key))
      return f;
    cur = proto->get_as<bison::key_t>(dynamic::PARENT, bison::key_t{0U});
  }
  return nullptr;
}

bool omits_default_values() {
  return config::get_as<bool>("editor.omit_default_values", true);
}

json fields_to_json(const dynamic& d, bison::key_t klass, bool (*skip)(bison::key_t)) {
  const bool omit = omits_default_values();
  json out = json::object();
  d.forEach([&](bison::key_t k, const field& f) {
    if (skip(k))
      return;
    const field* proto = class_field_proto(klass, k);
    json value = field_to_value(f, proto);
    // Compared as written: a nested object is another one with equal contents.
    if (omit && same_type(f, proto) && value == field_to_value(*proto, proto))
      return;
    out[codec_key_name(k)] = std::move(value);
  });
  return out;
}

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
    return baked::short_double(f);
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
      arr.push_back(baked::short_double(f));
    return arr;
  }
  if (value.is<std::vector<int32_t>>()) {
    if (typed)
      return value.as<std::vector<int32_t>>();
    const auto& v = value.as<std::vector<int32_t>>();
    constexpr size_t kLong = 16; // e.g. a tilemap's chunk
    if (v.size() > kLong)
      return json{{"$ints", baked::int_runs_text(v)}};
    return json{{"$ints", v}};
  }
  if (value.is<dynamic_ptr>())
    return nested_to_value(value.as<dynamic_ptr>());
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
    if (auto it = value.find("$list"); it != value.end())
      return list_from_value(*it);
    if (auto it = value.find("$obj"); it != value.end())
      return object_from_value(*it);
    if (auto it = value.find("$ints"); it != value.end() && it->is_string())
      return field{baked::int_runs_from_text(it->get<std::string>())};
    if (auto it = value.find("$ints"); it != value.end() && it->is_array())
      return field{it->get<std::vector<int32_t>>()};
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
