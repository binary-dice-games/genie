// MIT License © 2026 Binary Dice Games
/**
 * @file package_fetcher.hpp
 * @brief Downloading `.package` files on demand
 *        (spec/36_asset_packages section 4.5).
 */
#pragma once

#include "src/packaging/package_catalog.hpp"

#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>

namespace bdg::genie {

/// @brief Where one package's download stands.
struct package_download {
  enum class state {
    idle,        ///< not on disk and not requested
    downloading, ///< in flight
    ready,       ///< on disk and matching the catalog
    failed       ///< see @ref error; starting again retries
  };
  state status = state::idle;
  std::uint64_t received = 0; ///< bytes so far (the whole size once ready)
  std::string error;
};

/// @brief Name of @p state: "idle", "downloading", "ready" or "failed".
const char* to_string(package_download::state state);

/**
 * @brief Downloads files in the background: libcurl natively, the browser's
 *        fetch under Emscripten. Process-wide; tests install their own.
 *
 * Every method is thread safe and returns at once.
 */
class package_fetcher {
 public:
  virtual ~package_fetcher() = default;

  /**
   * @brief Download @p url to @p destination. The file appears there only
   *        when complete. No-op while that destination is in flight; a
   *        failed one starts over.
   */
  virtual void start(const std::string& url, const std::filesystem::path& destination) = 0;

  /// @brief `downloading`, `failed`, or `idle` (not requested, or finished:
  ///        the file then exists).
  virtual package_download status(const std::filesystem::path& destination) const = 0;

  /// @brief The process's fetcher, made on first use; null on a platform
  ///        without one (and after set_instance(nullptr)).
  static std::shared_ptr<package_fetcher> instance();
  /// @brief Replace it. Null cancels nothing by itself: destroying the last
  ///        reference to a fetcher aborts its downloads.
  static void set_instance(std::shared_ptr<package_fetcher> fetcher);
};

/// @brief The platform's fetcher (curl or browser), or null.
std::shared_ptr<package_fetcher> make_platform_fetcher();

/// @brief `<base_url>/<entry.file>?build=<entry.build_id>`: the build id keeps
///        a cache from serving an older build's file.
std::string package_url(const std::string& base_url, const catalog_package& entry);

/// @brief Whether @p file is the package @p entry lists (size and build id).
bool package_present(const std::filesystem::path& file, const catalog_package& entry);

/**
 * @brief Where @p entry stands in @p packages_dir.
 *
 * `ready` when the file is there. Otherwise, with a @p base_url and a
 * fetcher, the download's state; without them, `failed`.
 */
package_download package_download_state(
    const std::filesystem::path& packages_dir, const std::string& base_url, const catalog_package& entry);

/// @brief Download @p entry into @p packages_dir unless it is there or in
///        flight; returns package_download_state() afterwards.
package_download start_package_download(
    const std::filesystem::path& packages_dir, const std::string& base_url, const catalog_package& entry);

} // namespace bdg::genie
