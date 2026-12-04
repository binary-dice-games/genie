// MIT License © 2026 Binary Dice Games
/**
 * @file net_attributes.hpp
 * @brief bison attributes that select which fields networking replicates
 *        (spec/39_networking/DESIGN.md section 8.1).
 *
 *  - `Replicated` on a field registration: the field is replicated by
 *    default when its component sits on a networked object.
 *  - `Interpolated` implies `Replicated`; non-authority apps display the
 *    value through the interpolator (DESIGN section 11). Only `float` and
 *    float vector fields may carry it: `check_net_attributes()` rejects any
 *    other type.
 *
 * Plain genie-side `bison::attribute` subclasses, like `Scriptable`.
 */
#pragma once

#include "src/bison/bison_object.hpp"

#include <string>

namespace bdg::genie {

/// @brief Replicate this field by default (DESIGN 8.1).
class Replicated : public bison::attribute {
 public:
  Replicated() = default;
};

/// @brief Replicated and displayed through the interpolator (DESIGN 11).
class Interpolated : public bison::attribute {
 public:
  Interpolated() = default;
};

/// @brief Whether @p f carries `Replicated` or `Interpolated`.
inline bool is_replicated_field(const bison::field& f) {
  return f.findAttribute<Replicated>() != nullptr || f.findAttribute<Interpolated>() != nullptr;
}

/**
 * @brief Validate every registered class of namespace @p ns: `Interpolated`
 *        only on `float` or `std::vector<float>` fields.
 * @throws std::invalid_argument naming the first offending class and field.
 *
 * Called at the end of `register_engine_classes()`, so a bad registration
 * fails at startup (PLAN step 1).
 */
void check_net_attributes(bison::key_t ns);

} // namespace bdg::genie
