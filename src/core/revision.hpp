// MIT License © 2026 Binary Dice Games
/**
 * @file revision.hpp
 * @brief Process-wide revision numbers, to tell loaded contents apart in a
 *        cache key without comparing them.
 */
#pragma once

#include <atomic>
#include <cstdint>

namespace bdg::genie {

/// @brief A number no earlier call returned. Any thread.
inline uint64_t next_revision() {
  static std::atomic<uint64_t> last{0};
  return ++last;
}

} // namespace bdg::genie
