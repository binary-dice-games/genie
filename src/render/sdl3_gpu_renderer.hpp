// MIT License © 2026 Binary Dice Games
/**
 * @file sdl3_gpu_renderer.hpp
 * @brief genie::sdl3_gpu_renderer -- an SDL3 renderer backend built on
 *        SDL3's newer SDL_GPU API, implementing genie::deferred_capable_renderer
 *        (DESIGN.md §12).
 *
 * Lives entirely in genie, not wish: `bdg::wish::imgui_renderer` is already
 * a generic, publicly-virtual base with no SDL-specific assumptions (its
 * concrete subclasses, `sdl3_renderer`/`web_renderer`, implement the same
 * interface with completely different backends), and wish's own README
 * documents "implement `wish::renderer`'s interface for a new backend" as
 * the intended extension point -- no wish-level change was needed for
 * this. wish's existing `sdl3_renderer` (built on the classic, fixed-
 * function `SDL_Renderer` 2D API) is untouched and still the default
 * `--renderer sdl3` backend; this is an additional, separate backend
 * selected via `--renderer sdl3_gpu`.
 *
 * Only compiled when GENIE_ENABLE_SDL3_GPU is ON (src/CMakeLists.txt) --
 * requires SDL3's `SDL_gpu.h` and the vendored ImGui's
 * `imgui_impl_sdlgpu3.h/.cpp` backend, neither of which every build
 * environment has confirmed available yet (this file was authored without
 * a working local build against real SDL3/ImGui headers -- see DESIGN.md
 * §12's open items for what still needs verification once buildable).
 */
#pragma once

#ifdef GENIE_SDL3_GPU_ENABLED

#include "src/render/deferred_renderer.hpp"

#include <imgui/imgui_renderer.hpp>

#include <SDL3/SDL.h>
#include <SDL3/SDL_gpu.h>

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <map>
#include <string>
#include <unordered_map>
#include <vector>

namespace bdg::genie {

/**
 * @brief SDL_GPU-based renderer backend. Implements both
 * `bdg::wish::imgui_renderer`'s virtuals (so it's a fully generic renderer
 * `app/main.cpp` can hand to `wish::standalone`/`wish::server` like any
 * other) and `deferred_capable_renderer`'s five GPU-pass primitives (so
 * `render_viewport_deferred()` can drive it).
 *
 * The old forward-only virtuals (`begin_render_target()`/
 * `end_render_target()`/`flush_draw_list()`) are deliberately left at
 * `imgui_renderer`'s base no-op implementations for v1 -- only needed if a
 * `Forward`-mode `Viewport` is ever pointed at this backend; not required
 * for deferred rendering to work.
 */
class sdl3_gpu_renderer : public bdg::wish::imgui_renderer, public deferred_capable_renderer {
 public:
  sdl3_gpu_renderer(const char* title, int width, int height, int font_size,
      const bdg::wish::render_fn_map& extra_render_fns = {});
  ~sdl3_gpu_renderer() override;

  // ── bdg::wish::renderer / imgui_renderer ────────────────────────────────
  void setup() override;
  void teardown() override;
  bool should_quit() const override;
  bool poll_events() override;
  void begin_frame() override;
  void render_server_frame(const std::vector<bdg::wish::sync_context_ptr>& sessions) override;
  void end_frame() override;

  ImTextureID get_or_load_texture(const std::string& src, const std::filesystem::path& resource_dir,
      const std::unordered_map<std::string, uint32_t>* embedded_crc32s = nullptr) override;

  /**
   * @brief Fetch a cached font or load the TTF/OTF at @p path with @p size
   *        pixels via `ImGui::GetIO().Fonts->AddFontFromFileTTF()`.
   *
   * Unlike `wish::sdl3_renderer::get_or_load_font()`, no `Clear()`/`Build()`/
   * device-object-recreate cycle is needed here: the vendored
   * `imgui_impl_sdlgpu3` backend already implements ImGui's dynamic-texture
   * model (`ImGui_ImplSDLGPU3_Init()` sets `ImGuiBackendFlags_RendererHasTextures`
   * itself), so `AddFontFromFileTTF()` is valid to call directly, and the new
   * font atlas texture is uploaded automatically the next time `end_frame()`'s
   * existing `ImGui_ImplSDLGPU3_PrepareDrawData()` call walks
   * `ImDrawData::Textures` -- no extra call needed anywhere in this class.
   * Still returns `nullptr` on the call that adds the font (matching
   * `imgui_renderer::get_or_load_font()`'s documented "ready next frame"
   * contract): the atlas texture isn't uploaded to the GPU yet this frame.
   */
  ImFont* get_or_load_font(const std::string& path, float size) override;

