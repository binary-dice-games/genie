// MIT License © 2026 Binary Dice Games
/**
 * @file baked_tree.hpp
 * @brief Helpers the per-type encoders share to build and read a baked
 *        payload tree (spec/40_binary_baked_assets/DESIGN.md "Constraints
 *        from bison serialization"): indexed lists of records, string lists,
 *        strict typed reads that throw on a malformed tree.
 */
#pragma once

#include "src/baked/baked_file.hpp"

#include <string>
#include <utility>
#include <vector>

namespace bdg::genie::baked {

/// @brief A new classless node.
inline bison::dynamic_ptr node() {
  return bison::dynamic_ptr{bison::key_t{0U}, {}};
}

/// @brief Key of item @p i of an indexed list (`"i<i>"`).
inline bison::key_t item_key(size_t i) {
  const std::string name = "i" + std::to_string(i);
  return bison::key_t{name.c_str()};
}

/// @brief Thrown by the read helpers; decode() turns it into a baked_error
///        naming the type.
[[noreturn]] inline void malformed(const std::string& what) {
  throw std::runtime_error("malformed " + what);
}

/// @brief An indexed list: items `i0..i<n-1>` plus `count`.
template <typename T, typename Convert>
bison::dynamic_ptr make_list(const std::vector<T>& items, Convert&& convert) {
  auto list = node();
  for (size_t i = 0; i < items.size(); ++i)
    (*list)[item_key(i)] = convert(items[i]);
  (*list)[bison::key_t{"count"}] = static_cast<int32_t>(items.size());
  return list;
}

/// @brief A string list as an indexed node (bison has no vector<string>).
inline bison::dynamic_ptr make_string_list(const std::vector<std::string>& items) {
  return make_list(items, [](const std::string& s) { return bison::field{s}; });
}

/// @brief The field @p key of @p d, or throw.
inline const bison::field& required(const bison::dynamic& d, bison::key_t key, const char* name) {
  const bison::field* f = d.findField(key);
  if (!f)
    malformed(std::string{"tree: missing \""} + name + "\"");
  return *f;
}

/// @brief Field @p name of @p d as exactly @p T, or throw.
template <typename T>
T get(const bison::dynamic& d, const char* name) {
  const bison::field& f = required(d, bison::key_t{name}, name);
  if (!f.is<T>())
    malformed(std::string{"tree: wrong type of \""} + name + "\"");
  return f.as<T>();
}

/// @brief Field @p name of @p d as exactly @p T, @p fallback if absent; throws
///        on a field of another type.
template <typename T>
T get_or(const bison::dynamic& d, const char* name, T fallback) {
  const bison::field* f = d.findField(bison::key_t{name});
  if (!f)
    return fallback;
  if (!f->is<T>())
    malformed(std::string{"tree: wrong type of \""} + name + "\"");
  return f->as<T>();
}

/// @brief The non-null node field @p name of @p d, or throw.
inline const bison::dynamic& child(const bison::dynamic& d, const char* name) {
  const bison::field& f = required(d, bison::key_t{name}, name);
  if (!f.is<bison::dynamic_ptr>() || !f.as<bison::dynamic_ptr>())
    malformed(std::string{"tree: \""} + name + "\" is not a node");
  return *f.as<bison::dynamic_ptr>();
}

/// @brief Visit every item node of the indexed list @p name of @p d.
template <typename Visit>
void read_list(const bison::dynamic& d, const char* name, Visit&& visit) {
  const bison::dynamic& list = child(d, name);
  const int32_t count = get<int32_t>(list, "count");
  if (count < 0)
    malformed("tree: negative count");
  for (int32_t i = 0; i < count; ++i) {
    const bison::field* item = list.findField(item_key(static_cast<size_t>(i)));
    if (!item || !item->is<bison::dynamic_ptr>() || !item->as<bison::dynamic_ptr>())
      malformed(std::string{"tree: bad item of \""} + name + "\"");
    visit(*item->as<bison::dynamic_ptr>());
  }
}

/// @brief The string list @p name of @p d (make_string_list()'s inverse).
inline std::vector<std::string> read_string_list(const bison::dynamic& d, const char* name) {
  const bison::dynamic& list = child(d, name);
  const int32_t count = get<int32_t>(list, "count");
  if (count < 0)
    malformed("tree: negative count");
  std::vector<std::string> out;
  for (int32_t i = 0; i < count; ++i) {
    const bison::field* item = list.findField(item_key(static_cast<size_t>(i)));
    if (!item || !item->is<std::string>())
      malformed(std::string{"tree: bad item of \""} + name + "\"");
    out.push_back(item->as<std::string>());
  }
  return out;
}

/**
 * @brief Read the container and run @p decode on its payload; any failure
 *        (container or tree) becomes a baked_error naming the type.
 */
template <typename Decode>
auto decode(const format& fmt, const uint8_t* bytes, size_t size, Decode&& decode_fn) {
  const bison::dynamic root = read(fmt, bytes, size);
  try {
    return decode_fn(root);
  } catch (const baked_error&) {
    throw;
  } catch (const std::exception& e) {
    throw baked_error(std::string{fmt.what} + ": " + e.what() + " (rebuild the assets)");
  }
}

} // namespace bdg::genie::baked
