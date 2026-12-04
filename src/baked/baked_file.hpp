// MIT License © 2026 Binary Dice Games
/**
 * @file baked_file.hpp
 * @brief The container every binary baked resource uses
 *        (spec/40_binary_baked_assets/DESIGN.md "File format"):
 *
 *     magic (4 bytes) | version (u32 LE) | payload size (u32 LE) | payload
 *
 * The payload is one `bison::dynamic` written with `serialize()`. Depends on
 * bison only, so the toolchains (no `genie_core`) and the engine share it.
 */
#pragma once

#include "src/bison/bison_object.hpp"

#include <cstdint>
#include <filesystem>
#include <stdexcept>
#include <string>
#include <vector>

namespace bdg::genie::baked {

/// @brief Bytes before the payload: magic, version, payload size.
inline constexpr size_t kHeaderBytes = 12;

/// @brief Identifies one baked type: four magic bytes and the version its
///        reader accepts.
struct format {
  char magic[4];
  uint32_t version;
  const char* what; ///< Human-readable type name for messages ("material").
};

/// @brief A baked file that cannot be read: wrong magic or version, a size
///        mismatch or a payload that does not deserialize. The message ends
///        with "(rebuild the assets)".
class baked_error : public std::runtime_error {
 public:
  using std::runtime_error::runtime_error;
};

/// @brief The container bytes of @p payload in format @p fmt.
std::vector<uint8_t> write(const format& fmt, const bison::dynamic& payload);

/**
 * @brief Validate the container and deserialize its payload. Bounds-safe on
 *        hostile input.
 * @throws baked_error on any of DESIGN's rejection cases.
 */
bison::dynamic read(const format& fmt, const uint8_t* bytes, size_t size);

/// @brief Whether @p bytes start with @p fmt's magic (any version).
bool has_magic(const format& fmt, const uint8_t* bytes, size_t size);

/// @brief Write @p bytes to @p path, replacing it.
/// @return false with @p error set on failure.
bool write_file(const std::filesystem::path& path, const std::vector<uint8_t>& bytes, std::string& error);

/// @brief The whole content of @p path.
/// @throws std::runtime_error if it cannot be read.
std::vector<uint8_t> read_file(const std::filesystem::path& path);

} // namespace bdg::genie::baked
