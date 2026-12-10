// MIT License © 2026 Binary Dice Games
/**
 * @file save_file.hpp
 * @brief Save game files: layout, checksum, slot names, atomic writes
 *        (spec/43_persistence/DESIGN.md section 5).
 *
 * Plain C++ (no session state, no locks): safe to call from any thread on
 * objects no other thread touches.
 */
#pragma once

#include "src/bison/bison_object.hpp"

#include <cstdint>
#include <filesystem>
#include <string>

namespace bdg::genie {

/// @brief Layout version written into every save file (section 5.1).
inline constexpr std::uint32_t kSaveFormat = 1;

/// @brief Size of the fixed header before the two bison streams.
inline constexpr std::size_t kSaveHeaderSize = 20;

/// @brief Whether @p slot matches `[A-Za-z0-9_-]{1,64}`.
bool valid_slot_name(const std::string& slot);

/// @brief `<dir>/<slot>.save`.
/// @throws std::runtime_error for an invalid slot name.
std::filesystem::path slot_file(
    const std::filesystem::path& dir,
    const std::string& slot);

/// @brief CRC-32 (IEEE 802.3) of @p size bytes at @p data, continuing @p crc.
std::uint32_t crc32(const void* data, std::size_t size, std::uint32_t crc = 0);

/// @brief Serialize @p d (fields and nested objects) with bison.
std::string serialize_dynamic(const bison::dynamic& d);

/**
 * @brief Deserialize one object written by serialize_dynamic(), using the
 *        registered factories (concrete C++ types).
 * @throws std::runtime_error when @p bytes are truncated or corrupt.
 */
bison::dynamic_ptr deserialize_dynamic(const std::string& bytes);

/**
 * @brief Write @p info and @p body to @p file atomically: a `.tmp` file is
 *        written and flushed, the old file becomes `.bak` (when
 *        @p keep_backup), then the temporary file is renamed over @p file.
 * @return Bytes written.
 * @throws std::runtime_error on any I/O failure; @p file is then unchanged.
 */
std::uint64_t write_save_file(
    const std::filesystem::path& file,
    const bison::dynamic& info,
    const bison::dynamic& body,
    bool keep_backup);

/// @brief What read_save_file() found.
struct save_file_contents {
  bison::dynamic_ptr info{nullptr}; ///< the SaveInfo object
  bison::dynamic_ptr body{
      nullptr}; ///< the SaveGame object; null with info_only
  std::uint64_t size = 0; ///< file size in bytes
};

/**
 * @brief Read and check a save file (magic, format, sizes, checksum), then
 *        deserialize it.
 * @param info_only  Read the header and SaveInfo only (no checksum check,
 *                   which covers the body too).
 * @param max_bytes  Larger files are refused.
 * @throws std::runtime_error for a missing, oversize, newer, truncated or
 *         corrupt file.
 */
save_file_contents read_save_file(
    const std::filesystem::path& file,
    bool info_only,
    std::uint64_t max_bytes);

} // namespace bdg::genie
