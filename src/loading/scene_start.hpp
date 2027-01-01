// MIT License © 2026 Binary Dice Games
/**
 * @file scene_start.hpp
 * @brief Holds the start of a scene until what it needs is loaded
 *        (spec/35_async_loading/DESIGN.md section 5, "The start of a scene").
 */
#pragma once

#include "src/loading/asset_dependencies.hpp"

#include <cstdint>
#include <filesystem>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace bdg::genie {

class asset_manager;
class deferred_capable_renderer;

/**
 * @brief Loads what the scene about to run needs and says when it may start.
 *
 * However a scene was loaded, its scripts, physics and navigation run for the
 * first time with every asset there: what its objects use, the prefabs it can
 * make and the files its scripts name. A file that cannot be loaded does not
 * hold the scene. Once started a scene is never held again. Render thread only.
 */
class scene_start {
 public:
  /**
   * @brief Whether @p sc may run, loading on @p assets' workers what is
   *        missing. Ask every frame until it says so.
   * @param global  The global tree, whose objects run with every scene; may be null.
   * @param gpu     Receives the images through its `texture_streamer`. Without
   *                one, or with streaming off, images are not waited for: they
   *                load as they are first drawn.
   */
  bool ready(scene& sc, scene* global, asset_manager& assets, const std::filesystem::path& resource_dir,
      deferred_capable_renderer* gpu);

  /// @brief Whether @p sc is the scene that started last.
  bool started(const scene& sc) const {
    return started_ == sc.serial();
  }

  /// @brief Forget the started scene: the next Play starts it again.
  void reset();

 private:
  /// @brief Queue @p dep in `pending_` unless it was before, or is a wrong guess.
  void add(const asset_dependency& dep, const std::filesystem::path& resource_dir);
  /// @return Whether @p dep is settled: loaded, failed or not to be waited for.
  bool settle(const asset_dependency& dep, asset_manager& assets, const std::filesystem::path& resource_dir,
      deferred_capable_renderer* gpu);

  std::uint64_t started_ = 0; ///< `scene::serial()`; 0 is no scene's.
  std::uint64_t waiting_ = 0; ///< The scene `pending_` belongs to.
  std::vector<asset_dependency> pending_;
  std::set<std::pair<uint32_t, std::string>> seen_; ///< Class and path of all that were queued.
};

} // namespace bdg::genie
