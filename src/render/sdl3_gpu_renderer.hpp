// MIT License © 2026 Binary Dice Games
/**
 * @file sdl3_gpu_renderer.hpp
 * @brief genie::sdl3_gpu_renderer -- an SDL3 renderer backend built on
 *        SDL3's newer SDL_GPU API, implementing genie::deferred_capable_renderer
 *        (spec/07_rendering/DESIGN.md's "`sdl3_gpu_renderer`" section).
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
 * a working local build against real SDL3/ImGui headers -- see
 * spec/07_rendering/DESIGN.md's "`sdl3_gpu_renderer`" section for what still
 * needs verification once buildable).
 */
#pragma once

#ifdef GENIE_SDL3_GPU_ENABLED

#include "src/perf/perf_monitor.hpp"
#include "src/render/deferred_renderer.hpp"
#include "src/render/sdl3_cursor.hpp"
#include "src/render/target_cache.hpp"

#include <array>
#include <imgui/imgui_renderer.hpp>

#include <SDL3/SDL.h>
#include <SDL3/SDL_gpu.h>

#ifdef WISH_AUTOMATION_ENABLED
#include <automation/automation_backend.hpp>
#include <automation/automation_query.hpp>
#include "src/bison/bison_sync.hpp"
#endif

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <unordered_map>
#include <vector>

#ifdef WISH_AUTOMATION_ENABLED
#include <deque>
#include <future>
#endif

