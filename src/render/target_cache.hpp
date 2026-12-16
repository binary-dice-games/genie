// MIT License © 2026 Binary Dice Games
/**
 * @file target_cache.hpp
 * @brief Eviction of the backends' shape-keyed render target groups.
 */
#pragma once

#include <cstdint>

namespace bdg::genie {

/// @brief A shared target group no pass asked for in this many frames is freed.
inline constexpr uint64_t kIdleTargetFrames = 4;

/**
 * @brief Destroy and erase the groups unused for kIdleTargetFrames frames.
 *
 * Shared groups are keyed by size, so without this every size a viewport was
 * ever resized to would stay allocated. Their contents are only read in the
 * frame that draws them; persistent groups (`gpu_pass_desc::target_id`) are
 * not passed here.
 *
 * @param groups  Map of groups with a `last_used` frame number.
 * @param frame   The current frame number.
 * @param destroy Releases a group's GPU resources.
 */
template <typename Groups, typename Destroy>
void release_idle_targets(Groups& groups, uint64_t frame, Destroy destroy) {
  for (auto it = groups.begin(); it != groups.end();) {
    if (frame - it->second.last_used < kIdleTargetFrames) {
      ++it;
      continue;
    }
    destroy(it->second);
    it = groups.erase(it);
  }
}

} // namespace bdg::genie
