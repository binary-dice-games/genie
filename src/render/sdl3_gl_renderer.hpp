// MIT License © 2026 Binary Dice Games
/**
 * @file sdl3_gl_renderer.hpp
 * @brief genie::sdl3_gl_renderer -- an SDL3 renderer backend built on a
 *        plain desktop OpenGL 3.3 core context, implementing
 *        genie::deferred_capable_renderer (spec/07_rendering/DESIGN.md's
 *        "`sdl3_gl_renderer`" section).
 *
 * Sibling to `sdl3_gpu_renderer` (SDL3's newer explicit `SDL_GPU` API,
 * Vulkan-backed on Linux): `SDL_GPU` has no OpenGL driver at all on Linux,
 * so environments with a working OpenGL stack but no Vulkan ICD (e.g. WSL
 * without a passthrough driver) cannot run `sdl3_gpu_renderer`. This backend
 * targets the same `deferred_capable_renderer` interface against a plain
 * `SDL_GL_CreateContext()` instead, selected via `--renderer sdl3_gl`.
 *
 * Unlike `sdl3_gpu_renderer`'s `imgui_impl_sdlgpu3` (whose exact API shape
 * that file's own doc comment flags as unverified), this backend's two
 * ImGui backends -- `imgui_impl_sdl3`'s `InitForOpenGL` entry point and
 * `imgui_impl_opengl3` -- are stable, long-established upstream ImGui APIs.
 *
 * Only compiled when GENIE_SDL3_GL_ENABLED is ON (src/CMakeLists.txt).
 */
#pragma once

#ifdef GENIE_SDL3_GL_ENABLED

#include "src/perf/perf_monitor.hpp"
#include "src/render/deferred_renderer.hpp"
#include "src/render/sdl3_cursor.hpp"
#include "src/render/target_cache.hpp"

#include <imgui/imgui_renderer.hpp>

#include <SDL3/SDL.h>
#include <SDL3/SDL_opengl.h>
#include <SDL3/SDL_opengl_glext.h>

// GLES 3.0 / WebGL2 profile (spec/20_webassembly/DESIGN.md section 3):
// always on in the browser build, opt-in natively (GENIE_SDL3_GL_ES).
#if defined(__EMSCRIPTEN__) && !defined(GENIE_GL_ES)
#define GENIE_GL_ES 1
#endif

#ifdef WISH_AUTOMATION_ENABLED
#include <automation/automation_backend.hpp>
#include <automation/automation_query.hpp>
#include "src/bison/bison_sync.hpp"
#endif

#include <array>
#include <span>
#include <atomic>
#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

#ifdef WISH_AUTOMATION_ENABLED
#include <deque>
#include <future>
#endif