namespace bdg::genie {

/**
 * @brief SDL_GPU-based renderer backend. Implements both
 * `bdg::wish::imgui_renderer`'s virtuals (so it's a fully generic renderer
 * `app/main.cpp` can hand to `genie::server` like any
 * other) and `deferred_capable_renderer`'s five GPU-pass primitives (so
 * `render_viewport_deferred()` can drive it).
 *
 * The old forward-only virtuals (`begin_render_target()`/
 * `end_render_target()`/`flush_draw_list()`) are deliberately left at
 * `imgui_renderer`'s base no-op implementations for v1 -- only needed if a
 * `Forward`-mode `Viewport` is ever pointed at this backend; not required
 * for deferred rendering to work.
 */
class sdl3_gpu_renderer : public bdg::wish::imgui_renderer,
                           public deferred_capable_renderer
#ifdef WISH_AUTOMATION_ENABLED
    ,
                           public bdg::wish::automation::automation_backend
#endif
{
 public:
  sdl3_gpu_renderer(const char* title, int width, int height, int font_size,
      const bdg::wish::render_fn_map& extra_render_fns = {});
  ~sdl3_gpu_renderer() override;

  /// @brief Window options applied by `setup()`: desktop fullscreen, and
  ///        vsync (off by default: the render loop's fps cap paces frames).
  void set_window_options(bool fullscreen, bool vsync) {
    fullscreen_ = fullscreen;
    vsync_ = vsync;
  }

  // ── deferred_capable_renderer window hooks (spec/44_game_ui 8.2) ────────
  void apply_video_request(const video_request& request) override;
  void show_cursor(const cursor_image& cursor) override;
  std::vector<display_mode> display_modes() const override;
  std::optional<std::array<int, 4>> window_safe_area() const override;

  // ── bdg::wish::renderer / imgui_renderer ────────────────────────────────
  void setup() override;
  void teardown() override;
  bool should_quit() const override;
  bool poll_events() override;
  void begin_frame() override;
  void render_server_frame(const std::vector<bdg::wish::sync_context_ptr>& sessions) override;
  void end_frame() override;
  /// Times the performance panel's own drawing as its own system row.
  void render_session(const bdg::wish::ui_element& root, const bdg::wish::context& s) override;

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

#ifdef WISH_AUTOMATION_ENABLED
  // ── automation ────────────────────────────────────────────────────────────
  //
  // Mirrors wish::sdl3_renderer's identical hooks/promise-future pattern
  // (see that class's own doc comments, extern/wish/src/sdl/sdl3_renderer.hpp) --
  // the only genuinely new piece here is the frame readback,
  // which has no wish precedent since wish::sdl3_renderer targets the older
  // SDL_Renderer 2D API, not SDL_GPU.

  /// @brief Draw @p node, then (in addition to the base dispatch) capture its
  ///        resolved screen rect and interaction flags into `hit_test_map_`.
  void render_node(const bdg::wish::ui_element& node, const bdg::wish::context& s) override;

  /// @brief Answer any tree/hit-test queries queued by `query_tree()` for @p s.
  void service_automation_queries(const bdg::wish::context& s) override;

  /// @brief Returns `this` -- `sdl3_gpu_renderer` implements
  ///        `automation::automation_backend`.
  bdg::wish::automation::automation_backend* as_automation_backend() override {
    return this;
  }

  // ── automation::automation_backend ──────────────────────────────────────
  std::future<std::string> query_tree(uint32_t request_id, const std::string& root) override;
  std::future<std::vector<uint8_t>> capture_screenshot() override;
  void inject_mouse_move(float x, float y) override;
  void inject_mouse_button(int button, bool down) override;
  void inject_key(int keycode, bool down) override;
  void inject_text(const std::string& utf8) override;
#endif

  // ── deferred_capable_renderer ────────────────────────────────────────────
  gpu_target_group begin_gpu_pass(const gpu_pass_desc& desc) override;
  void end_gpu_pass() override;
  void set_gpu_scissor(const std::optional<rect>& clip) override;
  gpu_pipeline_id create_gpu_pipeline(const gpu_pipeline_desc& desc) override;
  void draw_gpu(gpu_pipeline_id pipeline, const void* vertex_data, int vertex_count, const uint16_t* indices,
      int index_count, const std::vector<ImTextureID>& textures, const void* uniform_data = nullptr,
      size_t uniform_bytes = 0) override;
  geometry_buffer upload_geometry(std::span<const std::byte> vertices) override;
  void draw_quads(const quad_batch& batch) override;
  ImTextureID gpu_target_texture(gpu_target_group targets, int color_index) override;
  void release_gpu_targets(uint64_t target_id) override;
  /// @brief Shared (shape-keyed) target groups held now; for tests.
  size_t debug_shared_target_count() const { return target_groups_.size(); }
  bool read_gpu_target(gpu_target_group targets, int color_index, std::vector<uint8_t>& rgba) override;
  ImTextureID create_solid_texture(uint8_t r, uint8_t g, uint8_t b, uint8_t a) override;
  gpu_dynamic_texture create_dynamic_texture(int width, int height) override;
  void update_dynamic_texture(gpu_dynamic_texture tex, const uint8_t* rgba_pixels) override;
  void update_dynamic_texture_rows(
      gpu_dynamic_texture tex, const uint8_t* rgba_pixels, int first_row, int rows) override;
  ImTextureID dynamic_texture_handle(gpu_dynamic_texture tex) override;
  void destroy_dynamic_texture(gpu_dynamic_texture tex) override;

  bool has_cached_texture(const std::string& src) const override {
    return texture_cache_.count(src) != 0;
  }
  void release_stale_texture(const std::string& src) override;
  void release_texture(const std::string& src) override;
  void upload_texture_rows(
      const std::string& src, int width, int height, const uint8_t* rgba, int first_row, int rows) override;

 protected:
  bool backend_supports_target_format(gpu_target_format format) const override;

 private:
  struct target_group_state {
    int width = 0;
    int height = 0;
    std::vector<SDL_GPUTexture*> color_textures;
    gpu_target_format format = gpu_target_format::RGBA8;
    uint64_t last_used = 0; ///< target_frame_ of the last pass into it
  };
  struct compiled_pipeline {
    gpu_pipeline_desc desc; ///< Compared on a hash hit.
    SDL_GPUGraphicsPipeline* pipeline = nullptr;
  };
  /// @brief Mirrors `wish::sdl3_renderer::FontKey` -- (path, size) cache key.
  struct FontKey {
    std::string path;
    float size{0.0f};
    bool operator<(const FontKey& o) const {
      return path != o.path ? path < o.path : size < o.size;
    }
  };

  /// @brief One staging transfer buffer and the GPU buffer it fills; holds
  ///        vertices and indices of many draws.
  struct geometry_chunk {
    SDL_GPUTransferBuffer* staging = nullptr;
    SDL_GPUBuffer* buffer = nullptr;
    uint8_t* mapped = nullptr; ///< non-null while draws are being appended
    uint32_t size = 0;
    uint32_t used = 0;
  };
  /// @brief The geometry of the draws recorded between two submits. Reused
  ///        only once `fence` (of the submit that drew it) has signaled.
  struct geometry_slot {
    std::vector<geometry_chunk> chunks;
    size_t at = 0; ///< chunk being appended to
    SDL_GPUFence* fence = nullptr;
    uint64_t order = 0; ///< submit number, to wait for the oldest
  };

  target_group_state& target_group_for(const gpu_pass_desc& desc);
  /// @brief An empty texture for an image file, with room for its mipmaps.
  SDL_GPUTexture* create_path_texture(uint32_t width, uint32_t height);
  /// @brief Fills the mipmaps of @p tex (from create_path_texture()).
  void make_mipmaps(SDL_GPUTexture* tex, uint32_t width, uint32_t height);
  void upload_pixels_to_texture(SDL_GPUTexture* tex, uint32_t width, uint32_t height, const void* pixels);
  /// @brief Copies @p pixels into a region of @p tex. Recorded into the
  ///        frame's command buffer when one is open outside a render pass, so
  ///        it costs no submit and stays ordered with the draws around it.
  void
  upload_texture_region(SDL_GPUTexture* tex, uint32_t width, uint32_t y, uint32_t rows, const void* pixels, bool cycle);
  /// @brief Copies @p size bytes into the current geometry slot's staging
  ///        memory and returns where the GPU will find them.
  SDL_GPUBufferBinding push_geometry(const void* data, uint32_t size);
  /// @brief Grows the shared quad index buffer to hold @p quads quads.
  bool reserve_quad_indices(uint32_t quads);
  void bind_samplers(const compiled_pipeline& compiled, std::span<const ImTextureID> textures,
      const quad_batch* batch = nullptr);
  /// @brief Drops what draw_quads() remembers as bound.
  void forget_bindings();
  /// @brief Submits @p cmd_, preceded by the one copy pass that uploads the
  ///        geometry its draws use.
  /// @param wait Block until the GPU has finished @p cmd_.
  /// @return False when submitting failed.
  bool submit_frame_commands(bool wait);
  void submit(SDL_GPUCommandBuffer* cmd);
  void release_geometry();
  uint64_t geometry_bytes() const;
  void destroy_target_group(target_group_state& group);

  std::string title_;
  int width_ = 0;
  int height_ = 0;
  int font_size_ = 16;

  SDL_Window* window_ = nullptr;
  sdl3_cursor cursor_; ///< The game's mouse cursor.
  SDL_GPUDevice* device_ = nullptr;
  SDL_GPUSampler* default_sampler_ = nullptr;
  SDL_GPUSampler* nearest_sampler_ = nullptr; ///< For texture_filter::Nearest textures.
  SDL_GPUSampler* linear_repeat_sampler_ = nullptr; ///< texture_wrap::Repeat overrides.
  SDL_GPUSampler* nearest_repeat_sampler_ = nullptr;
  /// Index: `gpu_sampler_state::mip_levels` - 1.
  std::array<SDL_GPUSampler*, kMaxMipLevels> mipmap_samplers_{};
  std::atomic<bool> quit_{false};
  bool fullscreen_ = false;
  bool vsync_ = false;
  // Queried once in setup() -- SDL_GPU's swapchain format is platform/driver
  // dependent (commonly B8G8R8A8 on Linux/Vulkan); read_download_rgba() reads
  // this to swizzle to RGBA if needed.
  SDL_GPUTextureFormat swapchain_format_ = SDL_GPU_TEXTUREFORMAT_INVALID;

  /// @brief The frame just copied into download_transfer_ as top-down RGBA
  ///        (empty on failure). Render thread only; called from end_frame().
  std::vector<uint8_t> read_download_rgba(uint32_t width, uint32_t height);

  /// Reused, grown-on-demand download transfer buffer for frame captures.
  SDL_GPUTransferBuffer* download_transfer_ = nullptr;
  uint32_t download_transfer_capacity_ = 0;

  // One command buffer per frame: begin_frame() acquires it, every
  // begin_gpu_pass()/end_gpu_pass() pair (the deferred passes) and finally
  // end_frame()'s own swapchain composite pass all record into it as
  // separate, sequential SDL_GPURenderPass scopes, and end_frame() submits
  // it once at the very end -- SDL_GPU supports multiple non-overlapping
  // render passes per command buffer.
  SDL_GPUCommandBuffer* cmd_ = nullptr;
  SDL_GPURenderPass* current_render_pass_ = nullptr;
  /// Size of the current pass's targets (set_gpu_scissor()).
  int current_pass_w_ = 0;
  int current_pass_h_ = 0;

  // Keyed by a content hash of (width, height, color_count)
  // so repeated begin_gpu_pass() calls with the same shape reuse the same
  // textures across frames (recreated only on an actual size/shape
  // change), mirroring sdl3_renderer's single-target recreate-on-resize
  // behavior, generalized to N named groups (genie only ever uses two:
  // the 2-target G-buffer and the 1-target lit result).
  std::unordered_map<uint64_t, target_group_state> target_groups_;
  /// Persistent groups (gpu_pass_desc::target_id), keyed by that id.
  std::unordered_map<uint64_t, target_group_state> persistent_groups_;

  std::unordered_multimap<uint64_t, compiled_pipeline> pipeline_cache_;

  SDL_GPUBuffer* quad_indices_ = nullptr; ///< 0 1 2 0 2 3, per quad.
  uint32_t quad_capacity_ = 0;
  std::vector<SDL_GPUTextureSamplerBinding> sampler_bindings_; ///< Reused per draw.
  // What the current pass has bound through draw_quads().
  SDL_GPUGraphicsPipeline* bound_pipeline_ = nullptr;
  SDL_GPUBufferBinding bound_vertices_[2] = {};
  bool bound_quad_indices_ = false;
  /// Performance monitor (spec/38_performance_panel): UI time between
  /// render_server_frame() and end_frame(), and resident texture totals.
  std::optional<perf::scope> perf_ui_;
  size_t resident_textures_ = 0;
  uint64_t resident_texture_bytes_ = 0;
  uint64_t target_frame_ = 0; ///< frames ended, for release_idle_targets()
  /// src -> pixel size of each texture_cache_ image, for the memory report.
  std::unordered_map<std::string, std::pair<uint32_t, uint32_t>> texture_dims_;
  /// src -> write time of the file each texture_cache_ entry was read from.
  std::unordered_map<std::string, std::filesystem::file_time_type> texture_times_;
  std::unordered_map<std::string, ImTextureID> texture_cache_;
  std::unordered_map<std::string, SDL_GPUTexture*> partial_textures_; ///< being uploaded in rows
  std::unordered_map<uint32_t, ImTextureID> solid_texture_cache_;
  std::map<FontKey, ImFont*> font_cache_;

  // create_dynamic_texture() doesn't carry its own dimensions the way a
  // gpu_pass_desc/target_group_state does -- update_dynamic_texture() needs
  // them again for its transfer-buffer upload, so they're kept here rather
  // than re-queried from SDL (SDL_GPU has no "get texture info" query).
  std::unordered_map<SDL_GPUTexture*, std::pair<uint32_t, uint32_t>> dynamic_texture_dims_;

  // draw_gpu()'s vertices and indices (spec/07_rendering/DESIGN.md's
  // "Geometry upload"): appended to the current slot, uploaded by one copy
  // pass before the frame's commands are submitted.
  std::vector<std::unique_ptr<geometry_slot>> geometry_slots_;
  geometry_slot* geometry_ = nullptr; ///< null until the first draw after a submit
  uint64_t geometry_order_ = 0;

#ifdef WISH_AUTOMATION_ENABLED
  // ── automation ────────────────────────────────────────────────────────────
  //
  // Mirrors wish::sdl3_renderer's identical hit_test_map_/pending_tree_queries_/
  // pending_text_inputs_ fields -- see that class's own
  // doc comments for the promise/future hand-off contract.

  bdg::wish::automation::hit_test_map hit_test_map_;

  struct pending_tree_query {
    uint32_t request_id;
    std::string root;
    std::promise<std::string> reply;
  };

  bison::synchronized<std::deque<pending_tree_query>> pending_tree_queries_;

  bison::synchronized<std::deque<std::string>> pending_text_inputs_;
#endif
};

} // namespace bdg::genie

#endif // GENIE_SDL3_GPU_ENABLED
