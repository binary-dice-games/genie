// MIT License © 2026 Binary Dice Games
/// @file editor_icons.cpp
/// @brief Implementation of editor_icons.hpp.
#include "src/editor/editor_icons.hpp"

#include "src/scene/component.hpp"
#include "src/scene/object.hpp"

#include "src/bison/bison_common.hpp"

#ifndef GENIE_PLAYER_ONLY
#include "genie_editor_icons.h"
#endif // GENIE_PLAYER_ONLY

#include <set>
#include <algorithm>
#include <fstream>
#include <iostream>
#include <iterator>
#include <map>
#include <string_view>
#include <system_error>

namespace bdg::genie {

using namespace bdg::bison;

std::string genie_icon(const std::string& stem) {
  return std::string(kGenieIconDir) + "/icons/" + stem + ".png";
}

std::string wish_icon(const std::string& stem) {
  return "res/icons/" + stem + ".png";
}

#ifndef GENIE_PLAYER_ONLY
void install_editor_icons(const std::filesystem::path& resource_dir) {
  namespace fs = std::filesystem;
  std::error_code ec;
  const fs::path dir = resource_dir / kGenieIconDir / "icons";
  fs::create_directories(dir, ec);
  if (ec) {
    std::cerr << "[genie] cannot create " << dir.string() << ": " << ec.message() << "\n";
    return;
  }
  for (std::size_t i = 0; i < genie_editor_icons_count; ++i) {
    const auto& entry = genie_editor_icons[i];
    const fs::path file = dir / entry.name;
    // The sandbox may be the project's own resource folder, holding the icons
    // of an earlier build: only an identical copy is kept.
    if (fs::exists(file, ec)) {
      std::ifstream in(file, std::ios::binary);
      const std::string old{std::istreambuf_iterator<char>(in), {}};
      in.close();
      if (old == std::string_view(reinterpret_cast<const char*>(entry.data), entry.size))
        continue;
      fs::permissions(file, fs::perms::owner_write, fs::perm_options::add, ec);
      fs::remove(file, ec);
    }
    std::ofstream out(file, std::ios::binary);
    if (!out) {
      std::cerr << "[genie] cannot write " << file.string() << "\n";
      continue;
    }
    out.write(reinterpret_cast<const char*>(entry.data), static_cast<std::streamsize>(entry.size));
    out.close();
    fs::permissions(file, fs::perms::owner_read | fs::perms::group_read | fs::perms::others_read, ec);
  }
}
#endif // GENIE_PLAYER_ONLY

dynamic_ptr find_class_prototype(key_t ns, key_t klass) {
  auto lp = dynamic::getRegistry().rlock();
  auto ns_it = lp->find(ns);
  if (ns_it == lp->end())
    return {};
  auto cls_it = ns_it->second.find(klass);
  return cls_it != ns_it->second.end() ? cls_it->second : dynamic_ptr{};
}

std::string class_display_name(key_t ns, key_t klass) {
  if (auto proto = find_class_prototype(ns, klass)) {
    if (const auto* dn = (*proto)[dynamic::CLASS].findAttribute<DisplayName>())
      if (!dn->name().empty())
        return dn->name();
  }
  auto name = lookup_registered_key_name(klass.id);
  return name ? *name : ("#" + std::to_string(klass.id));
}

namespace {

/// @brief The first `EditorIcon` on @p klass's PARENT chain, or null.
const EditorIcon* find_editor_icon(key_t ns, key_t klass) {
  // Bounded walk: a malformed registry can't loop forever.
  for (int depth = 0; depth < 32 && klass.id != 0; ++depth) {
    auto proto = find_class_prototype(ns, klass);
    if (!proto)
      return nullptr;
    if (const auto* icon = (*proto)[dynamic::CLASS].findAttribute<EditorIcon>())
      return icon; // prototypes live for the process: the pointer stays valid
    key_t parent = proto->as<key_t>(dynamic::PARENT);
    if (parent == klass)
      return nullptr;
    klass = parent;
  }
  return nullptr;
}

} // namespace

std::vector<std::string> viewport_icon_categories() {
  std::set<std::string> out;
  for (auto& [category, list] : classes_by_category("genie"_key, "Component"_key, false))
    for (auto& choice : list)
      if (auto proto = find_class_prototype("genie"_key, choice.klass))
        if (const auto* vi = (*proto)[dynamic::CLASS].findAttribute<ViewportIcon>())
          out.insert(vi->category());
  return {out.begin(), out.end()};
}

std::string class_icon(key_t ns, key_t klass, const std::string& fallback) {
  const auto* icon = find_editor_icon(ns, klass);
  return icon ? icon->path() : fallback;
}

std::string class_category(key_t ns, key_t klass, const std::string& fallback) {
  if (auto proto = find_class_prototype(ns, klass)) {
    if (const auto* cat = (*proto)[dynamic::CLASS].findAttribute<Category>())
      if (!cat->name().empty())
        return cat->name();
  }
  return fallback;
}

bool class_derives_from(key_t ns, key_t klass, key_t base) {
  for (int depth = 0; depth < 32 && klass.id != 0; ++depth) {
    if (klass == base)
      return true;
    auto proto = find_class_prototype(ns, klass);
    if (!proto)
      return false;
    key_t parent = proto->as<key_t>(dynamic::PARENT);
    if (parent == klass)
      return false;
    klass = parent;
  }
  return false;
}

std::string object_icon(const object& obj) {
  const key_t ns = "genie"_key;
  const key_t own = obj.as<key_t>(dynamic::CLASS);
  if (own != "Object"_key) {
    if (const auto* icon = find_editor_icon(ns, own))
      if (icon->path() != genie_icon("object"))
        return icon->path();
  }
  const EditorIcon* best = nullptr;
  auto* comps = obj.findField<dynamic_ptr>("components"_key);
  if (comps && *comps) {
    (*comps)->forEachChild<component>([&](key_t class_key, component&) {
      const auto* icon = find_editor_icon(ns, class_key);
      if (icon && icon->priority() > 0 && (!best || icon->priority() > best->priority()))
        best = icon;
    });
  }
  return best ? best->path() : genie_icon("object");
}

std::vector<std::pair<std::string, std::vector<class_choice>>> classes_by_category(
    key_t ns,
    key_t base,
    bool include_base) {
  std::vector<key_t> klasses;
  {
    auto lp = dynamic::getRegistry().rlock();
    auto ns_it = lp->find(ns);
    if (ns_it != lp->end())
      for (auto& [klass_key, proto] : ns_it->second)
        // A class whose class field is Hidden is engine-managed (e.g.
        // PrefabInstanceComponent): never offered in a picker.
        if (proto && !(*proto)[dynamic::CLASS].findAttribute<Hidden>())
          klasses.push_back(klass_key);
  }
  std::map<std::string, std::vector<class_choice>> groups;
  for (key_t klass : klasses) {
    if (!include_base && klass == base)
      continue;
    if (!class_derives_from(ns, klass, base))
      continue;
    groups[class_category(ns, klass)].push_back(
        class_choice{klass, class_display_name(ns, klass), class_icon(ns, klass)});
  }
  std::vector<std::pair<std::string, std::vector<class_choice>>> out;
  for (auto& [cat, list] : groups) {
    std::sort(list.begin(), list.end(), [](const auto& a, const auto& b) { return a.label < b.label; });
    out.emplace_back(cat, std::move(list));
  }
  return out;
}

} // namespace bdg::genie
