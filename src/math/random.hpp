// MIT License © 2026 Binary Dice Games
/**
 * @file random.hpp
 * @brief Small seeded PRNG for sampling gameplay "value + variance" ranges
 *        (e.g. a particle's spawn life/size/speed) deterministically and
 *        reproducibly.
 */
#pragma once

#include "src/math/vec2.hpp"

#include <algorithm>
#include <cstdint>
#include <random>

namespace bdg::genie {

/**
 * @brief A small, seedable uniform-float generator wrapping `std::mt19937`.
 *
 * Deliberately minimal -- genie has no existing random-number utility
 * (`spec/19_particles/DESIGN.md`'s "Motivation & scope" section notes this was
 * greenfield). Callers that need deterministic, reproducible output (e.g.
 * `particle_manager`'s tests, which drive simulation exclusively through
 * `debug_step()`) should construct with an explicit seed and never reseed
 * mid-sequence; two `seeded_rng`s constructed with the same seed produce the
 * identical sequence of `next_float()`/`next()` calls.
 */
class seeded_rng {
 public:
  /// @brief Default-constructs with a fixed seed (0) -- convenient for
  ///        default-member-initializing a container of these before the
  ///        real per-instance seed is known (see
  ///        `particle_manager::emitter_track::rng`, reseeded once on first
  ///        use via `operator=`).
  seeded_rng() : engine_(0) {}

  explicit seeded_rng(uint32_t seed) : engine_(seed) {}

  /// @brief A uniformly distributed float in `[min, max]`. If `min > max`
  ///        (a misconfigured range field), the two are swapped rather than
  ///        producing undefined behavior.
  float next_float(float min, float max) {
    if (min > max)
      std::swap(min, max);
    return std::uniform_real_distribution<float>(min, max)(engine_);
  }

  /// @brief Convenience overload reading `(min, max)` from a `vec2` --
  ///        matches how a "value + variance" bison field is packed via
  ///        `vec2_field_view` (see `spec/19_particles/DESIGN.md`).
  float next(const vec2& min_max) { return next_float(min_max.x, min_max.y); }

 private:
  std::mt19937 engine_;
};

} // namespace bdg::genie
