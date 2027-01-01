// MIT License © 2026 Binary Dice Games
/**
 * @file texture_filter_field.hpp
 * @brief The `"texture_filter"` field that layers and the components that
 *        draw images share (spec/73_texture_filtering/DESIGN.md).
 */
#pragma once

#include "src/math/texture_filter.hpp"
#include "src/scene/component.hpp"

#include <optional>

namespace bdg::genie {

/// @brief Adds the field to the prototype @p proto, `"Inherit"` by default.
/// @param category,order  Where the Inspector shows it.
void add_texture_filter_field(bison::dynamic& proto, const char* category, int order);

/// @brief The filter @p self names; none for `"Inherit"`: as what is above it
///        says (component, layer, project, atlas).
std::optional<texture_filter> texture_filter_of(const bison::dynamic& self, bison::field_cache& cache);

} // namespace bdg::genie