  // ── deferred_capable_renderer ────────────────────────────────────────────
  gpu_target_group begin_gpu_pass(const gpu_pass_desc& desc) override;
  void end_gpu_pass() override;
  gpu_pipeline_id create_gpu_pipeline(const gpu_pipeline_desc& desc) override;
  void draw_gpu(gpu_pipeline_id pipeline, const void* vertex_data, int vertex_count, const uint16_t* indices,
      int index_count, const std::vector<ImTextureID>& textures, const void* uniform_data = nullptr,
      size_t uniform_bytes = 0) override;
  ImTextureID gpu_target_texture(gpu_target_group targets, int color_index) override;
  ImTextureID create_solid_texture(uint8_t r, uint8_t g, uint8_t b, uint8_t a) override;
  gpu_dynamic_texture create_dynamic_texture(int width, int height) override;
  void update_dynamic_texture(gpu_dynamic_texture tex, const uint8_t* rgba_pixels) override;
  ImTextureID dynamic_texture_handle(gpu_dynamic_texture tex) override;
  void destroy_dynamic_texture(gpu_dynamic_texture tex) override;

 private:
  struct target_group_state {
    int width = 0;
    int height = 0;
    std::vector<SDL_GPUTexture*> color_textures;
    SDL_GPUTexture* depth_texture = nullptr;
  };
  struct compiled_pipeline {
    SDL_GPUGraphicsPipeline* pipeline = nullptr;
    uint32_t vertex_stride = 0;
  };
  /// @brief Mirrors `wish::sdl3_renderer::FontKey` -- (path, size) cache key.
  struct FontKey {
    std::string path;
    float size{0.0f};
    bool operator<(const FontKey& o) const {
      return path != o.path ? path < o.path : size < o.size;
    }
  };

  target_group_state& target_group_for(const gpu_pass_desc& desc);
  void upload_pixels_to_texture(SDL_GPUTexture* tex, uint32_t width, uint32_t height, const void* pixels);
  SDL_GPUBuffer* upload_scratch_buffer(
      SDL_GPUBufferUsageFlags usage, const void* data, uint32_t size_bytes, SDL_GPUBuffer*& scratch,
      uint32_t& scratch_capacity);
  void destroy_target_group(target_group_state& group);

  std::string title_;
  int width_ = 0;
  int height_ = 0;
  int font_size_ = 16;

  SDL_Window* window_ = nullptr;
  SDL_GPUDevice* device_ = nullptr;
  SDL_GPUSampler* default_sampler_ = nullptr;
  std::atomic<bool> quit_{false};

  // One command buffer per frame: begin_frame() acquires it, every
  // begin_gpu_pass()/end_gpu_pass() pair (the deferred passes) and finally
  // end_frame()'s own swapchain composite pass all record into it as
  // separate, sequential SDL_GPURenderPass scopes, and end_frame() submits
  // it once at the very end -- SDL_GPU supports multiple non-overlapping
  // render passes per command buffer.
  SDL_GPUCommandBuffer* cmd_ = nullptr;
  SDL_GPURenderPass* current_render_pass_ = nullptr;

  // Keyed by a content hash of (width, height, color_count, depth_stencil)
  // so repeated begin_gpu_pass() calls with the same shape reuse the same
  // textures across frames (recreated only on an actual size/shape
  // change), mirroring sdl3_renderer's single-target recreate-on-resize
  // behavior, generalized to N named groups (genie only ever uses two:
  // the 3-target-plus-depth G-buffer and the 1-target lit result).
  std::unordered_map<uint64_t, target_group_state> target_groups_;

  std::unordered_map<uint64_t, compiled_pipeline> pipeline_cache_;
  std::unordered_map<std::string, ImTextureID> texture_cache_;
  std::unordered_map<uint32_t, ImTextureID> solid_texture_cache_;
  std::map<FontKey, ImFont*> font_cache_;

  // create_dynamic_texture() doesn't carry its own dimensions the way a
  // gpu_pass_desc/target_group_state does -- update_dynamic_texture() needs
  // them again for its transfer-buffer upload, so they're kept here rather
  // than re-queried from SDL (SDL_GPU has no "get texture info" query).
  std::unordered_map<SDL_GPUTexture*, std::pair<uint32_t, uint32_t>> dynamic_texture_dims_;

  // Reused, grown-on-demand scratch buffers for draw_gpu()'s per-call
  // vertex/index/upload data -- created once and re-uploaded with
  // cycle=true (letting SDL_GPU internally version the backing memory
  // instead of stalling on in-flight GPU work from a previous draw), not
  // allocated/destroyed per draw call.
  SDL_GPUBuffer* vertex_scratch_ = nullptr;
  uint32_t vertex_scratch_capacity_ = 0;
  SDL_GPUBuffer* index_scratch_ = nullptr;
  uint32_t index_scratch_capacity_ = 0;
  SDL_GPUTransferBuffer* upload_transfer_ = nullptr;
  uint32_t upload_transfer_capacity_ = 0;
};

} // namespace bdg::genie

#endif // GENIE_SDL3_GPU_ENABLED