namespace bdg::genie {

/**
 * @brief Desktop-OpenGL-based renderer backend. Implements both
 * `bdg::wish::imgui_renderer`'s virtuals (so it's a fully generic renderer
 * `app/main.cpp` can hand to `genie::server` like any
 * other) and `deferred_capable_renderer`'s GPU-pass primitives (so
 * `render_viewport_deferred()` can drive it), targeting OpenGL 3.3 core --
 * broadly supported by Mesa's software (llvmpipe/softpipe) rasterizer as
 * well as real drivers, unlike `SDL_GPU`'s Vulkan-only Linux backend.
 *
 * The old forward-only virtuals (`begin_render_target()`/
 * `end_render_target()`/`flush_draw_list()`) are deliberately left at
 * `imgui_renderer`'s base no-op implementations for v1, mirroring
 * `sdl3_gpu_renderer`'s identical choice -- only needed if a `Forward`-mode
 * `Viewport` is ever pointed at this backend; not required for deferred
 * rendering to work.
 */
class sdl3_gl_renderer : public bdg::wish::imgui_renderer,
                          public deferred_capable_renderer
#ifdef WISH_AUTOMATION_ENABLED
    ,
                          public bdg::wish::automation::automation_backend
#endif
{
 public:
  sdl3_gl_renderer(const char* title, int width, int height, int font_size,
      const bdg::wish::render_fn_map& extra_render_fns = {});
  ~sdl3_gl_renderer() override;

  /// @brief Window options applied by `setup()`: desktop fullscreen, and
  ///        vsync (off by default: some GL drivers never deliver a vblank,
  ///        so swap interval 1 would hang; the render loop's fps cap paces
  ///        frames instead). Ignored in the browser build.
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
   * Mirrors `sdl3_gpu_renderer::get_or_load_font()`'s contract exactly: no
   * `Clear()`/`Build()`/device-object-recreate cycle needed here either --
   * the vendored `imgui_impl_opengl3` backend also implements ImGui's
   * dynamic-texture model (`ImGuiBackendFlags_RendererHasTextures`), so the
   * new font atlas texture uploads automatically the next frame. Always
   * returns `nullptr` on the call that adds the font (ready next frame).
   */
  ImFont* get_or_load_font(const std::string& path, float size) override;

#ifdef WISH_AUTOMATION_ENABLED
  // ── automation ────────────────────────────────────────────────────────────
  //
  // Mirrors sdl3_gpu_renderer's identical hooks -- see that class's doc
  // comments and wish::sdl3_renderer's own automation section
  // (extern/wish/src/sdl/sdl3_renderer.hpp) for the shared promise/future
  // contract. read_frame_rgba() here is the simple case: a plain
  // glReadPixels() readback, no GPU copy pass/fence round trip needed.

  void render_node(const bdg::wish::ui_element& node, const bdg::wish::context& s) override;
  void service_automation_queries(const bdg::wish::context& s) override;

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
  bool uses_glsl() const override { return true; }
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
    GLuint fbo = 0;
    std::vector<GLuint> color_textures;
    gpu_target_format format = gpu_target_format::RGBA8;
    uint64_t last_used = 0; ///< target_frame_ of the last pass into it
  };
  struct compiled_pipeline {
    gpu_pipeline_desc desc; ///< Compared on a hash hit; stages keep no source.
    GLuint program = 0;
    GLuint vao = 0; ///< With `vbo` and `ebo`, for draw_gpu().
    GLuint vbo = 0;
    GLuint ebo = 0;
    size_t samplers = 0; ///< Texture units the program reads.
    GLuint uniform_block_index = GL_INVALID_INDEX;
  };

  static constexpr size_t kMaxUnits = 32;
  static constexpr GLuint kUnknown = ~0u;
  /// GL state the draw calls set, to skip setting it again.
  struct bound_state {
    GLuint program = kUnknown;
    GLuint vao = kUnknown;
    std::array<GLuint, kMaxUnits> textures{};
    std::optional<gpu_blend_mode> blend;
    // What the quad VAO's attributes point at.
    const compiled_pipeline* quad_pipeline = nullptr;
    geometry_buffer quad_vertices, quad_second;
  };
  /// @brief Mirrors `sdl3_gpu_renderer::FontKey` -- (path, size) cache key.
  struct FontKey {
    std::string path;
    float size{0.0f};
    bool operator<(const FontKey& o) const {
      return path != o.path ? path < o.path : size < o.size;
    }
  };

