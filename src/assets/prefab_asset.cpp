// MIT License © 2026 Binary Dice Games
/// @file prefab_asset.cpp
/// @brief Implementation and registration of PrefabAsset.
#include "src/assets/prefab_asset.hpp"
#include "src/baked/baked_prefab.hpp"
#include "src/baked/document_text.hpp"
#include "src/packaging/vfs.hpp"
#include "src/editor/editor_icons.hpp"
#include "src/logging/genie_log.hpp"
#include "src/scene/object.hpp"
#include "src/scene/prefab_codec.hpp"
#include "src/scene/ref_param.hpp"
#include "src/scripting/script_attributes.hpp"

#include <cstdint>
#include <cstdio>
#include <fstream>
#include <iterator>

namespace bdg::genie {

using namespace bdg::bison;

namespace {

/// Upper bound on a .prefab file, mirroring script_asset's source cap.
constexpr std::uintmax_t kMaxPrefabBytes = 16U * 1024U * 1024U;

} // namespace

std::string prefab_content_hash(const std::string& text) {
  std::uint64_t h = 0xcbf29ce484222325ULL;
  for (unsigned char c : text) {
    h ^= c;
    h *= 0x00000100000001b3ULL;
  }
  char buf[20];
  std::snprintf(buf, sizeof buf, "%016llx", static_cast<unsigned long long>(h));
  return buf;
}

bool prefab_asset::load_contents(const std::filesystem::path& resolved_path) {
  auto reader = vfs::open(resolved_path);
  if (!reader || reader->size() > kMaxPrefabBytes)
    return false;
  std::string bytes(static_cast<std::size_t>(reader->size()), '\0');
  if (reader->read(bytes.data(), bytes.size()) != bytes.size())
    return false;
  if (!set_baked(bytes)) {
    log_error(kLogAssets, "invalid prefab: " + resolved_path.string());
    return false;
  }
  return true;
}

bool prefab_asset::set_baked(const std::string& bytes) {
  std::shared_ptr<object> parsed;
  std::string text;
  try {
    const auto doc = baked::decode_prefab(reinterpret_cast<const uint8_t*>(bytes.data()), bytes.size());
    parsed = from_prefab_json(doc);
    text = baked::document_text(doc);
  } catch (const std::exception& e) {
    log_error(kLogAssets, std::string("prefab: ") + e.what());
    return false;
  }
  const std::string rev = prefab_content_hash(bytes);
  {
    std::lock_guard lock(content_mutex_);
    root_ = std::move(parsed);
    text_ = std::move(text);
    baked_ = bytes;
    revision_ = rev;
  }
  (*this)["revision"_key] = rev;
  return true;
}

bool prefab_asset::set_text(const std::string& text) {
  std::vector<uint8_t> bytes;
  try {
    bytes = baked::encode_prefab(baked::prefab_document_from_text(text));
  } catch (const std::exception& e) {
    log_error(kLogAssets, e.what());
    return false;
  }
  return set_baked(std::string(bytes.begin(), bytes.end()));
}

std::shared_ptr<object> prefab_asset::root_copy() const {
  std::shared_ptr<const object> root;
  {
    std::lock_guard lock(content_mutex_);
    root = root_;
  }
  if (!root)
    return nullptr;
  auto copy = std::dynamic_pointer_cast<object>(
      std::shared_ptr<dynamic>(root->clone_ptr()));
  if (copy) {
    link_parents(*copy);
    relink_component_owners(*copy);
  }
  return copy;
}

std::string prefab_asset::text() const {
  std::lock_guard lock(content_mutex_);
  return text_;
}

std::string prefab_asset::baked() const {
  std::lock_guard lock(content_mutex_);
  return baked_;
}

std::string prefab_asset::revision() const {
  std::lock_guard lock(content_mutex_);
  return revision_;
}

void register_prefab_asset() {
  auto proto = dynamic_ptr{"PrefabAsset"_rkey, {}};
  proto->addField(
      "path"_rkey,
      field{
          std::string{""},
          attr<DisplayName>("Path"),
          attr<Description>("Resource-relative path of the .prefab file."),
          attr<Category>("Content"),
          attr<Required>()});
  proto->addField(
      "revision"_rkey,
      field{
          std::string{""},
          attr<DisplayName>("Revision"),
          attr<Description>(
              "Hex hash of the baked file; changes whenever the prefab changes."),
          attr<Category>("Content"),
          attr<ScriptReadOnly>()});
  proto->addMethod(
      "root"_rkey,
      method{
          [](dynamic& self, const dynamic&) -> dynamic {
            dynamic result;
            if (auto copy = static_cast<prefab_asset&>(self).root_copy())
              set_ref_result(
                  result,
                  "root"_key,
                  dynamic_ptr{std::static_pointer_cast<dynamic>(copy)});
            return result;
          },
          attr<DisplayName>("root"),
          attr<Description>(
              "A fresh deep copy of the prefab's object subtree (object ids 0), for "
              "inspection. Returns \"root\" (object), absent if not loaded.")});
  proto->addMethod(
      "get_text"_rkey,
      method{
          [](dynamic& self, const dynamic&) -> dynamic {
            dynamic result;
            result["text"_key] = static_cast<prefab_asset&>(self).text();
            return result;
          },
          attr<DisplayName>("get_text"),
          attr<Description>("Return the prefab as JSON source text, \"text\" (str).")});
  (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("Prefab Asset"));
  (*proto)[dynamic::CLASS].addAttribute(attr<EditorIcon>(genie_icon("prefab")));
  (*proto)[dynamic::CLASS].addAttribute(attr<Description>(
      "A saved object subtree (.prefab) that scenes instantiate and stay "
      "linked to (spec/24_prefabs)."));
  dynamic::addClass(
      "genie"_key,
      std::move(proto),
      "Asset"_key,
      dynamic::make_factory<prefab_asset>("genie"_key, "PrefabAsset"_key));
}

} // namespace bdg::genie
