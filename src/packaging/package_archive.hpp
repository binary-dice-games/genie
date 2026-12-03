// MIT License © 2026 Binary Dice Games
/**
 * @file package_archive.hpp
 * @brief Reading and writing `.package` files: plain zip archives of baked
 *        content (spec/36_asset_packages sections 3.2 and 3.6).
 */
#pragma once

#include "src/packaging/vfs.hpp"

#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace bdg::genie {

/// @brief Path of the manifest every package carries (written last).
inline constexpr const char* kPackageManifestPath = ".genie/package.json";
/// @brief Package format this engine reads and writes.
inline constexpr int kPackageFormat = 1;
/// @brief File extension of package files.
inline constexpr const char* kPackageExtension = ".package";

/// @brief One file inside a package, from the zip central directory.
struct package_entry {
  std::string path;
  std::uint32_t index = 0;          ///< zip file index
  std::uint64_t data_offset = 0;    ///< offset of the entry's (compressed) bytes
  std::uint64_t comp_size = 0;
  std::uint64_t uncomp_size = 0;
  std::uint16_t method = 0;         ///< 0 = stored, 8 = deflate
  std::uint32_t crc32 = 0;
};

/**
 * @brief An opened `.package`: an immutable index of the zip central
 *        directory, mountable into a `file_system`.
 *
 * The directory is parsed once at open. Each `open()` uses its own file
 * handle, so concurrent readers share no state. Stored entries are read and
 * seeked in place; deflated entries are inflated as they are read (a
 * backwards seek restarts them). A reader that reads an entry from start to
 * end checks its CRC-32 and fails its last read on a mismatch.
 */
class package_archive : public mount_source, public std::enable_shared_from_this<package_archive> {
 public:
  /**
   * @brief Open @p file, reusing a cached instance when the same file (same
   *        size and modification time) is already open in this process.
   * @param file   Path of the `.package` file.
   * @param error  Set to a message on failure.
   * @return The archive, or null when the file is missing, not a zip, uses
   *         an unsupported method, or has unsafe or duplicate entry names
   *         (zip-slip).
   */
  static std::shared_ptr<const package_archive> open_file(
      const std::filesystem::path& file, std::string* error = nullptr);

  /// @brief Package name: the manifest's `"name"`, else the file stem.
  const std::string& name() const override { return name_; }
  bool contains(const std::string& rel) const override;
  file_reader_ptr open(const std::string& rel) const override;
  /// @brief Every entry path except the manifest, sorted.
  std::vector<std::string> entries() const override;

  /// @brief The package file.
  const std::filesystem::path& file() const { return file_; }
  /// @brief Index entry for @p rel, or null.
  const package_entry* entry(const std::string& rel) const;
  /// @brief Raw text of `.genie/package.json`, or empty when absent.
  const std::string& manifest_text() const { return manifest_text_; }
  /// @brief The manifest's `"build_id"`, or empty.
  const std::string& build_id() const { return build_id_; }
  /// @brief The manifest's `"format"` (0 when absent).
  int format() const { return format_; }

  /// @brief Use open(); public only for std::make_shared.
  package_archive() = default;

 private:
  bool load(const std::filesystem::path& file, std::string* error);

  std::filesystem::path file_;
  std::string name_;
  std::string manifest_text_;
  std::string build_id_;
  int format_ = 0;
  std::unordered_map<std::string, package_entry> entries_;
};

using package_archive_ptr = std::shared_ptr<const package_archive>;

/// @brief Compression of one file written into a package.
enum class package_compression { store, deflate };

/**
 * @brief The compression the `auto` policy picks for @p path: `store` for
 *        already-compressed or streamed formats (png, jpg, ogg, mp3, flac,
 *        wav, mp4, webm, avi, spv), `deflate` otherwise (DESIGN D5).
 */
package_compression auto_compression(const std::string& path);
/// @brief Whether @p path is a streamed media type that must be stored.
bool must_store(const std::string& path);

/**
 * @brief Writes a `.package` to a temporary file and renames it over the
 *        target on `commit()`, so an interrupted write never leaves a torn
 *        package.
 *
 * Not thread-safe: one writer per thread.
 */
class package_writer {
 public:
  /// @brief Start writing @p target (via `<target>.tmp`).
  /// @throws std::runtime_error if the temporary file cannot be created.
  explicit package_writer(std::filesystem::path target);
  /// @brief Abandons an unfinished write and deletes the temporary file.
  ~package_writer();
  package_writer(const package_writer&) = delete;
  package_writer& operator=(const package_writer&) = delete;

  /// @brief Add @p data as @p path.
  /// @throws std::runtime_error on an unsafe path or a write failure.
  void add(const std::string& path, const std::string& data, package_compression compression);
  /**
   * @brief Copy entry @p path of @p source as its raw compressed bytes (no
   *        decompression or recompression).
   * @return `false` if @p source has no such entry or the copy failed (the
   *         caller should then add the file from disk instead).
   */
  bool copy_raw(const package_archive& source, const std::string& path);
  /// @brief Write the manifest last and finish the zip in the temporary
  ///        file; call commit() to put it in place.
  /// @throws std::runtime_error on failure (the target is left untouched).
  void finish(const std::string& manifest_json);
  /// @brief Rename the finished temporary file over the target. A builder
  ///        finishes every package first and commits them together, so a
  ///        cancelled or failed build replaces nothing.
  /// @throws std::runtime_error if not finished or the rename fails.
  void commit();
  /// @brief Path of the temporary file (valid until commit()).
  const std::filesystem::path& temp_file() const;

  /// @brief Compressed bytes written so far (for progress reporting).
  std::uint64_t bytes_written() const;

 private:
  struct impl;
  std::unique_ptr<impl> impl_;
};

} // namespace bdg::genie