  /// @brief Function pointers for GL 3.3-core entry points (FBO/VAO/VBO/
  ///        shader/UBO calls) beyond what a system GL 1.1 header declares
  ///        directly -- loaded once via `SDL_GL_GetProcAddress()` in
  ///        `setup()`. A small, self-contained loader scoped to exactly what
  ///        this backend needs, kept separate from `imgui_impl_opengl3`'s
  ///        own bundled loader (`imgui_impl_opengl3_loader.h`, which that
  ///        file's own header comment says not to include a second time
  ///        elsewhere -- "THE REST OF YOUR APP SHOULD USE A DIFFERENT GL
  ///        LOADER").
  struct gl_functions {
    PFNGLGENFRAMEBUFFERSPROC GenFramebuffers = nullptr;
    PFNGLBINDFRAMEBUFFERPROC BindFramebuffer = nullptr;
    PFNGLDELETEFRAMEBUFFERSPROC DeleteFramebuffers = nullptr;
    PFNGLFRAMEBUFFERTEXTURE2DPROC FramebufferTexture2D = nullptr;
    PFNGLDRAWBUFFERSPROC DrawBuffers = nullptr;
    PFNGLCHECKFRAMEBUFFERSTATUSPROC CheckFramebufferStatus = nullptr;
    PFNGLGENVERTEXARRAYSPROC GenVertexArrays = nullptr;
    PFNGLBINDVERTEXARRAYPROC BindVertexArray = nullptr;
    PFNGLDELETEVERTEXARRAYSPROC DeleteVertexArrays = nullptr;
    PFNGLGENBUFFERSPROC GenBuffers = nullptr;
    PFNGLBINDBUFFERPROC BindBuffer = nullptr;
    PFNGLBUFFERDATAPROC BufferData = nullptr;
    PFNGLDELETEBUFFERSPROC DeleteBuffers = nullptr;
    PFNGLBINDBUFFERBASEPROC BindBufferBase = nullptr;
    PFNGLVERTEXATTRIBPOINTERPROC VertexAttribPointer = nullptr;
    PFNGLENABLEVERTEXATTRIBARRAYPROC EnableVertexAttribArray = nullptr;
    PFNGLCREATESHADERPROC CreateShader = nullptr;
    PFNGLSHADERSOURCEPROC ShaderSource = nullptr;
    PFNGLCOMPILESHADERPROC CompileShader = nullptr;
    PFNGLGETSHADERIVPROC GetShaderiv = nullptr;
    PFNGLGETSHADERINFOLOGPROC GetShaderInfoLog = nullptr;
    PFNGLDELETESHADERPROC DeleteShader = nullptr;
    PFNGLCREATEPROGRAMPROC CreateProgram = nullptr;
    PFNGLATTACHSHADERPROC AttachShader = nullptr;
    PFNGLLINKPROGRAMPROC LinkProgram = nullptr;
    PFNGLGETPROGRAMIVPROC GetProgramiv = nullptr;
    PFNGLGETPROGRAMINFOLOGPROC GetProgramInfoLog = nullptr;
    PFNGLDELETEPROGRAMPROC DeleteProgram = nullptr;
    PFNGLUSEPROGRAMPROC UseProgram = nullptr;
    PFNGLGETUNIFORMLOCATIONPROC GetUniformLocation = nullptr;
    PFNGLUNIFORM1IPROC Uniform1i = nullptr;
    PFNGLGETUNIFORMBLOCKINDEXPROC GetUniformBlockIndex = nullptr;
    PFNGLUNIFORMBLOCKBINDINGPROC UniformBlockBinding = nullptr;
    PFNGLACTIVETEXTUREPROC ActiveTexture = nullptr;
    PFNGLBLENDFUNCSEPARATEPROC BlendFuncSeparate = nullptr;
    PFNGLBLENDEQUATIONPROC BlendEquation = nullptr;
    PFNGLGETSTRINGIPROC GetStringi = nullptr;
    PFNGLVERTEXATTRIBIPOINTERPROC VertexAttribIPointer = nullptr;
    PFNGLDISABLEVERTEXATTRIBARRAYPROC DisableVertexAttribArray = nullptr;
    PFNGLGENSAMPLERSPROC GenSamplers = nullptr;
    PFNGLDELETESAMPLERSPROC DeleteSamplers = nullptr;
    PFNGLBINDSAMPLERPROC BindSampler = nullptr;
    PFNGLSAMPLERPARAMETERIPROC SamplerParameteri = nullptr;
    PFNGLGENERATEMIPMAPPROC GenerateMipmap = nullptr;
  };

  void load_gl_functions();

  /// @brief Forgets what is bound, after other code used the context.
  void forget_gl_state();
  void use_program(GLuint program);
  void bind_vertex_array(GLuint vao);
  void bind_textures(const compiled_pipeline& compiled, std::span<const ImTextureID> textures,
      const quad_batch* batch = nullptr);
  /// @brief Sets blend state and the uniform block for a draw with @p compiled.
  void apply_draw_state(const compiled_pipeline& compiled, const void* uniform_data, size_t uniform_bytes);
  /// @brief Describes stream @p stream of @p desc, read from @p buffer at @p offset.
  void set_attributes(const gpu_pipeline_desc& desc, uint32_t stream, GLuint buffer, uint32_t offset);

  target_group_state& target_group_for(const gpu_pass_desc& desc);
  void destroy_target_group(target_group_state& group);
  /// @brief Fills the mipmaps of @p tex (a path texture) from its full-size image.
  void make_mipmaps(GLuint tex, uint32_t width, uint32_t height);
  void upload_pixels_to_texture(GLuint tex, uint32_t width, uint32_t height, const void* pixels);
  GLuint create_rgba8_texture(uint32_t width, uint32_t height, const void* pixels);
  /// @brief An RGBA16F render-target texture (no initial contents).
  GLuint create_rgba16f_texture(uint32_t width, uint32_t height);
  /// @brief The default framebuffer (bound and just drawn to by end_frame())
  ///        as top-down RGBA; empty for an empty window. Render thread only.
  std::vector<uint8_t> read_frame_rgba(int width, int height);

