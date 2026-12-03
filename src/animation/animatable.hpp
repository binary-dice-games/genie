// MIT License © 2026 Binary Dice Games
/**
 * @file animatable.hpp
 * @brief What a property animation can drive, decided by reflection, and how
 *        it writes a value (spec/37_animation_system/DESIGN.md section 3).
 *
 * The runtime binder and the editor both use these, so a new component needs
 * no animation code.
 */
#pragma once

#include "src/animation/animation_data.hpp"
#include "src/bison/bison_object.hpp"

#include <optional>
#include <vector>

namespace bdg::genie {

class component;
class object;

/// @brief Opts a `Hidden` field into animation.
class Animatable : public bison::attribute {
 public:
  Animatable() = default;
};

/// @brief Excludes a field, or a whole class (on `dynamic::CLASS`), from
///        animation.
class NotAnimatable : public bison::attribute {
 public:
  NotAnimatable() = default;
};

/// @brief The track type that can hold @p value, or nullopt for a type no
///        track holds. An enum `int32_t` is a `Key` (it never interpolates).
std::optional<anim_type> anim_type_of(const bison::field& value);

/// @brief One animatable field of a class.
struct animatable_field {
  bison::key_t key;
  anim_type type;
  const bison::field* proto = nullptr; ///< Prototype field (with attributes).
};

/**
 * @brief The animatable fields of @p target (an object or a component),
 *        walking its class chain, in `Order` then declaration order.
 */
std::vector<animatable_field> animatable_fields(const bison::dynamic& target);

/// @brief The entry of animatable_fields() for @p key, or nullopt.
std::optional<animatable_field> find_animatable_field(
    const bison::dynamic& target,
    bison::key_t key);

/**
 * @brief Write @p value to field @p key of @p comp (or of @p obj itself when
 *        @p comp is null) the way the engine does: through the field's
 *        `ScriptSetter` or `AssetRef` setter method when it has one, else a
 *        field write; then marks the object's culling cells dirty.
 * @return false if the field is not animatable.
 */
bool write_animated_field(
    object& obj,
    component* comp,
    bison::key_t key,
    const bison::field& value);

} // namespace bdg::genie
