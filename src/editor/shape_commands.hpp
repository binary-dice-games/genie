// MIT License © 2026 Binary Dice Games
/**
 * @file shape_commands.hpp
 * @brief Undoable edits of a component's shape, for the gizmo and the
 *        Inspector (spec/74_shapes/DESIGN.md section 5).
 */
#pragma once

#include "src/editor/editor_manager.hpp"
#include "src/scene/shape_fields.hpp"

#include <string>

namespace bdg::genie {

class context;

/// @brief Sets the shape fields of @p comp without an undo step.
void write_shape(shaped_component& comp, const shape_params& params);

/**
 * @brief Changes the shape of component @p klass of @p target from @p from to
 *        @p to as one undo step labelled @p label.
 *
 * The component may already show @p to (a drag): undo goes back to @p from.
 * @return Whether anything changed.
 */
bool edit_shape(
    context& gs,
    const object_ref& target,
    bison::key_t klass,
    const shape_params& from,
    const shape_params& to,
    const std::string& label);

/// @brief The kind @p fields offers that stands in best for @p kind: itself,
///        else an area for an area and a path for a path; `none` if nothing
///        does.
shape_kind fitting_kind(const ShapeFields& fields, shape_kind kind);

} // namespace bdg::genie
