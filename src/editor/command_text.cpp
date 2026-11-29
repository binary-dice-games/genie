// MIT License © 2026 Binary Dice Games
/// @file command_text.cpp
/// @brief Display-text helpers for editor history labels.
#include "src/editor/command_text.hpp"

#include "src/editor/editor_icons.hpp"

#include <cctype>
#include <cmath>
#include <cstdio>
#include <vector>

namespace bdg::genie {

using namespace bdg::bison;

std::string format_number(float v) {
  if (!std::isfinite(v))
    return std::isnan(v) ? "nan" : (v > 0 ? "inf" : "-inf");
  char buf[64];
  std::snprintf(buf, sizeof(buf), "%.3f", static_cast<double>(v));
  std::string s = buf;
  while (!s.empty() && s.back() == '0')
    s.pop_back();
  if (!s.empty() && s.back() == '.')
    s.pop_back();
  if (s == "-0")
    s = "0";
  return s;
}

namespace {

template <typename T>
std::string tuple_text(const std::vector<T>& v) {
  if (v.empty())
    return "()";
  if (v.size() > 4)
    return "{...}";
  std::string out = "(";
  for (size_t i = 0; i < v.size(); ++i) {
    if (i)
      out += ", ";
    if constexpr (std::is_same_v<T, float>)
      out += format_number(v[i]);
    else
      out += std::to_string(v[i]);
  }
  return out + ")";
}

} // namespace

std::string ellipsize(std::string s, std::size_t max) {
  if (s.size() <= max)
    return s;
  if (max <= 3)
    return std::string(max, '.');
  size_t cut = max - 3;
  // Back up to the start of a UTF-8 sequence (never cut a continuation byte).
  while (cut > 0 && (static_cast<unsigned char>(s[cut]) & 0xC0) == 0x80)
    --cut;
  s.resize(cut);
  return s + "...";
}

std::string quoted(const std::string& s) {
  return "\"" + s + "\"";
}

std::string format_value(const field& f) {
  if (f.is<bool>())
    return f.as<bool>() ? "on" : "off";
  if (f.is<int32_t>())
    return std::to_string(f.as<int32_t>());
  if (f.is<float>())
    return format_number(f.as<float>());
  if (f.is<std::string>()) {
    std::string s = f.as<std::string>();
    // An atlas reference ("<atlas>#<image>") reads as its image name.
    if (auto hash_pos = s.find('#'); hash_pos != std::string::npos && hash_pos + 1 < s.size())
      s = s.substr(hash_pos + 1);
    return quoted(ellipsize(std::move(s), kMaxValueText));
  }
  if (f.is<key_t>())
    return key_text(f.as<key_t>());
  if (f.is<std::vector<float>>())
    return tuple_text(f.as<std::vector<float>>());
  if (f.is<std::vector<int32_t>>())
    return tuple_text(f.as<std::vector<int32_t>>());
  if (f.is<dynamic_ptr>())
    return f.as<dynamic_ptr>() ? "{...}" : "-";
  return "-";
}

std::string humanize_key(std::string_view key) {
  std::string out;
  bool start = true;
  for (char c : key) {
    if (c == '_' || c == ' ') {
      if (!out.empty() && out.back() != ' ')
        out += ' ';
      start = true;
      continue;
    }
    out += start ? static_cast<char>(std::toupper(static_cast<unsigned char>(c))) : c;
    start = false;
  }
  while (!out.empty() && out.back() == ' ')
    out.pop_back();
  return out;
}

std::string key_text(key_t k) {
  auto name = lookup_registered_key_name(k.id);
  return name ? *name : ("#" + std::to_string(k.id));
}

std::string object_label(const dynamic& obj, const std::string& fallback) {
  std::string name = obj.get_as<std::string>("name"_key, std::string{});
  return name.empty() ? fallback : name;
}

std::string class_label(key_t ns, key_t klass) {
  std::string name = class_display_name(ns, klass);
  const std::string suffix = " Component";
  if (name.size() > suffix.size() && name.compare(name.size() - suffix.size(), suffix.size(), suffix) == 0)
    name.resize(name.size() - suffix.size());
  // A class registered without a DisplayName shows its key: "LightComponent".
  const std::string bare = "Component";
  if (name.size() > bare.size() && name.compare(name.size() - bare.size(), bare.size(), bare) == 0)
    name.resize(name.size() - bare.size());
  return name;
}

std::string field_label(const dynamic& owner, key_t field_key) {
  if (const field* f = owner.findField(field_key))
    if (const auto* dn = f->findAttribute<DisplayName>(); dn && !dn->name().empty())
      return dn->name();
  if (const field* cls = owner.findField(dynamic::CLASS); cls && cls->is<key_t>())
    if (auto proto = find_class_prototype("genie"_key, cls->as<key_t>()))
      if (const field* pf = proto->findField(field_key))
        if (const auto* dn = pf->findAttribute<DisplayName>(); dn && !dn->name().empty())
          return dn->name();
  auto name = lookup_registered_key_name(field_key.id);
  return name ? humanize_key(*name) : ("#" + std::to_string(field_key.id));
}

std::string file_name_of(const std::string& path) {
  auto slash = path.find_last_of("/\\");
  return slash == std::string::npos ? path : path.substr(slash + 1);
}

} // namespace bdg::genie
