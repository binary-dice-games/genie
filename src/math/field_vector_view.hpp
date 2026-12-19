// MIT License © 2026 Binary Dice Games
/**
 * @file field_vector_view.hpp
 * @brief Zero-copy view of a bison::dynamic float-array field as a single
 *        vec2/color3/color4 value.
 */
#pragma once

#include <cstddef>
#include <span>
#include <type_traits>
#include <vector>

#include "src/bison/bison_object.hpp"
#include "src/math/color.hpp"
#include "src/math/rect.hpp"
#include "src/math/vec2.hpp"

namespace bdg::genie {

namespace detail {

/// @brief `T` is a standard-layout, padding-free struct of `float`s, so a
/// `std::vector<float>` of the right size can be reinterpreted as `T*`
/// without a copy. Matches `vec2`, `color3`, and `color4`.
template <typename T>
concept vector_field_type = std::is_standard_layout_v<T> &&
    alignof(T) == alignof(float) && sizeof(T) % sizeof(float) == 0;

} // namespace detail

/**
 * @brief Mutable, zero-copy view of a `bison::field` holding a
 * `std::vector<float>`, reinterpreted as a single `T` value.
 *
 * The single-value counterpart to `field_array_view` (`field_array_view.hpp`)
 * over the same `std::vector<float>`-as-flat-numeric-field shape
 * `bison::dynamic` already exposes, just constrained to always hold exactly
 * `N = sizeof(T) / sizeof(float)` elements instead of a variable-length
 * list.
 *
 * Binds to `f` on construction, coercing an unset field to `N`
 * zero-initialized elements (via `field::as`) rather than leaving it empty
 * -- unlike an array field, a single vector field is never legitimately
 * "absent." The view stores a reference to that vector's storage, so it
 * stays valid only as long as `f`'s `std::vector<float>` isn't reallocated
 * through some other path while the view is alive.
 */
template <typename T>
  requires detail::vector_field_type<T>
class field_vector_view {
 public:
  static constexpr std::size_t kFloatCount = sizeof(T) / sizeof(float);

  explicit field_vector_view(bison::field& f)
      : floats_(f.as<std::vector<float>>(
            std::vector<float>(kFloatCount, 0.0f))) {}

  /// @brief Fixed-size mutable view of the field's underlying floats.
  std::span<float, kFloatCount> span() {
    return std::span<float, kFloatCount>(floats_.data(), kFloatCount);
  }

  /// @brief Fixed-size read-only view of the field's underlying floats.
  std::span<const float, kFloatCount> span() const {
    return std::span<const float, kFloatCount>(floats_.data(), kFloatCount);
  }

  /// @brief Read the field's current value as `T`.
  operator T() const { return *reinterpret_cast<const T*>(floats_.data()); }

  /// @brief Write `value` into the field's underlying floats.
  field_vector_view& operator=(const T& value) {
    *reinterpret_cast<T*>(floats_.data()) = value;
    return *this;
  }

 private:
  std::vector<float>& floats_;
};

/// @brief Read-only read of `f`'s float-array field as `T`, for call sites
/// that only have a `const bison::field&` (e.g. a `const bison::dynamic&`
/// render-path parameter) and so cannot bind a mutable `field_vector_view` --
/// the single-vector counterpart to `field_array_view.hpp`'s `as_array<T>()`.
/// Throws `std::runtime_error` (via `field::as`) if `f` does not already hold
/// a `std::vector<float>`; unlike `field_vector_view`'s constructor, an unset
/// field is not coerced to a zero value, since the field can't be written
/// back through a `const` reference.
template <typename T>
  requires detail::vector_field_type<T>
T as_vector(const bison::field& f) {
  return *reinterpret_cast<const T*>(f.as<std::vector<float>>().data());
}

using vec2_field_view = field_vector_view<vec2>;

/// @brief Read-only, type-tolerant read of a two-number field as `vec2`:
///        accepts a `std::vector<float>` or `std::vector<int32_t>` (what
///        `from_json` produces for an all-integer array such as `[0, 1]`)
///        of at least two elements (a longer one reads its first two).
///        Never writes the field.
/// @return @p fallback if @p f is null or holds anything else.
inline vec2 read_vec2_or(const bison::field* f, vec2 fallback) {
  if (f && f->is<std::vector<float>>()) {
    const auto& v = f->as<std::vector<float>>();
    // A longer vector reads its x, y: a pose position is [x, y, z]
    // (spec/56_scene_grid).
    if (v.size() >= 2)
      return {v[0], v[1]};
  } else if (f && f->is<std::vector<int32_t>>()) {
    const auto& v = f->as<std::vector<int32_t>>();
    if (v.size() == 2)
      return {static_cast<float>(v[0]), static_cast<float>(v[1])};
  }
  return fallback;
}
using color3_field_view = field_vector_view<color3>;
using color4_field_view = field_vector_view<color4>;
using rect_field_view = field_vector_view<rect>;

} // namespace bdg::genie
