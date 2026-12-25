// MIT License © 2026 Binary Dice Games
/// @file pipeline_guard.cpp
#include "src/imgui/pipeline_guard.hpp"

#include "src/logging/genie_log.hpp"

#include <stdexcept>
#include <unordered_map>

namespace bdg::genie {

namespace {

uint64_t fnv1a(const void* data, size_t size, uint64_t hash) {
  const auto* bytes = static_cast<const uint8_t*>(data);
  for (size_t i = 0; i < size; ++i) {
    hash ^= bytes[i];
    hash *= 1099511628211ull;
  }
  return hash;
}

/// @brief The parts that decide whether @p desc builds on a backend.
uint64_t desc_hash(const deferred_capable_renderer& gpu, const gpu_pipeline_desc& desc) {
  const gpu_shader_desc& f = desc.fragment_shader;
  uint64_t hash = fnv1a(f.bytecode.data(), f.bytecode.size(), 1469598103934665603ull);
  hash = fnv1a(f.glsl_desktop_source.data(), f.glsl_desktop_source.size(), hash);
  hash = fnv1a(&desc.target_format, sizeof(desc.target_format), hash);
  const bool glsl = gpu.uses_glsl();
  return fnv1a(&glsl, sizeof(glsl), hash);
}

/// @brief Pipelines that failed to build, with the reason.
std::unordered_map<uint64_t, std::string>& failed_pipelines() {
  static std::unordered_map<uint64_t, std::string> failed;
  return failed;
}

} // namespace

gpu_pipeline_id try_create_pipeline(
    deferred_capable_renderer& gpu, const gpu_pipeline_desc& desc, const std::string& label, std::string* error) {
  auto& failed = failed_pipelines();
  if (!failed.empty()) {
    if (const auto it = failed.find(desc_hash(gpu, desc)); it != failed.end()) {
      if (error)
        *error = it->second;
      return nullptr;
    }
  }
  std::string reason;
  try {
    if (gpu_pipeline_id pipeline = gpu.create_gpu_pipeline(desc))
      return pipeline;
    reason = "the renderer rejected the shader";
  } catch (const std::exception& e) {
    reason = e.what();
  }
  log_error(kLogRendering, label + ": " + reason);
  if (error)
    *error = reason;
  failed.emplace(desc_hash(gpu, desc), std::move(reason));
  return nullptr;
}

} // namespace bdg::genie
