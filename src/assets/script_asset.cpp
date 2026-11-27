// MIT License © 2026 Binary Dice Games
/// @file script_asset.cpp
/// @brief Registers the ScriptAsset prototype and implements source loading.
#include "src/assets/script_asset.hpp"
#include "src/editor/editor_icons.hpp"
#include "src/scripting/script_attributes.hpp"

#include <fstream>
#include <iterator>
#include <sstream>

namespace bdg::genie {

using namespace bdg::bison;

bool script_asset::valid_utf8(const std::string& text) {
  std::size_t i = 0;
  const std::size_t n = text.size();
  while (i < n) {
    auto c = static_cast<unsigned char>(text[i]);
    int len = c < 0x80     ? 1
        : (c >> 5) == 0x6  ? 2
        : (c >> 4) == 0xE  ? 3
        : (c >> 3) == 0x1E ? 4
                           : 0;
    if (len == 0 || i + len > n)
      return false;
    for (int k = 1; k < len; ++k) {
      if ((static_cast<unsigned char>(text[i + k]) >> 6) != 0x2)
        return false;
    }
    if (c == 0)
      return false; // embedded NUL would truncate the source
    i += static_cast<std::size_t>(len);
  }
  return true;
}

bool script_asset::load_contents(const std::filesystem::path& resolved_path) {
  std::error_code ec;
  auto size = std::filesystem::file_size(resolved_path, ec);
  if (ec || size > kMaxSourceBytes)
    return false;
  std::ifstream file(resolved_path, std::ios::binary);
  if (!file)
    return false;
  std::string text(
      (std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
  return set_source(std::move(text));
}

std::string script_asset::source() const {
  std::lock_guard lock(source_mutex_);
  return source_;
}

bool script_asset::set_source(std::string text) {
  if (text.size() > kMaxSourceBytes || !valid_utf8(text))
    return false;
  std::lock_guard lock(source_mutex_);
  source_ = std::move(text);
  as<int32_t>("revision"_key) = get_as<int32_t>("revision"_key, 0) + 1;
  return true;
}

int32_t script_asset::revision() const {
  return get_as<int32_t>("revision"_key, 0);
}

void register_script_asset() {
  auto proto = dynamic_ptr{"ScriptAsset"_rkey, {}};
  proto->addField(
      "path"_rkey,
      field{
          std::string{""},
          attr<DisplayName>("Path"),
          attr<Description>("Resource-relative path of the .py script source."),
          attr<Category>("Content"),
          attr<Required>()});
  proto->addField(
      "language"_rkey,
      field{
          key_t{"python"_rkey},
          attr<DisplayName>("Language"),
          attr<Description>(
              "Script language (only \"python\", run by the sandboxed PocketPy VM)."),
          attr<Category>("Content")});
  proto->addField(
      "revision"_rkey,
      field{
          int32_t{0},
          attr<DisplayName>("Revision"),
          attr<Description>(
              "Bumped whenever the source changes; scripts hot-reload on change."),
          attr<Category>("Content"),
          attr<ScriptReadOnly>()});
  proto->addMethod(
      "set_source"_rkey,
      method{
          [](dynamic& self, const dynamic& p) -> dynamic {
            dynamic result;
            result["ok"_key] = static_cast<script_asset&>(self).set_source(
                p.get_as<std::string>("source"_key));
            return result;
          },
          attr<DisplayName>("set_source"),
          attr<Description>(
              "Replace the script source in memory and bump \"revision\" (hot reload). "
              "Params: \"source\" (str). Returns \"ok\" (bool).")});
  proto->addMethod(
      "get_source"_rkey,
      method{
          [](dynamic& self, const dynamic&) -> dynamic {
            dynamic result;
            result["source"_key] = static_cast<script_asset&>(self).source();
            return result;
          },
          attr<DisplayName>("get_source"),
          attr<Description>(
              "Return the current script source as \"source\" (str).")});
  (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("Script Asset"));
  (*proto)[dynamic::CLASS].addAttribute(
      attr<EditorIcon>(wish_icon("document")));
  (*proto)[dynamic::CLASS].addAttribute(
      attr<Description>("A sandboxed Python game script (spec/23_scripting)."));
  dynamic::addClass(
      "genie"_key,
      std::move(proto),
      "Asset"_key,
      dynamic::make_factory<script_asset>("genie"_key, "ScriptAsset"_key));
}

} // namespace bdg::genie
