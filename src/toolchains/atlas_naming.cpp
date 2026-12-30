// MIT License © 2026 Binary Dice Games
/// @file atlas_naming.cpp
#include "src/toolchains/atlas_naming.hpp"

#include "src/math/direction_set.hpp"

#include <algorithm>
#include <cctype>
#include <stdexcept>

namespace bdg::genie::toolchains {

using namespace bdg::bison;

namespace {

/// The animation of numbered files that name none.
constexpr const char* kUnnamedAnimation = "default";

std::string to_lower(std::string s) {
  std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  return s;
}

std::string escaped(char c) {
  static const std::string kSpecial = "\\^$.|?*+()[]{}";
  return kSpecial.find(c) == std::string::npos ? std::string{c} : std::string{"\\"} + c;
}

/// @p f as a list of strings; a single string is one of one.
std::vector<std::string> read_strings(const field& f, const std::string& what) {
  if (f.is<std::string>())
    return {f.as<std::string>()};
  std::vector<std::string> out;
  const dynamic* list = f.is<dynamic_ptr>() ? f.as<dynamic_ptr>().get() : nullptr;
  for (size_t i = 0; list && i < list->size(); ++i) {
    const field& entry = (*list)[i];
    if (!entry.is<std::string>())
      throw std::runtime_error("\"" + what + "\" must hold strings");
    out.push_back(entry.as<std::string>());
  }
  if (out.empty())
    throw std::runtime_error("\"" + what + "\" must hold strings");
  return out;
}

} // namespace

atlas_naming::atlas_naming(const dynamic_ptr& meta, std::string output_name) : output_name_(std::move(output_name)) {
  if (!meta)
    return;
  if (const field* f = meta->findField("direction_names"_key)) {
    const std::vector<std::string> names = read_strings(*f, "direction_names");
    if (names.size() != 4 && names.size() != 8 && names.size() != 16)
      throw std::runtime_error("\"direction_names\" must hold 4, 8 or 16 names, from down over right, up and left");
    for (size_t i = 0; i < names.size(); ++i) {
      if (names[i].empty())
        continue;
      const std::string name = to_lower(names[i]);
      for (const auto& [other, canonical] : directions_)
        if (other == name)
          throw std::runtime_error("\"direction_names\" has \"" + names[i] + "\" twice");
      directions_.emplace_back(name, kDirectionNames[i * kDirectionNames.size() / names.size()]);
    }
    if (directions_.empty())
      throw std::runtime_error("\"direction_names\" names no direction");
    std::stable_sort(directions_.begin(), directions_.end(), [](const auto& a, const auto& b) {
      return a.first.size() > b.first.size();
    });
  }
  if (const field* f = meta->findField("name_pattern"_key))
    for (const std::string& text : read_strings(*f, "name_pattern"))
      patterns_.push_back(compile(text));
}

atlas_naming::pattern atlas_naming::compile(const std::string& text) const {
  const auto fail = [&](const std::string& why) {
    throw std::runtime_error("\"name_pattern\" \"" + text + "\": " + why);
  };
  pattern out;
  std::string regex;
  int open = 0;
  for (size_t i = 0; i < text.size(); ++i) {
    const char c = text[i];
    if (c == '[') {
      regex += "(?:";
      ++open;
    } else if (c == ']') {
      if (--open < 0)
        fail("\"]\" without \"[\"");
      regex += ")?";
    } else if (c == '}') {
      fail("\"}\" without \"{\"");
    } else if (c == '{') {
      const size_t end = text.find('}', i);
      if (end == std::string::npos)
        fail("\"{\" without \"}\"");
      const std::string name = text.substr(i + 1, end - i - 1);
      i = end;
      part p{};
      if (name == "name" || name == "animation") {
        p = name == "name" ? part::name : part::animation;
        regex += "(.+?)";
      } else if (name == "direction") {
        p = part::direction;
        std::vector<std::string> names;
        for (const auto& [file, canonical] : directions_)
          names.push_back(file);
        if (names.empty())
          names.assign(kDirectionNames.begin(), kDirectionNames.end());
        std::stable_sort(
            names.begin(), names.end(), [](const std::string& a, const std::string& b) { return a.size() > b.size(); });
        regex += "(";
        for (size_t n = 0; n < names.size(); ++n) {
          regex += n ? "|" : "";
          for (const char letter : names[n])
            regex += escaped(letter);
        }
        regex += ")";
      } else if (name == "frame") {
        p = part::frame;
        regex += "([0-9]{1,9})";
      } else if (name == "channel") {
        p = part::channel;
        regex += "(color|albedo|normal|depth)";
      } else {
        fail("unknown part {" + name + "}; there are {name}, {animation}, {direction}, {frame} and {channel}");
      }
      if (std::find(out.parts.begin(), out.parts.end(), p) != out.parts.end())
        fail("{" + name + "} is there twice");
      out.parts.push_back(p);
    } else {
      regex += escaped(c);
    }
  }
  if (open != 0)
    fail("\"[\" without \"]\"");
  if (out.parts.empty())
    fail("it has no {name} or other part");
  out.regex = std::regex(regex, std::regex::ECMAScript | std::regex::icase);
  return out;
}

std::string atlas_naming::canonical_direction(const std::string& name) const {
  const std::string lower = to_lower(name);
  if (directions_.empty())
    return lower; // one of kDirectionNames, as matched
  for (const auto& [file, canonical] : directions_)
    if (file == lower)
      return canonical;
  return {};
}

std::optional<parsed_atlas_image_name> atlas_naming::parse(const std::string& file_stem) const {
  if (patterns_.empty()) {
    auto parsed = parse_atlas_image_name(file_stem);
    if (!parsed)
      return parsed;
    // The convention's direction, a "-<name>" ending, may have other names.
    std::string& directed = parsed->anim_name.empty() ? parsed->base_name : parsed->anim_name;
    const std::string lower = to_lower(directed);
    for (const auto& [file, canonical] : directions_) {
      if (lower.size() <= file.size() + 1 || !lower.ends_with("-" + file))
        continue;
      directed = directed.substr(0, directed.size() - file.size()) + canonical;
      break;
    }
    return parsed;
  }
  for (const pattern& p : patterns_) {
    std::smatch match;
    if (!std::regex_match(file_stem, match, p.regex))
      continue;
    parsed_atlas_image_name out;
    out.base_name = output_name_;
    std::string direction;
    for (size_t i = 0; i < p.parts.size(); ++i) {
      if (!match[i + 1].matched)
        continue;
      const std::string text = match[i + 1].str();
      switch (p.parts[i]) {
        case part::name:
          out.base_name = text;
          break;
        case part::animation:
          out.anim_name = text;
          break;
        case part::direction:
          direction = canonical_direction(text);
          break;
        case part::frame:
          out.frame = std::stoi(text);
          break;
        case part::channel: {
          const std::string channel = to_lower(text);
          out.channel = channel == "normal" ? atlas_channel::Normal
              : channel == "depth"          ? atlas_channel::Depth
                                            : atlas_channel::Albedo;
          break;
        }
      }
    }
    if (out.anim_name.empty() && out.frame >= 0)
      out.anim_name = kUnnamedAnimation;
    if (!direction.empty()) {
      out.direction_set = out.anim_name.empty() ? out.base_name : out.base_name + "_" + out.anim_name;
      (out.anim_name.empty() ? out.base_name : out.anim_name) += "-" + direction;
    }
    return out;
  }
  return std::nullopt;
}

} // namespace bdg::genie::toolchains
