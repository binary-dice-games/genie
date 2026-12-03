// MIT License © 2026 Binary Dice Games
/**
 * @file animation_binding.hpp
 * @brief Binds an animation's tracks to a live object subtree by object names
 *        (spec/37_animation_system/DESIGN.md section 4). Shared by playback
 *        and the editor preview.
 */
#pragma once

#include "src/animation/animation_data.hpp"
#include "src/bison/bison_object.hpp"

#include <optional>
#include <string>
#include <tuple>
#include <vector>

namespace bdg::genie {

class component;
class object;

/// @brief A property's identity: object id, component key, field key.
using property_id = std::tuple<bison::hash_t, bison::hash_t, bison::hash_t>;

/// @brief One animatable property of a live object. Holds raw pointers: use
///        it only while the scene tree cannot change.
struct property_ref {
  object* obj = nullptr;
  component* comp = nullptr;    ///< Null for the object's own field.
  bison::key_t component_key{}; ///< 0 for the object's own field.
  bison::key_t field{};
  anim_type type = anim_type::Float; ///< The field's own type.
  bool angle = false;                ///< Radians: blends take the short way.

  property_id id() const;
  /// @brief The current value, or nullopt if it cannot be read.
  std::optional<anim_value> read() const;
  /// @brief Write @p value (converted to the field's type).
  /// @return false if the value does not fit the field.
  bool write(const anim_value& value) const;
};

struct bound_track {
  property_ref property;
  const anim_track* track = nullptr;
};

/// @brief The object @p path names below @p root (@p root for an empty path),
///        or null. Same-named siblings resolve to the lowest "sibling_order".
object* find_by_path(object& root, const std::vector<std::string>& path);

/**
 * @brief Resolve every track of @p clip below @p root. Tracks that cannot
 *        bind are skipped; a message for each goes to @p problems.
 */
std::vector<bound_track> bind_clip(object& root, const anim_clip& clip, std::vector<std::string>* problems);

/// @brief `"torso/head PoseComponent.rotation"`, for messages and the editor.
std::string describe_track(const anim_group& group, const std::string& field);

} // namespace bdg::genie
