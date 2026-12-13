// MIT License © 2026 Binary Dice Games
/**
 * @file pending_bakes.hpp
 * @brief The assets whose `.meta` the editor changed without rebaking them
 *        (spec/09_editor/DESIGN.md "Asset settings"): the Assets panel flags
 *        them and bakes them on demand.
 */
#pragma once

#include <filesystem>
#include <map>
#include <mutex>
#include <string>
#include <vector>

namespace bdg::genie {

/**
 * @brief Tracks `.meta` edits waiting for a bake.
 *
 * An asset is pending while its `.meta` differs from the text its baked file
 * was built from. It stops being pending when the text is restored (undo) or
 * when its baked file is written after the `.meta` (any bake: the Assets
 * panel, a package build, the command line). Thread-safe.
 */
class pending_bakes {
 public:
  struct entry {
    std::string asset;           ///< Resource-relative baked file, e.g. "textures/x.atlas".
    std::filesystem::path meta;  ///< Source `.meta`.
    std::filesystem::path baked; ///< Baked file the bake rewrites.
  };

  /**
   * @brief Record that `meta` was just rewritten.
   * @param previous The text it replaced.
   */
  void note_edit(const entry& e, const std::string& previous);

  /// @brief The pending assets, ordered by `.meta` path.
  std::vector<entry> pending();

  /// @brief Whether `asset` (an `"x.atlas#image"` address counts as its
  ///        atlas) is pending.
  bool contains(const std::string& asset);

  /// @brief A bake is starting: remember what it is going to read.
  void begin_bake();

  /// @brief The bake ended. Assets it rewrote are no longer pending, except
  ///        those edited while it ran.
  void end_bake();

 private:
  struct record {
    entry info;
    std::string baked_text; ///< `.meta` text the baked file corresponds to.
  };
  struct snapshot {
    std::string text;
    std::filesystem::file_time_type baked_time;
  };

  /// @brief Drop the records some other bake already covered.
  void prune();

  std::mutex mtx_;
  std::map<std::filesystem::path, record> records_;
  std::map<std::filesystem::path, snapshot> snapshots_;
  bool baking_ = false;
};

} // namespace bdg::genie
