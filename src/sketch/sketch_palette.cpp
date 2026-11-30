// MIT License © 2026 Binary Dice Games
/// @file sketch_palette.cpp
/// @brief Named sketch color palette (spec/32_sketch_layer/DESIGN.md 6.3).
#include "src/sketch/sketch_palette.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace bdg::genie {

namespace {

color4 rgb(int r, int g, int b) {
  return {r / 255.0f, g / 255.0f, b / 255.0f, 1.0f};
}

int to_byte(float v) {
  return std::clamp(static_cast<int>(std::lround(v * 255.0f)), 0, 255);
}

int hex_digit(char c) {
  if (c >= '0' && c <= '9')
    return c - '0';
  c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  if (c >= 'a' && c <= 'f')
    return 10 + c - 'a';
  return -1;
}

} // namespace

const std::vector<sketch_swatch>& sketch_palette() {
  static const std::vector<sketch_swatch> palette = {
      {"black", rgb(30, 30, 30)},
      {"gray", rgb(134, 142, 150)},
      {"red", rgb(224, 49, 49)},
      {"orange", rgb(247, 103, 7)},
      {"yellow", rgb(240, 180, 0)},
      {"green", rgb(47, 158, 68)},
      {"teal", rgb(18, 184, 134)},
      {"blue", rgb(25, 113, 194)},
      {"purple", rgb(112, 72, 232)},
      {"pink", rgb(214, 51, 132)},
  };
  return palette;
}

std::string sketch_color_name(const color4& c) {
  if (c.a <= 0.0f)
    return "none";
  const sketch_swatch* best = nullptr;
  float best_d = 1e9f;
  for (const auto& s : sketch_palette()) {
    float dr = s.color.r - c.r;
    float dg = s.color.g - c.g;
    float db = s.color.b - c.b;
    float d = dr * dr + dg * dg + db * db;
    if (d < best_d) {
      best_d = d;
      best = &s;
    }
  }
  return best->name;
}

std::string sketch_color_hex(const color4& c) {
  char buf[16];
  if (to_byte(c.a) == 255)
    std::snprintf(buf, sizeof(buf), "#%02x%02x%02x", to_byte(c.r), to_byte(c.g), to_byte(c.b));
  else
    std::snprintf(buf, sizeof(buf), "#%02x%02x%02x%02x", to_byte(c.r), to_byte(c.g), to_byte(c.b), to_byte(c.a));
  return buf;
}

bool sketch_parse_hex(std::string_view text, color4& out) {
  if (text.empty() || text[0] != '#')
    return false;
  text.remove_prefix(1);
  int v[8];
  std::size_t n = text.size();
  if (n != 3 && n != 6 && n != 8)
    return false;
  for (std::size_t i = 0; i < n; ++i) {
    v[i] = hex_digit(text[i]);
    if (v[i] < 0)
      return false;
  }
  int r, g, b, a = 255;
  if (n == 3) {
    r = v[0] * 17;
    g = v[1] * 17;
    b = v[2] * 17;
  } else {
    r = v[0] * 16 + v[1];
    g = v[2] * 16 + v[3];
    b = v[4] * 16 + v[5];
    if (n == 8)
      a = v[6] * 16 + v[7];
  }
  out = {r / 255.0f, g / 255.0f, b / 255.0f, a / 255.0f};
  return true;
}

bool sketch_color_by_name(std::string_view name, color4& out) {
  std::string lower(name);
  std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char c) { return std::tolower(c); });
  for (const auto& s : sketch_palette()) {
    if (lower == s.name) {
      out = s.color;
      return true;
    }
  }
  return false;
}

} // namespace bdg::genie
