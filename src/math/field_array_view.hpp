// MIT License © 2026 Binary Dice Games
/**
 * @file field_array_view.hpp
 * @brief Zero-copy view of a bison::dynamic float-array field as an array
 *        of vec2, rect, or transform2d.
 */
#pragma once

#include <cstddef>
#include <span>
#include <type_traits>
#include <vector>

#include "src/bison/bison_object.hpp"
#include "src/math/curve.hpp"
#include "src/math/rect.hpp"
#include "src/math/transform2d.hpp"
#include "src/math/vec2.hpp"

namespace bdg::genie {

namespace detail {

/// @brief `T` is a standard-layout, padding-free struct of `float`s, so a
/// `std::vector<float>` of the right size can be reinterpreted as `T*`
/// without a copy. Matches `vec2`, `rect`, and `transform2d`.
template <typename T>
concept float_packed_type = std::is_standard_layout_v<T> &&
    alignof(T) == alignof(float) && sizeof(T) % sizeof(float) == 0;

} // namespace detail

/**
 * @brief Mutable, zero-copy view of a `bison::field` holding a
 * `std::vector<float>`, reinterpreted as an array of `T`.
 *
 * `bison::dynamic` has no native `vec2`/`rect`/`transform2d` field type --
 * only flat numeric arrays (`std::vector<float>`). Every genie math type is
 * a standard-layout struct of `float`s with no padding, the same layout
 * genie's SIMD batch helpers already reinterpret-cast to/from raw `float*`
 * (see e.g. vec2.hpp's `add_batch`), so viewing the backing float vector as
 * `T*` is safe and needs no copy.
 *
 * Binds to `f` on construction, coercing an unset field to an empty
 * `std::vector<float>` (via `field::as`). The view stores a reference to
 * that vector's storage, so it stays valid only as long as `f`'s
 * `std::vector<float>` isn't reallocated through some other path while the
 * view is alive -- `resize`/`push_back` through the view itself are fine.
 */
template <typename T>
  requires detail::float_packed_type<T>
class field_array_view {
 public:
  static constexpr std::size_t kFloatsPerElement = sizeof(T) / sizeof(float);

  explicit field_array_view(bison::field& f) : floats_(f.as<std::vector<float>>()) {}

  std::size_t size() const { return floats_.size() / kFloatsPerElement; }
  bool empty() const { return floats_.empty(); }

  T& operator[](std::size_t i) { return span()[i]; }
  const T& operator[](std::size_t i) const { return span()[i]; }

  /// @brief Grows or shrinks the array to `count` elements; new elements
  /// are zero-initialized, matching `std::vector::resize`.
  void resize(std::size_t count) { floats_.resize(count * kFloatsPerElement, 0.0f); }

  void push_back(const T& value) {
    const float* src = reinterpret_cast<const float*>(&value);
    floats_.insert(floats_.end(), src, src + kFloatsPerElement);
  }

  std::span<T> span() { return {reinterpret_cast<T*>(floats_.data()), size()}; }
  std::span<const T> span() const {
    return {reinterpret_cast<const T*>(floats_.data()), size()};
  }

  auto begin() { return span().begin(); }
  auto end() { return span().end(); }
  auto begin() const { return span().begin(); }
  auto end() const { return span().end(); }

 private:
  std::vector<float>& floats_;
};

/// @brief Read-only view of `f`'s float-array field as `std::span<const T>`,
/// for call sites that only need to read an already-populated array (e.g.
/// from a `const bison::dynamic&`) without binding a mutable
/// `field_array_view`. Throws `std::runtime_error` (via `field::as`) if `f`
/// does not already hold a `std::vector<float>`.
template <typename T>
  requires detail::float_packed_type<T>
std::span<const T> as_array(const bison::field& f) {
  const auto& floats = f.as<std::vector<float>>();
  return {reinterpret_cast<const T*>(floats.data()),
          floats.size() / field_array_view<T>::kFloatsPerElement};
}

using vec2_array_view = field_array_view<vec2>;
using rect_array_view = field_array_view<rect>;
using transform2d_array_view = field_array_view<transform2d>;
using color_curve_array_view = field_array_view<color_curve_key>;

} // namespace bdg::genie
