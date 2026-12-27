// MIT License © 2026 Binary Dice Games
/**
 * @file hash.hpp
 * @brief FNV-1a, the content hash behind genie's cache keys.
 */
#pragma once

#include <cstddef>
#include <cstdint>

namespace bdg::genie {

inline constexpr uint64_t kHashSeed = 1469598103934665603ull;
inline constexpr uint64_t kHashPrime = 1099511628211ull;

/// @brief Folds @p value into @p hash in one step (for integers and ids).
inline constexpr uint64_t hash_combine(uint64_t hash, uint64_t value) {
  return (hash ^ value) * kHashPrime;
}

/// @brief Folds @p size bytes at @p data into @p hash.
inline uint64_t hash_bytes(const void* data, size_t size, uint64_t hash = kHashSeed) {
  const auto* bytes = static_cast<const uint8_t*>(data);
  for (size_t i = 0; i < size; ++i)
    hash = hash_combine(hash, bytes[i]);
  return hash;
}

} // namespace bdg::genie