  std::string title_;
  int width_ = 0;
  int height_ = 0;
  int font_size_ = 16;

  SDL_Window* window_ = nullptr;
  sdl3_cursor cursor_; ///< The game's mouse cursor.
  SDL_GLContext gl_context_ = nullptr;
  std::atomic<bool> quit_{false};
  bool fullscreen_ = false;
  bool vsync_ = false;
  gl_functions gl_;

  // Keyed by a content hash of (width, height, color_count),
  // mirroring sdl3_gpu_renderer's target_groups_ cache -- repeated
  // begin_gpu_pass() calls with the same shape/size reuse the same FBO
  // across frames (recreated only on an actual size/shape change).
  std::unordered_map<uint64_t, target_group_state> target_groups_;
  /// Persistent groups (gpu_pass_desc::target_id), keyed by that id.
  std::unordered_map<uint64_t, target_group_state> persistent_groups_;
  /// RGBA16F colour targets are renderable (always on desktop GL 3.3; GLES
  /// 3.0 needs EXT_color_buffer_float). Set in setup().
  bool float_targets_supported_ = false;
  target_group_state* current_group_ = nullptr;

  std::unordered_multimap<uint64_t, compiled_pipeline> pipeline_cache_;
  bound_state bound_;
  std::array<GLuint, kMaxUnits> bound_samplers_{};
  static constexpr int kMipmapSamplers = 4; ///< The first of one per mipmap limit, from 1.
  static constexpr int kSamplerObjects = kMipmapSamplers + kMaxMipLevels;
  GLuint sampler_objects_[kSamplerObjects]{}; ///< Index: nearest + 2 * repeat, or from kMipmapSamplers on.

  // Geometry of draw_quads(): a ring of streamed buffers, one VAO, and the
  // indices of every quad.
  static constexpr size_t kStreamBuffers = 64;
  std::array<GLuint, kStreamBuffers> stream_buffers_{};
  size_t stream_at_ = 0;
  GLuint quad_vao_ = 0;
  GLuint quad_indices_ = 0;
  uint32_t quad_capacity_ = 0;
  uint32_t quad_attributes_ = 0; ///< Arrays enabled on `quad_vao_`.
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
  /// Whole-frame GL_TIME_ELAPSED queries, read when ready (never stalls).
  /// Desktop GL only; elsewhere "gpu_ms" stays unavailable.
  void begin_gpu_timer();
  void end_gpu_timer();
  void destroy_gpu_timer();
  static constexpr int kTimerQueries = 3;
  GLuint timer_queries_[kTimerQueries]{};
  bool timer_pending_[kTimerQueries]{};
  int timer_index_ = 0;
  bool timer_open_ = false;
  double gpu_ms_ = -1.0; ///< newest result
  std::unordered_map<std::string, ImTextureID> texture_cache_;
  std::unordered_map<std::string, GLuint> partial_textures_; ///< being uploaded in rows
  std::unordered_map<uint32_t, ImTextureID> solid_texture_cache_;
  std::map<FontKey, ImFont*> font_cache_;

  // Mirrors sdl3_gpu_renderer's dynamic_texture_dims_ -- GL has no "query
  // texture info" call convenient enough to prefer over just tracking
  // dimensions ourselves at creation time.
  std::unordered_map<GLuint, std::pair<uint32_t, uint32_t>> dynamic_texture_dims_;

  // Reused uniform buffer for draw_gpu()'s uniform_data uploads -- created
  // once, orphan-and-respecified via glBufferData(..., GL_DYNAMIC_DRAW)
  // every call rather than allocated/destroyed per draw call.
  GLuint uniform_buffer_ = 0;

#ifdef WISH_AUTOMATION_ENABLED
  // ── automation ────────────────────────────────────────────────────────────
  //
  // Mirrors sdl3_gpu_renderer's identical fields -- see that class's own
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

#endif // GENIE_SDL3_GL_ENABLED
