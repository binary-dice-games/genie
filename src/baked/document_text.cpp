// MIT License © 2026 Binary Dice Games
/// @file document_text.cpp
/// @brief Implementation of the scene and prefab source writer.
#include "src/baked/document_text.hpp"

#include <algorithm>

namespace bdg::genie::baked {

namespace {

using nlohmann::json;

void new_line(std::string& out, int indent) {
  out += '\n';
  out.append(static_cast<std::size_t>(indent) * 2, ' ');
}

void write_numbers(std::string& out, const json& numbers, int indent) {
  const bool one_line = numbers.size() <= kNumbersPerLine;
  out += '[';
  for (std::size_t i = 0; i < numbers.size(); ++i) {
    if (i > 0)
      out += ',';
    if (!one_line && i % kNumbersPerLine == 0)
      new_line(out, indent + 1);
    else if (i > 0)
      out += ' ';
    out += numbers[i].dump();
  }
  if (!one_line)
    new_line(out, indent);
  out += ']';
}

void write_value(std::string& out, const json& value, int indent) {
  if (!value.is_structured() || value.empty()) {
    out += value.dump();
    return;
  }
  if (value.is_array() && std::all_of(value.begin(), value.end(), [](const json& v) { return v.is_number(); })) {
    write_numbers(out, value, indent);
    return;
  }
  const bool object = value.is_object();
  if (object && value.size() == 1 && value.begin().key() == "$ints" && value.begin()->is_string()) {
    out += "{\"$ints\": " + value.begin()->dump() + '}'; // a tilemap has hundreds
    return;
  }
  out += object ? '{' : '[';
  bool first = true;
  for (const auto& entry : value.items()) {
    if (!first)
      out += ',';
    first = false;
    new_line(out, indent + 1);
    if (object)
      out += json(entry.key()).dump() + ": ";
    write_value(out, entry.value(), indent + 1);
  }
  new_line(out, indent);
  out += object ? '}' : ']';
}

} // namespace

std::string document_text(const json& doc) {
  std::string out;
  write_value(out, doc, 0);
  out += '\n';
  return out;
}

} // namespace bdg::genie::baked
