// MIT License © 2026 Binary Dice Games
/**
 * @file vfs.hpp
 * @brief genie's virtual file system: every engine reader of session content
 *        (assets, scenes, prefabs, input maps, textures, sounds, videos)
 *        goes through it, so the same code reads loose files in the editor
 *        and package entries in the player (spec/36_asset_packages).
 *
 * A `file_system` is registered per session with its sandbox root. Engine
 * readers keep working with the absolute, sandbox-resolved paths they
 * already have (`asset_manager::resolve_or_throw()`,
 * `file_service::resolve_path()`): the free functions in `vfs::` find the
 * registered `file_system` whose root contains the path and resolve the
 * root-relative remainder through its mounts first, then the disk. A path
 * under no registered root is read from disk unchanged.
 */
#pragma once

#include "src/bison/bison_sync.hpp"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace bdg::genie {

// ── file_reader ──────────────────────────────────────────────────────────────

/// @brief A sequential, seekable reader over one file's bytes. Not
///        thread-safe; one reader is used by one thread at a time.
class file_reader {
 public:
  virtual ~file_reader() = default;
  /// @brief Read up to @p n bytes into @p out.
  /// @return Bytes read; 0 at end of file or on error.
  virtual std::size_t read(void* out, std::size_t n) = 0;
  /// @brief Seek to absolute offset @p offset (0..size()).
  /// @return `false` if out of range or the backend failed.
  virtual bool seek(std::uint64_t offset) = 0;
  /// @brief Current offset.
  virtual std::uint64_t tell() const = 0;
  /// @brief Total file size in bytes.
  virtual std::uint64_t size() const = 0;
};

using file_reader_ptr = std::unique_ptr<file_reader>;

/// @brief Open a disk file as a `file_reader`; null if it cannot be opened.
file_reader_ptr open_disk_file(const std::filesystem::path& path);

// ── mount_source ─────────────────────────────────────────────────────────────

/**
 * @brief Something that can be mounted into a `file_system`: a package
 *        archive in production, an in-memory map in tests.
 *
 * Implementations must be safe for concurrent `open()`/`contains()`/
 * `list()` calls from several threads.
 */
class mount_source {
 public:
  virtual ~mount_source() = default;
  /// @brief Package name (unique within a file system's mount table).
  virtual const std::string& name() const = 0;
  /// @brief Whether @p rel (normalized, `/`-separated, root-relative) exists.
  virtual bool contains(const std::string& rel) const = 0;
  /// @brief Open @p rel; null if absent.
  virtual file_reader_ptr open(const std::string& rel) const = 0;
  /// @brief Every entry path (normalized, `/`-separated).
  virtual std::vector<std::string> entries() const = 0;
};

using mount_source_ptr = std::shared_ptr<const mount_source>;

// ── file_system ──────────────────────────────────────────────────────────────

/**
 * @brief Per-session virtual file system over one sandbox root.
 *
 * Resolution order for a root-relative path: mounted sources, newest mount
 * first, then the disk under `root()`. The optional read filter (editor
 * play mode, spec/36 section 4.4) can refuse paths before resolution.
 *
 * Thread safety: the mount table and filter are swapped as immutable
 * snapshots, so readers on any thread never block on mount/unmount, and an
 * open reader keeps its source alive.
 */
class file_system : public std::enable_shared_from_this<file_system> {
 public:
  /// @brief Decision of a read filter: allow, or refuse with a message.
  using filter_fn = std::function<std::optional<std::string>(const std::string& rel)>;

  explicit file_system(std::filesystem::path root);

  /// @brief The sandbox root (lexically normalized, absolute).
  const std::filesystem::path& root() const { return root_; }

  /// @brief Register this file system so `vfs::` free functions route paths
  ///        under `root()` to it. Later registrations of the same root win.
  void register_root();
  /// @brief Remove the registration (also done by the destructor).
  void unregister_root();
  ~file_system();

