// MIT License © 2026 Binary Dice Games
/**
 * @file file_hash.hpp
 * @brief FNV-1a hashes of files, shared by the bake cache and the import
 *        locks (spec/13_asset_toolchains, spec/65_import_pipeline section 5).
 */
#pragma once

#include <cstdint>
#include <filesystem>
#include <string>

namespace bdg::genie::toolchains {

/// @brief FNV-1a offset basis: the hash of nothing.
inline constexpr uint64_t kFnvBasis = 1469598103934665603ull;

/// @brief Folds @p v into @p h.
inline uint64_t fnv_combine(uint64_t h, uint64_t v) {
  h ^= v;
  h *= 1099511628211ull; // FNV-1a prime
  return h;
}

/// @brief Folds every byte of @p s into @p h.
uint64_t fnv_combine_string(uint64_t h, const std::string& s);

/**
 * @brief Folds the bytes of the file at @p path into @p h.
 * @param crlf_as_lf Count a CR LF pair as LF.
 * @throws std::runtime_error when it cannot be read.
 */
uint64_t fnv_combine_file(uint64_t h, const std::filesystem::path& path, bool crlf_as_lf = false);

/// @brief @p h in hexadecimal: 64 bits do not survive bison's JSON numbers.
std::string hash_to_string(uint64_t h);

/**
 * @brief Content hash of one file as import locks record it. In the text
 *        formats importers read and write, CR LF counts as LF, since git may
 *        convert line ends.
 * @return An empty string when @p path is not a readable file.
 */
std::string portable_file_hash(const std::filesystem::path& path);

} // namespace bdg::genie::toolchains
