// MIT License © 2026 Binary Dice Games
/**
 * @file pipeline_library.hpp
 * @brief The pipelines of one renderer, by key: a description (which copies
 *        shader code) is built and hashed only the first time
 *        (spec/66 GPU-2).
 */
#pragma once

#include "src/core/hash.hpp"
#include "src/imgui/pipeline_guard.hpp"
#include "src/render/deferred_renderer.hpp"

#include <cstdint>
#include <initializer_list>
#include <string>
#include <unordered_map>
#include <utility>

namespace bdg::genie {

/// @brief What a pipeline is for; with the parameters its description
///        depends on, its key.
enum class pipeline_kind : uint8_t {
  geometry,
  aux,
  lighting,
  shadow_stamp,
  shadow_blur,
  post_builtin,
  post_effect,
  sprite,
};

/// @brief The key of the @p kind pipeline described by @p params.
inline uint64_t pipeline_key(pipeline_kind kind, std::initializer_list<uint64_t> params = {}) {
  uint64_t key = hash_combine(kHashSeed, static_cast<uint64_t>(kind));
  for (const uint64_t value : params)
    key = hash_combine(key, value);
  return key;
}

class pipeline_library {
 public:
  /**
   * @brief The pipeline of @p key on @p gpu. The first call builds it from
   *        @p make (a `gpu_pipeline_desc()`); a failure is logged once under
   *        @p label (a `std::string()`), remembered, and returns null.
   *        Render thread only.
   *
   * @param error Set to the compiler's message when the pipeline is null.
   */
  template <class Make, class Label>
  static gpu_pipeline_id get(
      deferred_capable_renderer& gpu, uint64_t key, Make&& make, Label&& label, std::string* error = nullptr) {
    auto& entries = gpu.state<pipeline_library>().entries_;
    const auto found = entries.find(key);
    if (found != entries.end()) {
      if (error && !found->second.id)
        *error = found->second.error;
      return found->second.id;
    }
    entry built;
    built.id = try_create_pipeline(gpu, std::forward<Make>(make)(), std::forward<Label>(label)(), &built.error);
    if (error && !built.id)
      *error = built.error;
    return entries.emplace(key, std::move(built)).first->second.id;
  }

  /// @brief As get(), for the engine's own pipelines.
  template <class Make>
  static gpu_pipeline_id builtin(deferred_capable_renderer& gpu, uint64_t key, Make&& make) {
    return get(gpu, key, std::forward<Make>(make), [] { return std::string("built-in pipeline"); });
  }

 private:
  struct entry {
    gpu_pipeline_id id = nullptr;
    std::string error;
  };
  std::unordered_map<uint64_t, entry> entries_;
};

} // namespace bdg::genie
