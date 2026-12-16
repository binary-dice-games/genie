// MIT License © 2026 Binary Dice Games
/**
 * @file ui_path.hpp
 * @brief Object paths and value conversion for UI bindings
 *        (spec/44_game_ui/DESIGN.md section 8.2).
 */
#pragma once

#include "src/bison/bison_object.hpp"

#include <string>

namespace bdg::genie {

class object;
class scene;

/**
 * @brief The object @p path names, starting at @p from.
 *
 * Empty or `"."` is @p from; `".."` steps to the parent; other segments
 * name children (same-named siblings: the lowest `"sibling_order"`). A path
 * starting with `/` starts at a layer of @p sc: `"/<layer>/<root>/<child>"`.
 *
 * @return The object, or null when a segment does not resolve.
 */
object* resolve_ui_path(scene& sc, object& from, const std::string& path);

/**
 * @brief Write @p src into @p dst converted to the type @p dst holds
 *        (`bool`, `int32_t`, `float`, `std::string`, `key_t`; an empty
 *        @p dst takes @p src as is).
 * @return True when @p dst changed.
 * @throws std::runtime_error when the value does not convert.
 */
bool assign_converted(bison::field& dst, const bison::field& src);

} // namespace bdg::genie
