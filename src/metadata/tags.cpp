// MIT License © 2026 Binary Dice Games
/// @file tags.cpp
#include "src/metadata/tags.hpp"

#include <algorithm>
#include <cctype>
#include <stdexcept>

namespace bdg::genie::metadata {

std::optional<std::string> normalize_tag(const std::string& raw) {
  std::string out;
  for (char c : raw) {
    unsigned char u = static_cast<unsigned char>(c);
    if (std::isspace(u)) {
      if (!out.empty() && out.back() != '-')
        out += '-';
      continue;
    }
    char l = static_cast<char>(std::tolower(u));
    if (std::isalnum(static_cast<unsigned char>(l)) || l == '_' || l == '-' || l == ':' || l == '/')
      out += l;
  }
  while (!out.empty() && out.back() == '-')
    out.pop_back();
  while (!out.empty() && out.front() == '-')
    out.erase(out.begin());
  if (out.empty())
    return std::nullopt;
  return out;
}

std::vector<std::string> normalize_tags(const std::vector<std::string>& raw, bool strict) {
  std::vector<std::string> out;
  for (const auto& r : raw) {
    auto n = normalize_tag(r);
    if (!n) {
      if (strict && !r.empty() && r.find_first_not_of(" \t") != std::string::npos)
        throw std::invalid_argument("invalid tag '" + r + "'");
      continue;
    }
    if (strict && n->size() > kMaxTagLength)
      throw std::invalid_argument("tag '" + r + "' is longer than 48 characters");
    if (n->size() > kMaxTagLength)
      n->resize(kMaxTagLength);
    if (std::find(out.begin(), out.end(), *n) != out.end())
      continue;
    if (out.size() >= kMaxTags) {
      if (strict)
        throw std::invalid_argument("more than 32 tags");
      break;
    }
    out.push_back(*n);
  }
  return out;
}

std::vector<std::string> split_tags(const std::string& csv) {
  std::vector<std::string> parts;
  std::string cur;
  for (char c : csv) {
    if (c == ',') {
      parts.push_back(cur);
      cur.clear();
    } else {
      cur += c;
    }
  }
  parts.push_back(cur);
  return normalize_tags(parts);
}

std::string join_tags(const std::vector<std::string>& tags) {
  std::string out;
  for (std::size_t i = 0; i < tags.size(); ++i)
    out += (i ? ", " : "") + tags[i];
  return out;
}

bool tag_matches(const std::string& tag, const std::string& pattern) {
  if (!pattern.empty() && pattern.back() == '*')
    return tag.compare(0, pattern.size() - 1, pattern, 0, pattern.size() - 1) == 0;
  return tag == pattern;
}

} // namespace bdg::genie::metadata
