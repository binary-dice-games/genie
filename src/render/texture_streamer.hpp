// MIT License © 2026 Binary Dice Games
/**
 * @file texture_streamer.hpp
 * @brief Decodes images on the asset workers instead of the render thread
 *        (spec/66 AST-1).
 */
#pragma once

#include "src/assets/load_pool.hpp"

#include "src/bison/bison_sync.hpp"

#include <cstdint>
#include <deque>
#include <memory>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace bdg::genie {

class deferred_capable_renderer;

/**
 * @brief Loads the images a view asks for that no scene load brought: those
 *        of spawned prefabs, set by scripts, or released while idle.
 *
 * One per renderer (`gpu.state<texture_streamer>()`), used on the render
 * thread. Off by default: tools, thumbnails and automated screenshots need
 * their first frame complete. The application turns it on; whoever does must
 * call `pump()` every frame.
 */
class texture_streamer {
 public:
  void set_enabled(bool on) {
    enabled_ = on;
  }
  bool enabled() const {
    return enabled_;
  }

  /// @brief Whether an image requested as @p name is still on its way.
  bool waiting(const std::string& name) const {
    return !names_.empty() && names_.count(name) != 0;
  }

  /**
   * @brief Queue @p file to be decoded and uploaded.
   * @param name  What `waiting()` is asked for: shorter to make than @p file.
   * @return `false` if it cannot be decoded: load it on the spot, which
   *         records the failure.
   */
  bool request(const std::string& file, const std::string& name);

  /**
   * @brief Start queued decodes on @p pool and upload what is ready into the
   *        renderer's texture cache, for about @p budget_ms.
   * @return Whether images are still on their way, so more frames are needed.
   */
  bool pump(deferred_capable_renderer& gpu, load_pool& pool, float budget_ms);

 private:
  struct image {
    std::string file;
    int width = 0;
    int height = 0;
    int next_row = 0;
    std::vector<uint8_t> rgba; ///< Empty: the file could not be decoded.
  };
  struct work {
    std::string file;
    std::string name;
  };

  void finish(const std::string& file);

  bool enabled_ = false;
  std::deque<work> queued_;
  std::unordered_map<std::string, std::string> names_by_file_;
  std::unordered_set<std::string> names_;
  std::unordered_set<std::string> failed_;
  std::deque<image> uploads_;
  size_t decoding_ = 0;
  /// Shared with the decodes, which may outlive the renderer.
  std::shared_ptr<bison::synchronized<std::vector<image>>> decoded_ =
      std::make_shared<bison::synchronized<std::vector<image>>>();
};

} // namespace bdg::genie
