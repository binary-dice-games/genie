// MIT License © 2026 Binary Dice Games
/**
 * @file pch.hpp
 * @brief Precompiled header (GENIE_ENABLE_PCH): standard library and bison.
 *
 * Only for headers that rarely change: editing anything listed here rebuilds
 * every file that uses it. Sources must still include what they use.
 */
#pragma once

// M_PI on MSVC: must precede the first <cmath>, which this header includes.
#ifndef _USE_MATH_DEFINES
#define _USE_MATH_DEFINES
#endif

#include "src/bison/bison_object.hpp"
#include "src/bison/bison_sync.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>
