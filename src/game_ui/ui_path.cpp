// MIT License © 2026 Binary Dice Games
/// @file ui_path.cpp
/// @brief Implementation of the UI object paths and value conversion.
#include "src/game_ui/ui_path.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/object.hpp"
#include "src/scene/scene.hpp"
#include "src/scene/sketch_layer.hpp"

#include <algorithm>
#include <sstream>
#include <stdexcept>
#include <vector>

namespace bdg::genie {

using namespace bdg::bison;
using bison::key_t;

namespace {

std::vector<std::string> split_path(const std::string& path) {
  std::vector<std::string> out;
  std::stringstream ss(path);
  std::string part;
  while (std::getline(ss, part, '/'))
    if (!part.empty())
      out.push_back(part);
  return out;
}

object* parent_of(const object& obj) {
  auto ud = std::dynamic_pointer_cast<object_parent>(obj.getUserdata());
  return ud ? ud->parent : nullptr;
}

/// The child of @p owner's @p collection named @p name (lowest
/// "sibling_order" among same-named siblings).
object* child_named(const dynamic& owner, key_t collection, const std::string& name) {
  object* best = nullptr;
  int32_t best_order = 0;
  key_t best_key{};
  if (auto* coll = owner.findField<dynamic_ptr>(collection); coll && *coll) {
    (*coll)->forEachChild<object>([&](key_t key, object& child) {
      if (child.get_as<std::string>("name"_key, std::string{}) != name)
        return;
      const int32_t order = child.get_as<int32_t>("sibling_order"_key, 0);
      if (!best || order < best_order || (order == best_order && key.id < best_key.id)) {
        best = &child;
        best_order = order;
        best_key = key;
      }
    });
  }
  return best;
}

} // namespace

object* resolve_ui_path(scene& sc, object& from, const std::string& path) {
  const auto parts = split_path(path);
  object* current = &from;
  std::size_t i = 0;
  if (!path.empty() && path[0] == '/') {
    if (parts.size() < 2)
      return nullptr;
    layer* found = nullptr;
    sc.for_each_layer_ordered([&](key_t k, layer& lyr) {
      if (!found && k.id == key_t{parts[0]}.id)
        found = &lyr;
    });
    // A renamed layer keeps its key: match its name too.
    sc.for_each_layer_ordered([&](key_t k, layer& lyr) {
      if (!found && layer_display_name(lyr, k) == parts[0])
        found = &lyr;
    });
    if (!found)
      return nullptr;
    current = child_named(*found, "objects"_key, parts[1]);
    i = 2;
  }
  for (; current && i < parts.size(); ++i) {
    if (parts[i] == ".")
      continue;
    current = parts[i] == ".." ? parent_of(*current) : child_named(*current, "children"_key, parts[i]);
  }
  return current;
}

bool assign_converted(field& dst, const field& src) {
  auto fail = [&]() -> bool { throw std::runtime_error("value does not fit the field's type"); };
  try {
    if (dst.is<std::monostate>()) {
      static_cast<field_base&>(dst) = static_cast<const field_base&>(src);
      return true;
    }
    if (dst.is<bool>()) {
      bool v = false;
      if (src.is<std::string>()) {
        const auto& s = src.as<std::string>();
        if (s != "true" && s != "false")
          return fail();
        v = s == "true";
      } else {
        v = src.get_as<bool>();
      }
      if (dst.as<bool>() == v)
        return false;
      dst = v;
      return true;
    }
    if (dst.is<int32_t>()) {
      const int32_t v = src.get_as<int32_t>();
      if (dst.as<int32_t>() == v)
        return false;
      dst = v;
      return true;
    }
    if (dst.is<float>()) {
      const float v = src.get_as<float>();
      if (dst.as<float>() == v)
        return false;
      dst = v;
      return true;
    }
    if (dst.is<std::string>()) {
      const std::string v = src.get_as<std::string>();
      if (dst.as<std::string>() == v)
        return false;
      dst = v;
      return true;
    }
    if (dst.is<key_t>()) {
      key_t v{};
      if (src.is<key_t>()) {
        v = src.as<key_t>();
      } else if (src.is<std::string>()) {
        const auto& s = src.as<std::string>();
        register_key_name(hash(s.c_str()), s);
        v = key_t{s};
      } else {
        return fail();
      }
      if (dst.as<key_t>().id == v.id)
        return false;
      dst = v;
      return true;
    }
  } catch (const std::invalid_argument&) {
    return fail();
  } catch (const std::out_of_range&) {
    return fail();
  }
  return fail();
}

} // namespace bdg::genie