  /// @brief Publish @p src at the front of the mount table. Replaces a
  ///        mounted source of the same name.
  void mount(mount_source_ptr src);
  /// @brief Remove the source named @p name.
  /// @return `false` if it was not mounted.
  bool unmount(const std::string& name);
  /// @brief Names of mounted sources, newest first.
  std::vector<std::string> mounted() const;
  /// @brief The mounted source named @p name, or null.
  mount_source_ptr find_mount(const std::string& name) const;

  /// @brief Install (or clear, with an empty function) the read filter.
  void set_filter(filter_fn filter);

  /// @brief Open root-relative @p rel. Null if missing or filtered.
  file_reader_ptr open(const std::string& rel) const;
  /// @brief Read the whole of @p rel.
  std::optional<std::string> read_all(const std::string& rel) const;
  /// @brief Whether @p rel exists in a mount or on disk (ignores the filter).
  bool exists(const std::string& rel) const;
  /// @brief Whether @p rel is a directory: a prefix of a mounted entry
  ///        (zips have no directory entries) or a directory on disk.
  bool is_directory(const std::string& rel) const;
  /// @brief Name of the mounted source serving @p rel, or empty when served
  ///        from disk or missing.
  std::string source_of(const std::string& rel) const;
  /// @brief Entries directly under directory @p dir (`""` = root), mounted
  ///        and on disk, sorted, de-duplicated; directories end with `/`.
  std::vector<std::string> list(const std::string& dir) const;

  /// @brief The last message a filter produced (for error reporting).
  std::string last_filter_error() const;

  /// @brief Explains a missing file (e.g. "in package X, which is not
  ///        mounted"); returns empty when it has nothing to add.
  using hint_fn = std::function<std::string(const std::string& rel)>;
  /// @brief Install (or clear) the missing-file hint.
  void set_missing_hint(hint_fn hint);
  /// @brief Why @p rel cannot be read: the filter's refusal or the hint.
  ///        Empty when nothing is known.
  std::string describe_missing(const std::string& rel) const;

 private:
  struct state;
  std::shared_ptr<const state> snapshot() const;

  std::filesystem::path root_;
  bison::synchronized<std::shared_ptr<const state>> state_;
  mutable bison::synchronized<std::string> last_filter_error_;
  bool registered_ = false;
};

using file_system_ptr = std::shared_ptr<file_system>;

// ── Routing free functions ───────────────────────────────────────────────────

namespace vfs {

/**
 * @brief Normalize a root-relative path: `/` separators, no `.` segments,
 *        no leading `/`. Returns empty for a path that escapes (`..`) or is
 *        absolute.
 */
std::string normalize(const std::string& rel);

/// @brief The registered file system whose root contains @p abs, and the
///        normalized root-relative remainder; null when none matches.
std::pair<file_system_ptr, std::string> route(const std::filesystem::path& abs);

/// @brief Open @p path (absolute, or relative to the working directory).
file_reader_ptr open(const std::filesystem::path& path);
/// @brief Read the whole file at @p path.
std::optional<std::string> read_all(const std::filesystem::path& path);
/// @brief Read at most @p n leading bytes of @p path into @p out.
/// @return Bytes read (0 when missing).
std::size_t read_prefix(const std::filesystem::path& path, void* out, std::size_t n);
/// @brief Whether @p path exists (mounted or on disk).
bool exists(const std::filesystem::path& path);
/// @brief Whether @p path is a directory (mounted or on disk).
bool is_directory(const std::filesystem::path& path);
/// @brief Size in bytes of the file at @p path, or nullopt when missing.
std::optional<std::uint64_t> file_size(const std::filesystem::path& path);
/// @brief file_system::describe_missing() for @p path, prefixed with " (" and
///        suffixed with ")"; empty when nothing is known or @p path is not
///        under a registered root. For appending to error messages.
std::string describe_missing(const std::filesystem::path& path);

} // namespace vfs

} // namespace bdg::genie
