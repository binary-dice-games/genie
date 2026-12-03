// MIT License © 2026 Binary Dice Games
/**
 * @file process_memory.hpp
 * @brief The process's resident memory, for the performance counters.
 */
#pragma once

#include <cstdint>

namespace bdg::genie::perf {

/// @brief Resident set size in bytes, or 0 where it cannot be read (wasm).
///        Cached: re-read at most every 500 ms.
uint64_t process_memory_bytes();

} // namespace bdg::genie::perf
